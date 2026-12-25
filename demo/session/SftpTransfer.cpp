#include "SftpTransfer.h"
#include "SshSession.h"
#include "Logging.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QMutex>
#include <QWaitCondition>
#include <QThread>

#include <libssh/libssh.h>
#include <libssh/sftp.h>

#include <algorithm>
#include <atomic>
#include <deque>
#include <fcntl.h>
#include <mutex>

namespace {

QString fromSshString(const char *text)
{
    return text ? QString::fromUtf8(text) : QString();
}

/// Human-readable error detail for a libssh session. Captures ssh_get_error()
/// first because ssh_get_disconnect_message() overwrites the session error
/// buffer when the state is not DISCONNECTED.
QString sshErrorDetail(ssh_session session)
{
    QString detail = fromSshString(ssh_get_error(session));
    if (ssh_get_status(session) & SSH_CLOSED) {
        const char *remoteText = ssh_get_disconnect_message(session);
        if (remoteText != nullptr && *remoteText != '\0') {
            const QString remote = QString::fromUtf8(remoteText);
            if (!detail.contains(remote)) {
                if (!detail.isEmpty())
                    detail += QStringLiteral(" ");
                detail += QStringLiteral("(remote: %1)").arg(remote);
            }
        }
    }
    return detail;
}

/// True when the transport is still usable (no close/error flags, alive).
bool sessionHealthy(ssh_session session)
{
    if (session == nullptr)
        return false;
    if (!ssh_is_connected(session))
        return false;
    return (ssh_get_status(session) & (SSH_CLOSED | SSH_CLOSED_ERROR)) == 0;
}

QString sftpErrorName(int code)
{
    switch (code) {
    case SSH_FX_OK:
        return QStringLiteral("OK");
    case SSH_FX_EOF:
        return QStringLiteral("EOF");
    case SSH_FX_NO_SUCH_FILE:
        return QStringLiteral("NO_SUCH_FILE");
    case SSH_FX_PERMISSION_DENIED:
        return QStringLiteral("PERMISSION_DENIED");
    case SSH_FX_FAILURE:
        return QStringLiteral("FAILURE");
    case SSH_FX_BAD_MESSAGE:
        return QStringLiteral("BAD_MESSAGE");
    case SSH_FX_NO_CONNECTION:
        return QStringLiteral("NO_CONNECTION");
    case SSH_FX_CONNECTION_LOST:
        return QStringLiteral("CONNECTION_LOST");
    case SSH_FX_OP_UNSUPPORTED:
        return QStringLiteral("OP_UNSUPPORTED");
    default:
        return QString::number(code);
    }
}

const int kPollTimeoutMs = 50;
const int kProgressIntervalMs = 100;
const qint64 kHeadroomBytes = 256;
const qint64 kReadRequestHeadroomBytes = 256;
const size_t kMaxInFlight = 32;
const int kDefaultConnectTimeoutSeconds = 10;
const qint64 kMinChunkBytes = 4096;

} // namespace

// ---------------------------------------------------------------------------
// SftpTransferWorker
// ---------------------------------------------------------------------------

SftpTransferWorker::SftpTransferWorker(const Options &options, QObject *parent)
    : QObject(parent)
    , m_options(options)
{
}

SftpTransferWorker::~SftpTransferWorker() = default;

void SftpTransferWorker::requestStop()
{
    QMutexLocker locker(&m_mutex);
    m_stop.store(true);
    m_answerSet = true;
    m_answerAccept = false;
    m_answerRemember = false;
    m_answerCondition.wakeAll();
}

void SftpTransferWorker::cancel()
{
    m_cancel.store(true);
    m_stop.store(true);
    QMutexLocker locker(&m_mutex);
    m_answerSet = true;
    m_answerAccept = false;
    m_answerRemember = false;
    m_answerCondition.wakeAll();
}

void SftpTransferWorker::answerHostKey(quint64 requestId, bool accept, bool remember)
{
    QMutexLocker locker(&m_mutex);
    if (m_pendingRequestId != requestId || m_answerSet)
        return;
    m_answerAccept = accept;
    m_answerRemember = remember;
    m_answerSet = true;
    m_answerCondition.wakeAll();
}

bool SftpTransferWorker::waitForHostKeyAnswer(bool acceptByDefault, bool &accept, bool &remember)
{
    Q_UNUSED(acceptByDefault);
    QMutexLocker locker(&m_mutex);
    while (!m_answerSet && !m_stop.load())
        m_answerCondition.wait(&m_mutex, 200);
    accept = m_answerAccept;
    remember = m_answerRemember;
    m_pendingRequestId = 0;
    m_answerSet = false;
    return !m_stop.load();
}

void SftpTransferWorker::run()
{
    const bool upload = m_options.upload;
    const bool resume = m_options.resume;
    const int connectTimeoutSeconds = m_options.connectTimeoutSeconds > 0
                                          ? m_options.connectTimeoutSeconds
                                          : kDefaultConnectTimeoutSeconds;
    const QString modeText = upload ? QStringLiteral("upload") : QStringLiteral("download");

    quint64 done = 0;

    auto finish = [this, &done](const QString &detail, bool success) {
        emit finished(detail, success, done);
    };

    auto failNow = [this, &finish](const QString &message) {
        emit failed(message);
        finish(message, false);
    };

    if (!SshSession::ensureLibsshInitialized()) {
        failNow(QStringLiteral("Failed to initialize libssh."));
        return;
    }

    const QByteArray host = m_options.host.trimmed().toUtf8();
    const QByteArray user = m_options.user.trimmed().toUtf8();
    const QByteArray knownHosts = m_options.knownHostsPath.toUtf8();
    const int port = static_cast<int>(m_options.port);
    const long connectTimeout = static_cast<long>(connectTimeoutSeconds);

    ssh_session session = ssh_new();
    if (session == nullptr) {
        qWarning(lcSession()).noquote() << "sftp ssh_new failed";
        failNow(QStringLiteral("Failed to allocate an SSH session."));
        return;
    }

    auto teardownTransport = [&session]() {
        if (session == nullptr)
            return;
        ssh_disconnect(session);
        ssh_free(session);
        session = nullptr;
    };

    int verbosity = 0;
    bool processConfig = false;
    int nodelay = 1;
    const char *compression = "yes";

    int rc = ssh_options_set(session, SSH_OPTIONS_HOST, host.constData());
    if (rc == SSH_OK)
        rc = ssh_options_set(session, SSH_OPTIONS_PORT, &port);
    if (rc == SSH_OK && !user.isEmpty())
        rc = ssh_options_set(session, SSH_OPTIONS_USER, user.constData());
    if (rc == SSH_OK)
        rc = ssh_options_set(session, SSH_OPTIONS_TIMEOUT, &connectTimeout);
    if (rc == SSH_OK)
        rc = ssh_options_set(session, SSH_OPTIONS_LOG_VERBOSITY, &verbosity);
    if (rc == SSH_OK)
        rc = ssh_options_set(session, SSH_OPTIONS_PROCESS_CONFIG, &processConfig);
    if (rc == SSH_OK)
        rc = ssh_options_set(session, SSH_OPTIONS_NODELAY, &nodelay);
    if (rc == SSH_OK)
        rc = ssh_options_set(session, SSH_OPTIONS_COMPRESSION, compression);
    if (rc == SSH_OK && !knownHosts.isEmpty())
        rc = ssh_options_set(session, SSH_OPTIONS_KNOWNHOSTS, knownHosts.constData());

    if (rc != SSH_OK) {
        const QString message = QStringLiteral("Invalid SSH options: %1")
                                    .arg(fromSshString(ssh_get_error(session)));
        qWarning(lcSession()).noquote() << "sftp ssh options rejected:" << message;
        teardownTransport();
        failNow(message);
        return;
    }

    if (ssh_connect(session) != SSH_OK) {
        const QString detail = sshErrorDetail(session);
        const QString message = QStringLiteral("Connection failed: %1").arg(detail);
        qWarning(lcSession()).noquote() << "sftp ssh_connect failed:" << detail;
        teardownTransport();
        if (m_stop.load()) {
            emit failed(QStringLiteral("Cancelled"));
            finish(QStringLiteral("Cancelled"), false);
        } else {
            failNow(message);
        }
        return;
    }

    qInfo(lcSession()).noquote() << "sftp ssh connected"
                                 << QStringLiteral("banner=") + fromSshString(ssh_get_serverbanner(session))
                                 << QStringLiteral("kex=") + fromSshString(ssh_get_kex_algo(session))
                                 << QStringLiteral("cipher=") + fromSshString(ssh_get_cipher_in(session))
                                 << QStringLiteral("hmac=") + fromSshString(ssh_get_hmac_in(session));

    if (m_stop.load()) {
        teardownTransport();
        emit failed(QStringLiteral("Cancelled"));
        finish(QStringLiteral("Cancelled"), false);
        return;
    }

    // --- Host key verification -------------------------------------------
    {
        bool hostKeyRejected = false;
        bool hostKeyCancelled = false;
        QString hostKeyFailure;

        const enum ssh_known_hosts_e known = ssh_session_is_known_server(session);
        if (known == SSH_KNOWN_HOSTS_OK) {
            emit status(QStringLiteral("Host key verified."));
        } else if (known == SSH_KNOWN_HOSTS_ERROR) {
            hostKeyFailure = QStringLiteral("Host key verification failed: %1")
                                 .arg(fromSshString(ssh_get_error(session)));
            qWarning(lcSession()).noquote() << "sftp host key verification error:" << hostKeyFailure;
        } else {
            const bool canRemember = (known == SSH_KNOWN_HOSTS_NOT_FOUND
                                      || known == SSH_KNOWN_HOSTS_UNKNOWN);
            const int statusCode = canRemember ? 0 : (known == SSH_KNOWN_HOSTS_CHANGED ? 1 : 2);

            QString fingerprint;
            QString keyType;
            ssh_key serverKey = nullptr;
            if (ssh_get_server_publickey(session, &serverKey) == SSH_OK) {
                unsigned char *hash = nullptr;
                size_t hlen = 0;
                if (ssh_get_publickey_hash(serverKey, SSH_PUBLICKEY_HASH_SHA256, &hash, &hlen) == SSH_OK) {
                    char *text = ssh_get_fingerprint_hash(SSH_PUBLICKEY_HASH_SHA256, hash, hlen);
                    if (text != nullptr) {
                        fingerprint = QString::fromUtf8(text);
                        ssh_string_free_char(text);
                    }
                    ssh_clean_pubkey_hash(&hash);
                }
                keyType = fromSshString(ssh_key_type_to_char(ssh_key_type(serverKey)));
                ssh_key_free(serverKey);
            }

            static std::atomic<quint64> nextRequestId{ 1 };
            const quint64 requestId = nextRequestId.fetch_add(1);
            {
                QMutexLocker locker(&m_mutex);
                m_pendingRequestId = requestId;
                m_answerSet = false;
            }
            emit hostKeyQuestion(requestId, statusCode, fingerprint, keyType, canRemember);

            bool accept = false;
            bool remember = false;
            const bool answered = waitForHostKeyAnswer(false, accept, remember);
            if (!answered || !accept) {
                if (m_stop.load()) {
                    hostKeyCancelled = true;
                } else {
                    hostKeyRejected = true;
                    hostKeyFailure = QStringLiteral("Host key was rejected.");
                }
                qWarning(lcSession()).noquote() << "sftp host key not accepted";
            } else if (remember && canRemember) {
                if (ssh_session_update_known_hosts(session) != SSH_OK) {
                    emit status(QStringLiteral("Warning: could not save host key to known_hosts: %1")
                                    .arg(fromSshString(ssh_get_error(session))));
                }
            }
        }

        if (hostKeyCancelled) {
            teardownTransport();
            emit failed(QStringLiteral("Cancelled"));
            finish(QStringLiteral("Cancelled"), false);
            return;
        }
        if (hostKeyRejected || !hostKeyFailure.isEmpty()) {
            teardownTransport();
            failNow(hostKeyFailure);
            return;
        }
    }

    // --- Authentication ---------------------------------------------------
    emit status(QStringLiteral("Authenticating…"));
    {
        bool authCancelled = false;
        bool authPermanentFailure = false;
        QString authFailure;
        rc = ssh_userauth_none(session, nullptr);
        if (rc != SSH_AUTH_SUCCESS) {
            if (m_options.authMethod == Options::PrivateKey) {
                const QByteArray keyPath = m_options.privateKeyPath.toUtf8();
                const QByteArray passphrase = m_options.passphrase.toUtf8();
                ssh_key key = nullptr;
                const int importRc = ssh_pki_import_privkey_file(keyPath.constData(),
                                                                 passphrase.isEmpty() ? nullptr : passphrase.constData(),
                                                                 nullptr, nullptr, &key);
                if (importRc != SSH_OK || key == nullptr) {
                    authPermanentFailure = true;
                    authFailure = QStringLiteral(
                                      "Could not load private key '%1' "
                                      "(check the file path, passphrase and key format).")
                                      .arg(m_options.privateKeyPath);
                } else {
                    rc = ssh_userauth_publickey(session, nullptr, key);
                    ssh_key_free(key);
                }
            } else {
                const QByteArray password = m_options.password.toUtf8();
                rc = ssh_userauth_password(session, nullptr, password.constData());
            }

            if (!authPermanentFailure && rc != SSH_AUTH_SUCCESS) {
                const QByteArray secret = (m_options.authMethod == Options::PrivateKey ? m_options.passphrase
                                                                                       : m_options.password)
                                              .toUtf8();
                do {
                    rc = ssh_userauth_kbdint(session, nullptr, nullptr);
                    if (rc == SSH_AUTH_INFO) {
                        const int prompts = ssh_userauth_kbdint_getnprompts(session);
                        for (int i = 0; i < prompts; ++i) {
                            char echo = 0;
                            ssh_userauth_kbdint_getprompt(session, static_cast<unsigned>(i), &echo);
                            ssh_userauth_kbdint_setanswer(session, static_cast<unsigned>(i), secret.constData());
                        }
                    }
                } while (rc == SSH_AUTH_INFO && !m_stop.load());
            }

            if (authPermanentFailure || rc != SSH_AUTH_SUCCESS) {
                if (!authPermanentFailure) {
                    if (m_stop.load()) {
                        authCancelled = true;
                    } else {
                        authPermanentFailure = true;
                        authFailure = QStringLiteral("Authentication failed: %1")
                                          .arg(fromSshString(ssh_get_error(session)));
                    }
                }
                qWarning(lcSession()).noquote() << "sftp authentication failed:"
                                                << (authCancelled ? QStringLiteral("cancelled") : authFailure);
            }
        }
        if (authCancelled) {
            teardownTransport();
            emit failed(QStringLiteral("Cancelled"));
            finish(QStringLiteral("Cancelled"), false);
            return;
        }
        if (authPermanentFailure) {
            teardownTransport();
            failNow(authFailure);
            return;
        }
        qInfo(lcSession()).noquote() << "sftp authentication succeeded"
                                     << (m_options.authMethod == Options::PrivateKey ? "method=privatekey"
                                                                                     : "method=password");
    }

    if (m_stop.load()) {
        teardownTransport();
        emit failed(QStringLiteral("Cancelled"));
        finish(QStringLiteral("Cancelled"), false);
        return;
    }

    // --- SFTP session -----------------------------------------------------
    emit status(QStringLiteral("Opening SFTP session…"));
    sftp_session sftp = nullptr;
    sftp_file file = nullptr;
    sftp_aio aio = nullptr; // tracks the most recent in-flight handle for cleanup

    // Closes the SFTP file/session only when the transport is healthy; on a dead
    // peer libssh's blocking close/free would stall for the full timeout.
    auto closeSftpHandle = [&file, &sftp]() {
        if (file != nullptr) {
            if (sessionHealthy(sftp ? sftp->session : nullptr))
                sftp_close(file);
            file = nullptr;
        }
    };
    auto closeSftpSession = [&file, &sftp]() {
        if (sftp != nullptr) {
            if (file != nullptr && sessionHealthy(sftp->session))
                sftp_close(file);
            file = nullptr;
            if (sessionHealthy(sftp->session))
                sftp_free(sftp);
            sftp = nullptr;
        }
    };

    sftp = sftp_new(session);
    if (sftp == nullptr) {
        const QString detail = sshErrorDetail(session);
        const QString message = QStringLiteral("Failed to start SFTP subsystem: %1").arg(detail);
        qWarning(lcSession()).noquote() << "sftp_new failed:" << detail;
        teardownTransport();
        failNow(message);
        return;
    }

    if (sftp_init(sftp) != SSH_OK) {
        const int err = sftp_get_error(sftp);
        const QString message = QStringLiteral("Failed to initialize SFTP session: %1 (SFTP error %2 %3)")
                                    .arg(sshErrorDetail(session))
                                    .arg(err)
                                    .arg(sftpErrorName(err));
        qWarning(lcSession()).noquote() << "sftp_init failed:" << message;
        closeSftpSession();
        teardownTransport();
        failNow(message);
        return;
    }

    const quint64 maxRead = (sftp->limits != nullptr && sftp->limits->max_read_length > 0)
                                ? sftp->limits->max_read_length
                                : 32768;
    const quint64 maxWrite = (sftp->limits != nullptr && sftp->limits->max_write_length > 0)
                                 ? sftp->limits->max_write_length
                                 : 32768;
    qInfo(lcSession()).noquote() << "sftp initialized"
                                 << QStringLiteral("version=%1").arg(sftp->version)
                                 << QStringLiteral("max_read=%1").arg(maxRead)
                                 << QStringLiteral("max_write=%1").arg(maxWrite);
    emit connected(QStringLiteral("SFTP session ready"));

    const QString localPath = m_options.localPath;
    const QString remotePath = m_options.remotePath;
    const QByteArray remoteUtf8 = remotePath.toUtf8();

    qInfo(lcSession()).noquote() << "sftp transfer starting"
                                 << (QStringLiteral("mode=%1").arg(modeText))
                                 << QStringLiteral("local=%1").arg(localPath)
                                 << QStringLiteral("remote=%1").arg(remotePath)
                                 << QStringLiteral("resume=%1").arg(resume ? 1 : 0);

    // Emits the final result and tears everything down. cancelling keeps the
    // partially transferred file; on failure/remote loss the transport is not
    // used for graceful close.
    auto conclude = [&](bool success, bool cancelled, const QString &detail,
                        const QString &failMessage) {
        if (file != nullptr) {
            if (sessionHealthy(sftp ? sftp->session : nullptr))
                sftp_close(file);
            file = nullptr;
        }
        closeSftpSession();
        teardownTransport();
        if (success) {
            qInfo(lcSession()).noquote() << "sftp transfer completed"
                                         << (QStringLiteral("mode=%1").arg(modeText))
                                         << QStringLiteral("local=%1").arg(localPath)
                                         << QStringLiteral("remote=%1").arg(remotePath)
                                         << QStringLiteral("bytes=%1").arg(done);
            finish(detail, true);
        } else if (cancelled) {
            qWarning(lcSession()).noquote() << "sftp transfer cancelled"
                                            << (QStringLiteral("mode=%1").arg(modeText))
                                            << QStringLiteral("local=%1").arg(localPath)
                                            << QStringLiteral("remote=%1").arg(remotePath)
                                            << QStringLiteral("bytes=%1").arg(done);
            emit failed(QStringLiteral("Cancelled"));
            finish(QStringLiteral("Cancelled"), false);
        } else {
            qWarning(lcSession()).noquote() << "sftp transfer failed"
                                            << (QStringLiteral("mode=%1").arg(modeText))
                                            << QStringLiteral("local=%1").arg(localPath)
                                            << QStringLiteral("remote=%1").arg(remotePath)
                                            << QStringLiteral("bytes=%1").arg(done)
                                            << QStringLiteral("error=%1").arg(failMessage);
            emit failed(failMessage);
            finish(failMessage, false);
        }
    };

    // --- Open files and compute resume state --------------------------------
    quint64 total = 0;
    quint64 startOffset = 0;
    QFile localFile;
    const bool hasFile = true;

    if (hasFile && upload) {
        const QFileInfo localInfo(localPath);
        total = localInfo.exists() ? static_cast<quint64>(qMax<qint64>(0, localInfo.size())) : 0;
        localFile.setFileName(localPath);
        if (!localFile.open(QIODevice::ReadOnly)) {
            const QString message = QStringLiteral("Failed to open local file '%1': %2")
                                        .arg(localPath, localFile.errorString());
            qWarning(lcSession()).noquote() << "sftp upload local open failed:" << message;
            conclude(false, false, QString(), message);
            return;
        }

        // Stat the remote file to decide whether to resume or overwrite.
        sftp_attributes attrs = sftp_stat(sftp, remoteUtf8.constData());
        bool remoteExists = false;
        quint64 remoteSize = 0;
        if (attrs != nullptr) {
            remoteExists = true;
            remoteSize = (attrs->flags & SSH_FILEXFER_ATTR_SIZE) ? attrs->size : 0;
            sftp_attributes_free(attrs);
        } else if (!sessionHealthy(session)) {
            const QString message = QStringLiteral("Connection lost: %1").arg(sshErrorDetail(session));
            qWarning(lcSession()).noquote() << "sftp upload stat failed on dead session:" << message;
            conclude(false, false, QString(), message);
            return;
        }

        if (resume && remoteExists && remoteSize == total) {
            const QString detail = QStringLiteral("Remote file already complete (%1 bytes).").arg(total);
            done = total;
            conclude(true, false, detail, QString());
            return;
        }

        if (resume && remoteExists && remoteSize < total) {
            file = sftp_open(sftp, remoteUtf8.constData(), O_WRONLY | O_CREAT, 0644);
            if (file == nullptr) {
                const int err = sftp_get_error(sftp);
                const QString message = QStringLiteral("Failed to open remote file '%1': %2 (SFTP error %3 %4)")
                                            .arg(remotePath, sshErrorDetail(session))
                                            .arg(err)
                                            .arg(sftpErrorName(err));
                qWarning(lcSession()).noquote() << "sftp upload remote open failed:" << message;
                localFile.close();
                conclude(false, false, QString(), message);
                return;
            }
            if (sftp_seek64(file, remoteSize) != SSH_OK) {
                const int err = sftp_get_error(sftp);
                const QString message = QStringLiteral("Failed to seek remote file '%1' to %2: %3 (SFTP error %4 %5)")
                                            .arg(remotePath)
                                            .arg(remoteSize)
                                            .arg(sshErrorDetail(session))
                                            .arg(err)
                                            .arg(sftpErrorName(err));
                qWarning(lcSession()).noquote() << "sftp upload remote seek failed:" << message;
                localFile.close();
                conclude(false, false, QString(), message);
                return;
            }
            if (!localFile.seek(static_cast<qint64>(remoteSize))) {
                const QString message = QStringLiteral("Failed to seek local file '%1' to %2: %3")
                                            .arg(localPath)
                                            .arg(remoteSize)
                                            .arg(localFile.errorString());
                qWarning(lcSession()).noquote() << "sftp upload local seek failed:" << message;
                localFile.close();
                conclude(false, false, QString(), message);
                return;
            }
            startOffset = remoteSize;
            qInfo(lcSession()).noquote() << "sftp upload resuming at offset" << startOffset
                                         << "total" << total;
        } else {
            file = sftp_open(sftp, remoteUtf8.constData(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (file == nullptr) {
                const int err = sftp_get_error(sftp);
                const QString message = QStringLiteral("Failed to open remote file '%1': %2 (SFTP error %3 %4)")
                                            .arg(remotePath, sshErrorDetail(session))
                                            .arg(err)
                                            .arg(sftpErrorName(err));
                qWarning(lcSession()).noquote() << "sftp upload remote open failed:" << message;
                localFile.close();
                conclude(false, false, QString(), message);
                return;
            }
            startOffset = 0;
        }
    } else if (hasFile && !upload) {
        // Download: stat the remote file to learn its size before opening local.
        sftp_attributes attrs = sftp_stat(sftp, remoteUtf8.constData());
        if (attrs == nullptr) {
            if (!sessionHealthy(session)) {
                const QString message = QStringLiteral("Connection lost: %1").arg(sshErrorDetail(session));
                qWarning(lcSession()).noquote() << "sftp download stat failed on dead session:" << message;
                conclude(false, false, QString(), message);
                return;
            }
            const int err = sftp_get_error(sftp);
            const QString message = QStringLiteral("Remote file not found or not accessible: %1 (%2, SFTP error %3 %4)")
                                        .arg(remotePath, sshErrorDetail(session))
                                        .arg(err)
                                        .arg(sftpErrorName(err));
            qWarning(lcSession()).noquote() << "sftp download stat failed:" << message;
            conclude(false, false, QString(), message);
            return;
        }
        total = (attrs->flags & SSH_FILEXFER_ATTR_SIZE) ? attrs->size : 0;
        sftp_attributes_free(attrs);

        const QFileInfo localInfo(localPath);
        const quint64 localSize = localInfo.exists() ? static_cast<quint64>(qMax<qint64>(0, localInfo.size())) : 0;
        localFile.setFileName(localPath);

        if (resume && total > 0 && localInfo.exists() && localSize == total) {
            const QString detail = QStringLiteral("Local file already complete (%1 bytes).").arg(total);
            done = total;
            conclude(true, false, detail, QString());
            return;
        }

        const bool resumeLocal = resume && total > 0 && localInfo.exists() && localSize < total;
        if (resumeLocal) {
            if (!localFile.open(QIODevice::WriteOnly | QIODevice::Append)) {
                const QString message = QStringLiteral("Failed to open local file '%1': %2")
                                            .arg(localPath, localFile.errorString());
                qWarning(lcSession()).noquote() << "sftp download local open failed:" << message;
                conclude(false, false, QString(), message);
                return;
            }
            startOffset = localSize;
        } else {
            if (!localFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                const QString message = QStringLiteral("Failed to open local file '%1': %2")
                                            .arg(localPath, localFile.errorString());
                qWarning(lcSession()).noquote() << "sftp download local open failed:" << message;
                conclude(false, false, QString(), message);
                return;
            }
            startOffset = 0;
        }

        file = sftp_open(sftp, remoteUtf8.constData(), O_RDONLY, 0);
        if (file == nullptr) {
            const int err = sftp_get_error(sftp);
            const QString message = QStringLiteral("Failed to open remote file '%1': %2 (SFTP error %3 %4)")
                                        .arg(remotePath, sshErrorDetail(session))
                                        .arg(err)
                                        .arg(sftpErrorName(err));
            qWarning(lcSession()).noquote() << "sftp download remote open failed:" << message;
            localFile.close();
            conclude(false, false, QString(), message);
            return;
        }
        if (resumeLocal) {
            if (sftp_seek64(file, startOffset) != SSH_OK) {
                const int err = sftp_get_error(sftp);
                const QString message = QStringLiteral("Failed to seek remote file '%1' to %2: %3 (SFTP error %4 %5)")
                                            .arg(remotePath)
                                            .arg(startOffset)
                                            .arg(sshErrorDetail(session))
                                            .arg(err)
                                            .arg(sftpErrorName(err));
                qWarning(lcSession()).noquote() << "sftp download remote seek failed:" << message;
                localFile.close();
                conclude(false, false, QString(), message);
                return;
            }
            qInfo(lcSession()).noquote() << "sftp download resuming at offset" << startOffset
                                         << "total" << total;
        }
    }

    done = startOffset;
    quint64 scheduleOffset = startOffset;

    const quint64 maxChunk = upload ? maxWrite : maxRead;

    emit progress(done, total, 0);

    sftp_file_set_nonblocking(file);

    struct Chunk {
        sftp_aio aio = nullptr;
        QByteArray buffer; // upload payload or download receive buffer
        size_t requested = 0;
    };
    std::deque<Chunk> inFlight;

    // Frees every remaining AIO handle (used on cancel/failure/short-read).
    auto clearInFlight = [&inFlight, &aio]() {
        for (Chunk &chunk : inFlight) {
            if (chunk.aio != nullptr) {
                sftp_aio_free(chunk.aio);
                chunk.aio = nullptr;
            }
        }
        inFlight.clear();
        aio = nullptr;
    };

    auto popFront = [&inFlight, &aio]() {
        const sftp_aio handle = inFlight.front().aio;
        inFlight.pop_front();
        if (handle != nullptr)
            sftp_aio_free(handle);
        aio = nullptr;
    };

    QElapsedTimer progressTimer;
    progressTimer.start();
    qint64 lastEmitAt = 0;
    quint64 lastEmitDone = done;

    auto emitProgressThrottled = [&](bool force) {
        const qint64 elapsed = progressTimer.elapsed();
        if (!force && elapsed - lastEmitAt < kProgressIntervalMs)
            return;
        qint64 rate = 0;
        if (elapsed > lastEmitAt && lastEmitDone <= done)
            rate = static_cast<qint64>((done - lastEmitDone) * 1000 / (elapsed - lastEmitAt));
        emit progress(done, total, rate);
        lastEmitAt = elapsed;
        lastEmitDone = done;
    };

    auto successConclude = [&](const QString &detail) {
        clearInFlight();
        if (localFile.isOpen()) {
            localFile.flush();
            localFile.close();
        }
        // Always publish the final byte count so listeners (progress dialog, probe)
        // observe the completed total even when the transfer finished inside one
        // throttle interval.
        emitProgressThrottled(true);
        conclude(true, false, detail, QString());
    };

    auto failConclude = [&](const QString &message) {
        clearInFlight();
        if (localFile.isOpen()) {
            localFile.flush();
            localFile.close();
        }
        conclude(false, false, QString(), message);
    };

    auto cancelConclude = [&]() {
        clearInFlight();
        if (localFile.isOpen()) {
            localFile.flush();
            localFile.close();
        }
        conclude(false, true, QString(), QString());
    };

    // Handle EOF / unexpected completion.
    bool loopDone = false;

    while (!loopDone) {
        if (m_cancel.load() || m_stop.load()) {
            cancelConclude();
            return;
        }

        if (!sessionHealthy(session)) {
            const QString message = QStringLiteral("Connection lost: %1").arg(sshErrorDetail(session));
            failConclude(message);
            return;
        }

        // Check whether the SFTP channel has been closed by the server.
        if (sftp != nullptr && sftp->channel != nullptr && !ssh_channel_is_open(sftp->channel)) {
            const QString message = QStringLiteral("Remote host closed the SFTP channel.");
            failConclude(message);
            return;
        }

        bool progressed = false;

        // Poll for readable data on the SFTP channel and complete the front request.
        if (file != nullptr && sftp != nullptr && sftp->channel != nullptr) {
            const int pollRc = ssh_channel_poll_timeout(sftp->channel, kPollTimeoutMs, 0);
            if (pollRc == SSH_ERROR) {
                const QString message = QStringLiteral("SFTP channel read failed: %1")
                                            .arg(sshErrorDetail(session));
                failConclude(message);
                return;
            }
            if (pollRc == SSH_EOF) {
                if (upload ? (total > 0 && done >= total && inFlight.empty())
                           : (total > 0 && done >= total && inFlight.empty())) {
                    const QString detail = upload
                                               ? QStringLiteral("Uploaded %1 bytes.").arg(done)
                                               : QStringLiteral("Downloaded %1 bytes.").arg(done);
                    successConclude(detail);
                    return;
                }
                const QString message = QStringLiteral("Remote host closed the SFTP channel.");
                failConclude(message);
                return;
            }
            if (pollRc > 0 && !inFlight.empty()) {
                Chunk &front = inFlight.front();
                if (upload) {
                    const ssize_t rc = sftp_aio_wait_write(&front.aio);
                    aio = front.aio;
                    if (rc == SSH_AGAIN) {
                        // still pending
                    } else if (rc < 0) {
                        const int err = sftp_get_error(sftp);
                        const QString message = QStringLiteral("SFTP write failed: %1 (SFTP error %2 %3)")
                                                    .arg(sshErrorDetail(session))
                                                    .arg(err)
                                                    .arg(sftpErrorName(err));
                        failConclude(message);
                        return;
                    } else {
                        done += static_cast<quint64>(rc);
                        popFront();
                        progressed = true;
                    }
                } else {
                    const ssize_t rc = sftp_aio_wait_read(&front.aio, front.buffer.data(), front.buffer.size());
                    aio = front.aio;
                    if (rc == SSH_AGAIN) {
                        // still pending
                    } else if (rc < 0) {
                        const int err = sftp_get_error(sftp);
                        const QString message = QStringLiteral("SFTP read failed: %1 (SFTP error %2 %3)")
                                                    .arg(sshErrorDetail(session))
                                                    .arg(err)
                                                    .arg(sftpErrorName(err));
                        failConclude(message);
                        return;
                    } else if (rc == 0) {
                        const bool eof = (file != nullptr && file->eof);
                        if (eof) {
                            // End of file reached.
                            clearInFlight();
                            if (total > 0 && done < total) {
                                const QString message = QStringLiteral("Remote file ended unexpectedly (%1 of %2 bytes).")
                                                            .arg(done)
                                                            .arg(total);
                                failConclude(message);
                                return;
                            }
                            const QString detail = QStringLiteral("Downloaded %1 bytes.").arg(done);
                            successConclude(detail);
                            return;
                        }
                        // rc == 0 without eof (empty DATA) is treated as an error.
                        const QString message = QStringLiteral("SFTP read returned no data without EOF.");
                        failConclude(message);
                        return;
                    } else {
                        const qint64 written = localFile.write(front.buffer.constData(), rc);
                        if (written != static_cast<qint64>(rc)) {
                            const QString message = QStringLiteral("Failed to write local file '%1': %2")
                                                        .arg(localPath, localFile.errorString());
                            failConclude(message);
                            return;
                        }
                        done += static_cast<quint64>(rc);
                        const bool shortRead = static_cast<size_t>(rc) < front.requested;
                        popFront();
                        progressed = true;
                        if (shortRead) {
                            if (total > 0 && done < total) {
                                const QString message = QStringLiteral("Remote file ended unexpectedly (%1 of %2 bytes).")
                                                            .arg(done)
                                                            .arg(total);
                                failConclude(message);
                                return;
                            }
                            clearInFlight();
                            const QString detail = QStringLiteral("Downloaded %1 bytes.").arg(done);
                            successConclude(detail);
                            return;
                        }
                    }
                }
                if (progressed)
                    emitProgressThrottled(false);
            }
        }

        // Completion checks.
        if (upload && total > 0 && done >= total && inFlight.empty()) {
            const QString detail = QStringLiteral("Uploaded %1 bytes.").arg(done);
            successConclude(detail);
            return;
        }
        if (!upload && total > 0 && done >= total && inFlight.empty()) {
            const QString detail = QStringLiteral("Downloaded %1 bytes.").arg(done);
            successConclude(detail);
            return;
        }
        if (upload && total == 0 && file != nullptr && inFlight.empty() && scheduleOffset >= total) {
            const QString detail = QStringLiteral("Uploaded %1 bytes.").arg(done);
            successConclude(detail);
            return;
        }

        // Scheduling: keep the pipeline fed while respecting the channel window.
        bool scheduled = false;
        while (!m_cancel.load() && !m_stop.load() && inFlight.size() < kMaxInFlight) {
            const bool hasMore = upload ? (scheduleOffset < total) : (total == 0 || scheduleOffset < total);
            if (!hasMore)
                break;

            const uint32_t window = sftp->channel != nullptr ? ssh_channel_window_size(sftp->channel) : 0;
            const qint64 remaining = upload
                                         ? static_cast<qint64>(total - scheduleOffset)
                                         : (total > 0 ? static_cast<qint64>(total - scheduleOffset)
                                                      : static_cast<qint64>(maxChunk));
            if (remaining <= 0)
                break;

            qint64 chunk = static_cast<qint64>(std::min<quint64>(maxChunk, static_cast<quint64>(remaining)));
            if (chunk <= 0)
                break;

            if (upload) {
                if (static_cast<qint64>(window) < chunk + kHeadroomBytes) {
                    if (static_cast<qint64>(window) > kHeadroomBytes + kMinChunkBytes) {
                        chunk = static_cast<qint64>(window) - kHeadroomBytes;
                    } else {
                        break;
                    }
                }
            } else {
                if (static_cast<qint64>(window) < kReadRequestHeadroomBytes)
                    break;
            }

            Chunk next;
            sftp_aio aioHandle = nullptr;
            if (upload) {
                const QByteArray data = localFile.read(chunk);
                if (data.size() != chunk) {
                    if (data.size() < 0)
                        failConclude(QStringLiteral("Failed to read local file '%1': %2")
                                         .arg(localPath, localFile.errorString()));
                    else
                        failConclude(QStringLiteral("Local file ended unexpectedly (%1 of %2 bytes read).")
                                         .arg(data.size())
                                         .arg(chunk));
                    return;
                }
                const ssize_t begun = sftp_aio_begin_write(file, data.constData(),
                                                           static_cast<size_t>(chunk), &aioHandle);
                if (begun < 0 || aioHandle == nullptr) {
                    const int err = sftp_get_error(sftp);
                    failConclude(QStringLiteral("SFTP write request failed: %1 (SFTP error %2 %3)")
                                     .arg(sshErrorDetail(session))
                                     .arg(err)
                                     .arg(sftpErrorName(err)));
                    return;
                }
                if (static_cast<qint64>(begun) != chunk) {
                    failConclude(QStringLiteral("SFTP server capped write length unexpectedly."));
                    return;
                }
                next.aio = aioHandle;
                next.buffer = data;
                next.requested = static_cast<size_t>(begun);
                scheduleOffset += static_cast<quint64>(begun);
                inFlight.push_back(std::move(next));
            } else {
                if (sftp_seek64(file, scheduleOffset) != SSH_OK) {
                    const int err = sftp_get_error(sftp);
                    failConclude(QStringLiteral("Failed to seek remote file '%1' to %2: %3 (SFTP error %4 %5)")
                                     .arg(remotePath)
                                     .arg(scheduleOffset)
                                     .arg(sshErrorDetail(session))
                                     .arg(err)
                                     .arg(sftpErrorName(err)));
                    return;
                }
                const ssize_t begun = sftp_aio_begin_read(file, static_cast<size_t>(chunk), &aioHandle);
                if (begun < 0 || aioHandle == nullptr) {
                    const int err = sftp_get_error(sftp);
                    failConclude(QStringLiteral("SFTP read request failed: %1 (SFTP error %2 %3)")
                                     .arg(sshErrorDetail(session))
                                     .arg(err)
                                     .arg(sftpErrorName(err)));
                    return;
                }
                if (begun == 0) {
                    // Zero-length request response: nothing more to read.
                    sftp_aio_free(aioHandle);
                    aioHandle = nullptr;
                    break;
                }
                next.aio = aioHandle;
                next.buffer.resize(static_cast<int>(begun));
                next.requested = static_cast<size_t>(begun);
                scheduleOffset += static_cast<quint64>(begun);
                inFlight.push_back(std::move(next));
            }
            scheduled = true;
        }

        if (scheduled)
            emitProgressThrottled(false);

        // Stall detection: nothing in flight, nothing scheduled, but work remains.
        if (!progressed && !scheduled && inFlight.empty()) {
            const bool remainingWork = upload ? (scheduleOffset < total) : (total == 0 || scheduleOffset < total);
            if (!remainingWork) {
                const QString detail = upload
                                           ? QStringLiteral("Uploaded %1 bytes.").arg(done)
                                           : QStringLiteral("Downloaded %1 bytes.").arg(done);
                successConclude(detail);
                return;
            }
            // If we are just waiting for channel window space, loop again rather
            // than declaring a stall: poll_timeout already waited kPollTimeoutMs.
            const uint32_t window = sftp ? (sftp->channel != nullptr ? ssh_channel_window_size(sftp->channel) : 0) : 0;
            if (upload) {
                if (static_cast<qint64>(window) >= kHeadroomBytes + kMinChunkBytes)
                    continue;
            } else {
                if (static_cast<qint64>(window) >= kReadRequestHeadroomBytes)
                    continue;
            }
            const QString message = QStringLiteral("SFTP transfer stalled (no progress and no channel window).");
            failConclude(message);
            return;
        }
    }

    // Should not be reached; conclude defensively.
    failConclude(QStringLiteral("SFTP transfer ended unexpectedly."));
}

// ---------------------------------------------------------------------------
// SftpTransfer
// ---------------------------------------------------------------------------

SftpTransfer::SftpTransfer(const Options &options, QObject *parent)
    : QObject(parent)
    , m_options(options)
{
    qRegisterMetaType<SftpTransfer::State>("SftpTransfer::State");
}

SftpTransfer::~SftpTransfer()
{
    destroySession();
}

SftpTransfer::State SftpTransfer::state() const
{
    return m_state;
}

QString SftpTransfer::stateDetail() const
{
    return m_detail;
}

quint64 SftpTransfer::transferred() const
{
    return m_transferred;
}

bool SftpTransfer::isFinished() const
{
    return m_state == Finished || m_state == Failed || m_state == Cancelled || m_state == Idle;
}

bool SftpTransfer::ensureLibsshInitialized()
{
    return SshSession::ensureLibsshInitialized();
}

bool SftpTransfer::resolveKnownHosts(QString *path, QString *error)
{
    QString file = m_options.knownHostsPath.trimmed();
    if (file.isEmpty())
        file = QDir::homePath() + QStringLiteral("/.ssh/known_hosts");
    file = QDir::cleanPath(file);

    const QFileInfo info(file);
    if (!QDir().mkpath(info.absolutePath())) {
        if (error)
            *error = QStringLiteral("Cannot create directory '%1' for known_hosts.").arg(info.absolutePath());
        return false;
    }
    if (path)
        *path = file;
    return true;
}

void SftpTransfer::setState(State state, const QString &detail)
{
    m_state = state;
    m_detail = detail;
    emit stateChanged(state, detail);
}

void SftpTransfer::emitFinished()
{
    if (m_finishedEmitted)
        return;
    m_finishedEmitted = true;
    emit finished(m_finalDetail, m_finalSuccess, m_transferred);
}

void SftpTransfer::start()
{
    if (m_state != Idle)
        return;

    auto failImmediate = [this](const QString &detail) {
        m_failure = detail;
        m_finalDetail = detail;
        m_finalSuccess = false;
        m_transferred = 0;
        m_finalStateSet = true;
        setState(Failed, detail);
        emitFinished();
    };

    if (m_options.host.trimmed().isEmpty()) {
        failImmediate(QStringLiteral("No host configured."));
        return;
    }
    if (m_options.localPath.trimmed().isEmpty()) {
        failImmediate(QStringLiteral("No local file path configured."));
        return;
    }
    if (m_options.remotePath.trimmed().isEmpty()) {
        failImmediate(QStringLiteral("No remote path configured."));
        return;
    }
    if (m_options.port == 0) {
        failImmediate(QStringLiteral("Invalid port: 0 (expected 1-65535)."));
        return;
    }
    if (m_options.connectTimeoutSeconds < 0) {
        failImmediate(QStringLiteral("Invalid connect timeout: %1 seconds (expected 0 or greater).")
                          .arg(m_options.connectTimeoutSeconds));
        return;
    }

    QString knownHosts;
    QString error;
    if (!resolveKnownHosts(&knownHosts, &error)) {
        failImmediate(error);
        return;
    }

    m_workerOptions = SftpTransferWorker::Options();
    m_workerOptions.host = m_options.host.trimmed();
    m_workerOptions.port = m_options.port;
    m_workerOptions.user = m_options.user.trimmed();
    m_workerOptions.authMethod = (m_options.authMethod == Options::PrivateKey)
                                     ? SftpTransferWorker::Options::PrivateKey
                                     : SftpTransferWorker::Options::Password;
    m_workerOptions.password = m_options.password;
    m_workerOptions.privateKeyPath = m_options.privateKeyPath;
    m_workerOptions.passphrase = m_options.passphrase;
    m_workerOptions.knownHostsPath = knownHosts;
    m_workerOptions.connectTimeoutSeconds = m_options.connectTimeoutSeconds;
    m_workerOptions.localPath = m_options.localPath;
    m_workerOptions.remotePath = m_options.remotePath;
    m_workerOptions.upload = m_options.upload;
    m_workerOptions.resume = m_options.resume;

    m_stopRequested = false;
    m_cancelRequested = false;
    m_finalStateSet = false;
    m_failure.clear();
    m_finalDetail.clear();
    m_finalSuccess = false;
    m_transferred = 0;
    m_pendingHostKeyId = 0;

    setState(Connecting, QStringLiteral("Connecting to %1:%2…").arg(m_workerOptions.host).arg(m_workerOptions.port));

    m_thread = new QThread();
    m_thread->setObjectName(QStringLiteral("SftpTransferThread"));
    SftpTransferWorker *worker = new SftpTransferWorker(m_workerOptions);
    m_worker = worker;
    worker->moveToThread(m_thread);

    connect(m_thread, &QThread::started, worker, &SftpTransferWorker::run);
    connect(m_thread, &QThread::finished, this, &SftpTransfer::onThreadFinished);
    connect(worker, &SftpTransferWorker::finished, worker, &QObject::deleteLater);
    connect(worker, &SftpTransferWorker::finished, m_thread, &QThread::quit, Qt::DirectConnection);

    connect(worker, &SftpTransferWorker::status, this, &SftpTransfer::onWorkerStatus);
    connect(worker, &SftpTransferWorker::connected, this, &SftpTransfer::onWorkerConnected);
    connect(worker, &SftpTransferWorker::failed, this, &SftpTransfer::onWorkerFailed);
    connect(worker, &SftpTransferWorker::finished, this, &SftpTransfer::onWorkerFinished);
    connect(worker, &SftpTransferWorker::hostKeyQuestion, this, &SftpTransfer::onWorkerHostKeyQuestion);
    connect(worker, &SftpTransferWorker::progress, this, &SftpTransfer::onWorkerProgress);

    m_thread->start();
}

void SftpTransfer::cancel()
{
    if (isFinished())
        return;

    m_cancelRequested = true;
    m_stopRequested = true;

    if (m_worker) {
        if (m_pendingHostKeyId != 0) {
            m_worker->answerHostKey(m_pendingHostKeyId, false, false);
            m_pendingHostKeyId = 0;
        }
        m_worker->cancel();
        m_worker->requestStop();
    }
    emit statusMessage(QStringLiteral("Cancelling…"));

    if (!m_thread) {
        if (!m_finalStateSet) {
            m_finalStateSet = true;
            m_finalDetail = QStringLiteral("Cancelled");
            m_finalSuccess = false;
            setState(Cancelled, m_finalDetail);
        }
        emitFinished();
    }
}

void SftpTransfer::answerHostKey(bool accept, bool remember)
{
    if (!m_worker || m_pendingHostKeyId == 0)
        return;
    const quint64 id = m_pendingHostKeyId;
    m_pendingHostKeyId = 0;
    m_worker->answerHostKey(id, accept, remember);
}

void SftpTransfer::onWorkerConnected(const QString &message)
{
    if (m_state != Connecting)
        return;
    m_failure.clear();
    setState(Transferring, message);
}

void SftpTransfer::onWorkerStatus(const QString &message)
{
    if (m_state == Connecting || m_state == Transferring)
        emit statusMessage(message);
}

void SftpTransfer::onWorkerProgress(quint64 done, quint64 total, qint64 bytesPerSec)
{
    if (isFinished())
        return;
    m_transferred = done;
    emit progress(done, total, bytesPerSec);
}

void SftpTransfer::onWorkerHostKeyQuestion(quint64 requestId, int status, const QString &fingerprint,
                                           const QString &keyType, bool canRemember)
{
    if (m_stopRequested || m_cancelRequested) {
        if (m_worker)
            m_worker->answerHostKey(requestId, false, false);
        return;
    }

    m_pendingHostKeyId = requestId;

    if (m_options.hostKeyPolicy == Options::Ask) {
        emit hostKeyPrompt(status, fingerprint, keyType, m_workerOptions.host,
                           m_workerOptions.port, canRemember);
        return;
    }

    const quint64 id = m_pendingHostKeyId;
    m_pendingHostKeyId = 0;
    const bool accept = m_options.hostKeyPolicy == Options::AcceptUnknown;
    if (m_worker)
        m_worker->answerHostKey(id, accept, accept && canRemember);
}

void SftpTransfer::onWorkerFailed(const QString &message)
{
    m_failure = message;
}

void SftpTransfer::onWorkerFinished(const QString &detail, bool success, quint64 transferred)
{
    if (m_finalStateSet)
        return;
    m_finalStateSet = true;
    m_transferred = transferred;

    if (m_cancelRequested || m_stopRequested) {
        m_finalDetail = QStringLiteral("Cancelled");
        m_finalSuccess = false;
        setState(Cancelled, m_finalDetail);
    } else if (success) {
        m_finalDetail = detail.isEmpty() ? QStringLiteral("Transfer complete") : detail;
        m_finalSuccess = true;
        setState(Finished, m_finalDetail);
    } else {
        QString message = m_failure.isEmpty() ? detail : m_failure;
        if (message.isEmpty())
            message = QStringLiteral("Transfer failed");
        m_finalDetail = message;
        m_finalSuccess = false;
        setState(Failed, m_finalDetail);
    }
    // finished() is emitted from onThreadFinished once the worker thread has ended.
}

void SftpTransfer::onThreadFinished()
{
    QThread *thread = m_thread;
    m_thread = nullptr;
    m_worker = nullptr;
    if (thread) {
        thread->disconnect(this);
        thread->deleteLater();
    }
    emitFinished();
}

void SftpTransfer::destroySession()
{
    if (m_worker) {
        if (m_pendingHostKeyId != 0) {
            m_worker->answerHostKey(m_pendingHostKeyId, false, false);
            m_pendingHostKeyId = 0;
        }
        m_worker->cancel();
        m_worker->requestStop();
    }
    if (!m_thread)
        return;

    QThread *thread = m_thread;
    QPointer<SftpTransferWorker> worker = m_worker;
    m_thread = nullptr;
    m_worker = nullptr;

    disconnect(thread, nullptr, this, nullptr);
    if (worker)
        disconnect(worker.data(), nullptr, this, nullptr);

    thread->quit();
    const int connectTimeoutSeconds = m_options.connectTimeoutSeconds > 0
                                          ? m_options.connectTimeoutSeconds
                                          : kDefaultConnectTimeoutSeconds;
    const int joinTimeoutMs = qMax(12000, (connectTimeoutSeconds + 5) * 1000);
    if (thread->wait(joinTimeoutMs)) {
        if (worker)
            delete worker.data();
        delete thread;
        return;
    }

    qWarning(lcSession()).noquote()
        << "sftp worker thread did not stop within" << joinTimeoutMs
        << "ms; detaching it to finish in the background";
    connect(thread, &QThread::finished, thread, [thread, worker]() {
        if (worker)
            delete worker.data();
        thread->deleteLater();
    });
}
