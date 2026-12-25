#include "SshSession.h"

#include <QDir>
#include <QFileInfo>
#include <QMetaObject>

#include <libssh/libssh.h>

namespace {

QString fromSshString(const char *text)
{
    return text ? QString::fromUtf8(text) : QString();
}

const int kMaxInboxBytes = 8 * 1024 * 1024;
const int kFlushThreshold = 32 * 1024;
const int kMaxInFlightBytes = 4 * 1024 * 1024;
const int kReadTimeoutMs = 10;
const long kConnectTimeoutSeconds = 10;

} // namespace

// ---------------------------------------------------------------------------
// SshSessionWorker
// ---------------------------------------------------------------------------

SshSessionWorker::SshSessionWorker(const Options &options, QObject *parent)
    : QObject(parent)
    , m_options(options)
{
}

SshSessionWorker::~SshSessionWorker() = default;

QString SshSessionWorker::libsshVersion()
{
    return fromSshString(ssh_version(0));
}

void SshSessionWorker::requestStop()
{
    QMutexLocker locker(&m_mutex);
    m_stop.store(true);
    m_answerSet = true;
    m_answerAccept = false;
    m_answerRemember = false;
    m_answerCondition.wakeAll();
}

void SshSessionWorker::enqueueInput(const QByteArray &data)
{
    if (data.isEmpty())
        return;
    QMutexLocker locker(&m_mutex);
    if (m_inbox.size() + data.size() > kMaxInboxBytes)
        return;
    m_inbox.append(data);
}

void SshSessionWorker::enqueueResize(int rows, int columns)
{
    if (rows <= 0 || columns <= 0 || rows > 0xFFFF || columns > 0xFFFF)
        return;
    m_pendingResize.store((rows << 16) | columns);
}

void SshSessionWorker::answerHostKey(quint64 requestId, bool accept, bool remember)
{
    QMutexLocker locker(&m_mutex);
    if (m_pendingRequestId != requestId || m_answerSet)
        return;
    m_answerAccept = accept;
    m_answerRemember = remember;
    m_answerSet = true;
    m_answerCondition.wakeAll();
}

bool SshSessionWorker::waitForHostKeyAnswer(bool acceptByDefault, bool &accept, bool &remember)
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

void SshSessionWorker::run()
{
    ssh_session session = nullptr;
    ssh_channel channel = nullptr;

    auto finish = [this](const QString &detail, bool success) {
        emit finished(detail, success);
    };

    auto failNow = [this, &finish](const QString &message) {
        emit failed(message);
        finish(message, false);
    };

    if (ssh_init() != SSH_OK) {
        failNow(QStringLiteral("Failed to initialize libssh."));
        return;
    }

    session = ssh_new();
    if (session == nullptr) {
        ssh_finalize();
        failNow(QStringLiteral("Failed to allocate an SSH session."));
        return;
    }

    const QByteArray host = m_options.host.trimmed().toUtf8();
    const QByteArray user = m_options.user.trimmed().toUtf8();
    const QByteArray knownHosts = m_options.knownHostsPath.toUtf8();
    const QByteArray term = m_options.termType.toUtf8();
    int port = static_cast<int>(m_options.port);
    long timeout = kConnectTimeoutSeconds;
    int verbosity = 0;
    bool processConfig = false;

    int rc = ssh_options_set(session, SSH_OPTIONS_HOST, host.constData());
    if (rc == SSH_OK)
        rc = ssh_options_set(session, SSH_OPTIONS_PORT, &port);
    if (rc == SSH_OK && !user.isEmpty())
        rc = ssh_options_set(session, SSH_OPTIONS_USER, user.constData());
    if (rc == SSH_OK)
        rc = ssh_options_set(session, SSH_OPTIONS_TIMEOUT, &timeout);
    if (rc == SSH_OK)
        rc = ssh_options_set(session, SSH_OPTIONS_LOG_VERBOSITY, &verbosity);
    if (rc == SSH_OK)
        rc = ssh_options_set(session, SSH_OPTIONS_PROCESS_CONFIG, &processConfig);
    // Leave StrictHostKeyChecking at libssh's default (enabled). Setting it to 0
    // makes ssh_session_is_known_server() report SSH_KNOWN_HOSTS_OK for hosts
    // that are not in known_hosts at all, which would bypass host key prompts
    // and never persist new host keys.
    if (rc == SSH_OK && !knownHosts.isEmpty())
        rc = ssh_options_set(session, SSH_OPTIONS_KNOWNHOSTS, knownHosts.constData());

    if (rc != SSH_OK) {
        const QString message = QStringLiteral("Invalid SSH options: %1")
                                    .arg(fromSshString(ssh_get_error(session)));
        ssh_free(session);
        ssh_finalize();
        failNow(message);
        return;
    }

    emit status(QStringLiteral("Connecting to %1:%2…").arg(m_options.host).arg(m_options.port));

    if (ssh_connect(session) != SSH_OK) {
        const QString message = QStringLiteral("Connection failed: %1")
                                    .arg(fromSshString(ssh_get_error(session)));
        ssh_disconnect(session);
        ssh_free(session);
        ssh_finalize();
        failNow(message);
        return;
    }

    // --- Host key verification -------------------------------------------
    {
        const enum ssh_known_hosts_e known = ssh_session_is_known_server(session);
        if (known == SSH_KNOWN_HOSTS_OK) {
            emit status(QStringLiteral("Host key verified."));
        } else if (known == SSH_KNOWN_HOSTS_ERROR) {
            const QString message = QStringLiteral("Host key verification failed: %1")
                                        .arg(fromSshString(ssh_get_error(session)));
            ssh_disconnect(session);
            ssh_free(session);
            ssh_finalize();
            failNow(message);
            return;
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
                const QString message = m_stop.load()
                                            ? QStringLiteral("Connection cancelled.")
                                            : QStringLiteral("Host key was rejected.");
                ssh_disconnect(session);
                ssh_free(session);
                ssh_finalize();
                if (m_stop.load()) {
                    emit failed(message);
                    finish(QStringLiteral("Disconnected"), false);
                } else {
                    failNow(message);
                }
                return;
            }

            if (remember && canRemember) {
                if (ssh_session_update_known_hosts(session) != SSH_OK)
                    emit status(QStringLiteral("Warning: could not save host key to known_hosts: %1")
                                    .arg(fromSshString(ssh_get_error(session))));
            }
        }
    }

    if (m_stop.load()) {
        ssh_disconnect(session);
        ssh_free(session);
        ssh_finalize();
        emit failed(QStringLiteral("Connection cancelled."));
        finish(QStringLiteral("Disconnected"), false);
        return;
    }

    // --- Authentication ---------------------------------------------------
    emit status(QStringLiteral("Authenticating…"));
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
                // ssh_pki_import_privkey_file() does not touch the session error
                // buffer, so reporting ssh_get_error() here would surface a
                // stale message from the earlier userauth_none() attempt.
                const QString message = QStringLiteral(
                                            "Could not load private key '%1' "
                                            "(check the file path, passphrase and key format).")
                                            .arg(m_options.privateKeyPath);
                ssh_disconnect(session);
                ssh_free(session);
                ssh_finalize();
                failNow(message);
                return;
            }
            rc = ssh_userauth_publickey(session, nullptr, key);
            ssh_key_free(key);
        } else {
            const QByteArray password = m_options.password.toUtf8();
            rc = ssh_userauth_password(session, nullptr, password.constData());
        }

        if (rc != SSH_AUTH_SUCCESS) {
            // Fall back to keyboard-interactive, answering every prompt with the password.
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

        if (rc != SSH_AUTH_SUCCESS) {
            const QString message = m_stop.load()
                                        ? QStringLiteral("Connection cancelled.")
                                        : QStringLiteral("Authentication failed: %1")
                                              .arg(fromSshString(ssh_get_error(session)));
            ssh_disconnect(session);
            ssh_free(session);
            ssh_finalize();
            emit failed(message);
            finish(message, false);
            return;
        }
    }

    // --- Shell channel ----------------------------------------------------
    channel = ssh_channel_new(session);
    if (channel == nullptr) {
        const QString message = QStringLiteral("Failed to open SSH channel: %1")
                                    .arg(fromSshString(ssh_get_error(session)));
        ssh_disconnect(session);
        ssh_free(session);
        ssh_finalize();
        failNow(message);
        return;
    }

    int rows = m_options.rows > 0 ? m_options.rows : 24;
    int columns = m_options.columns > 0 ? m_options.columns : 80;

    if (ssh_channel_open_session(channel) != SSH_OK) {
        const QString message = QStringLiteral("Failed to open SSH session: %1")
                                    .arg(fromSshString(ssh_get_error(session)));
        ssh_channel_free(channel);
        ssh_disconnect(session);
        ssh_free(session);
        ssh_finalize();
        failNow(message);
        return;
    }

    if (ssh_channel_request_pty_size(channel, term.constData(), columns, rows) != SSH_OK) {
        const QString message = QStringLiteral("Failed to request a PTY: %1")
                                    .arg(fromSshString(ssh_get_error(session)));
        ssh_channel_close(channel);
        ssh_channel_free(channel);
        ssh_disconnect(session);
        ssh_free(session);
        ssh_finalize();
        failNow(message);
        return;
    }

    if (ssh_channel_request_shell(channel) != SSH_OK) {
        const QString message = QStringLiteral("Failed to start a remote shell: %1")
                                    .arg(fromSshString(ssh_get_error(session)));
        ssh_channel_close(channel);
        ssh_channel_free(channel);
        ssh_disconnect(session);
        ssh_free(session);
        ssh_finalize();
        failNow(message);
        return;
    }

    emit connected(QStringLiteral("Connected to %1@%2:%3").arg(m_options.user, m_options.host).arg(m_options.port));

    // --- Interactive I/O loop --------------------------------------------
    QByteArray pendingOut;
    QString failure;
    bool remoteClosed = false;
    char buffer[32768];

    while (!m_stop.load()) {
        const int packed = m_pendingResize.exchange(-1);
        if (packed >= 0) {
            const int newRows = packed >> 16;
            const int newCols = packed & 0xFFFF;
            if (newRows != rows || newCols != columns) {
                rows = newRows;
                columns = newCols;
                ssh_channel_change_pty_size(channel, columns, rows);
            }
        }

        QByteArray input;
        {
            QMutexLocker locker(&m_mutex);
            if (!m_inbox.isEmpty())
                input.swap(m_inbox);
        }
        bool writeFailed = false;
        while (!input.isEmpty() && !m_stop.load()) {
            const int written = ssh_channel_write(channel, input.constData(),
                                                  static_cast<uint32_t>(input.size()));
            if (written == SSH_ERROR) {
                failure = QStringLiteral("Write failed: %1")
                              .arg(fromSshString(ssh_get_error(session)));
                writeFailed = true;
                break;
            }
            if (written <= 0)
                break;
            input.remove(0, written);
        }
        if (!input.isEmpty()) {
            QMutexLocker locker(&m_mutex);
            if (m_inbox.size() + input.size() <= kMaxInboxBytes)
                m_inbox.prepend(input);
        }
        if (writeFailed)
            break;

        while (inFlightBytes.load() > kMaxInFlightBytes && !m_stop.load())
            QThread::msleep(5);

        const int n = ssh_channel_read_timeout(channel, buffer, sizeof(buffer), 0, kReadTimeoutMs);
        if (n > 0) {
            pendingOut.append(buffer, n);
        } else if (n == SSH_ERROR) {
            failure = QStringLiteral("Read failed: %1")
                          .arg(fromSshString(ssh_get_error(session)));
            break;
        } else if (n == 0 && ssh_channel_is_eof(channel)) {
            remoteClosed = true;
            break;
        } else if (n != SSH_AGAIN && n != 0 && n != SSH_EOF) {
            failure = QStringLiteral("Read failed: %1")
                          .arg(fromSshString(ssh_get_error(session)));
            break;
        }

        if (!pendingOut.isEmpty() && (pendingOut.size() >= kFlushThreshold || n <= 0)) {
            inFlightBytes.fetch_add(pendingOut.size());
            emit dataReceived(pendingOut);
            pendingOut.clear();
        }

        if (ssh_channel_is_closed(channel)) {
            remoteClosed = true;
            break;
        }
    }

    if (!pendingOut.isEmpty()) {
        inFlightBytes.fetch_add(pendingOut.size());
        emit dataReceived(pendingOut);
        pendingOut.clear();
    }

    const bool stopped = m_stop.load();
    if (channel != nullptr) {
        if (!stopped) {
            ssh_channel_send_eof(channel);
            ssh_channel_close(channel);
        }
        ssh_channel_free(channel);
    }
    if (session != nullptr) {
        ssh_disconnect(session);
        ssh_free(session);
    }
    ssh_finalize();

    if (!failure.isEmpty())
        finish(failure, false);
    else if (stopped)
        finish(QStringLiteral("Disconnected"), true);
    else if (remoteClosed)
        finish(QStringLiteral("Connection closed by remote host"), true);
    else
        finish(QStringLiteral("Connection closed"), true);
}

// ---------------------------------------------------------------------------
// SshSession
// ---------------------------------------------------------------------------

SshSession::SshSession(const Options &options, QObject *parent)
    : TerminalSession(parent)
    , m_options(options)
{
}

SshSession::~SshSession()
{
    destroySession();
}

QString SshSession::displayName() const
{
    return QStringLiteral("SSH");
}

QString SshSession::endpoint() const
{
    if (m_options.user.isEmpty())
        return QStringLiteral("%1:%2").arg(m_options.host).arg(m_options.port);
    return QStringLiteral("%1@%2:%3").arg(m_options.user, m_options.host).arg(m_options.port);
}

QString SshSession::libsshVersion()
{
    return SshSessionWorker::libsshVersion();
}

bool SshSession::resolveKnownHosts(QString *path, QString *error)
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

void SshSession::start()
{
    if (state() != Idle)
        return;

    if (m_options.host.trimmed().isEmpty()) {
        const QString detail = QStringLiteral("No host configured.");
        m_failure = detail;
        setState(Failed, detail);
        emitFinished();
        return;
    }

    QString knownHosts;
    QString error;
    if (!resolveKnownHosts(&knownHosts, &error)) {
        m_failure = error;
        setState(Failed, error);
        emitFinished();
        return;
    }

    m_workerOptions = SshSessionWorker::Options();
    m_workerOptions.host = m_options.host.trimmed();
    m_workerOptions.port = m_options.port;
    m_workerOptions.user = m_options.user.trimmed();
    m_workerOptions.authMethod = (m_options.authMethod == Options::PrivateKey)
                                     ? SshSessionWorker::Options::PrivateKey
                                     : SshSessionWorker::Options::Password;
    m_workerOptions.password = m_options.password;
    m_workerOptions.privateKeyPath = m_options.privateKeyPath;
    m_workerOptions.passphrase = m_options.passphrase;
    m_workerOptions.knownHostsPath = knownHosts;
    m_workerOptions.termType = m_options.termType;
    m_workerOptions.rows = m_pendingRows > 0 ? m_pendingRows : m_options.rows;
    m_workerOptions.columns = m_pendingColumns > 0 ? m_pendingColumns : m_options.columns;

    m_stopRequested = false;
    m_finalStateSet = false;
    m_failure.clear();
    m_closeDetail.clear();
    m_pendingHostKeyId = 0;

    setState(Connecting, QStringLiteral("Connecting to %1:%2…").arg(m_workerOptions.host).arg(m_workerOptions.port));

    m_thread = new QThread();
    m_thread->setObjectName(QStringLiteral("SshSessionThread"));
    SshSessionWorker *worker = new SshSessionWorker(m_workerOptions);
    m_worker = worker;
    worker->moveToThread(m_thread);

    connect(m_thread, &QThread::started, worker, &SshSessionWorker::run);
    connect(m_thread, &QThread::finished, this, &SshSession::onThreadFinished);
    connect(worker, &SshSessionWorker::finished, worker, &QObject::deleteLater);
    connect(worker, &SshSessionWorker::finished, m_thread, &QThread::quit, Qt::DirectConnection);

    connect(worker, &SshSessionWorker::dataReceived, this, [this](const QByteArray &data) {
        if (m_worker)
            m_worker->inFlightBytes.fetch_sub(data.size());
        emitOutput(data);
    });
    connect(worker, &SshSessionWorker::status, this, &SshSession::onWorkerStatus);
    connect(worker, &SshSessionWorker::connected, this, &SshSession::onWorkerConnected);
    connect(worker, &SshSessionWorker::failed, this, &SshSession::onWorkerFailed);
    connect(worker, &SshSessionWorker::finished, this, &SshSession::onWorkerFinished);
    connect(worker, &SshSessionWorker::hostKeyQuestion, this, &SshSession::onWorkerHostKeyQuestion);

    m_thread->start();
}

void SshSession::stop()
{
    if (state() == Idle) {
        setState(Closed, QStringLiteral("Disconnected"));
        emitFinished();
        return;
    }
    if (isFinished())
        return;

    m_stopRequested = true;
    setState(Disconnecting, QStringLiteral("Disconnecting…"));

    if (m_worker) {
        if (m_pendingHostKeyId != 0) {
            m_worker->answerHostKey(m_pendingHostKeyId, false, false);
            m_pendingHostKeyId = 0;
        }
        m_worker->requestStop();
    }

    if (!m_thread) {
        if (!m_finalStateSet) {
            m_finalStateSet = true;
            setState(Closed, QStringLiteral("Disconnected"));
        }
        emitFinished();
    }
}

void SshSession::write(const QByteArray &data)
{
    if (data.isEmpty() || !m_worker)
        return;
    if (state() == Connected)
        m_worker->enqueueInput(data);
}

void SshSession::resize(int rows, int columns)
{
    if (rows <= 0 || columns <= 0)
        return;
    m_pendingRows = rows;
    m_pendingColumns = columns;
    if (m_worker && (state() == Connected || state() == Connecting))
        m_worker->enqueueResize(rows, columns);
}

void SshSession::answerHostKey(bool accept, bool remember)
{
    if (!m_worker || m_pendingHostKeyId == 0)
        return;
    const quint64 id = m_pendingHostKeyId;
    m_pendingHostKeyId = 0;
    m_worker->answerHostKey(id, accept, remember);
}

void SshSession::onWorkerConnected(const QString &message)
{
    if (state() != Connecting)
        return;
    setState(Connected, message);
    if (m_pendingRows > 0 && m_worker)
        m_worker->enqueueResize(m_pendingRows, m_pendingColumns);
}

void SshSession::onWorkerFailed(const QString &message)
{
    m_failure = message;
}

void SshSession::onWorkerStatus(const QString &message)
{
    if (state() == Connecting)
        emit statusMessage(message);
}

void SshSession::onWorkerHostKeyQuestion(quint64 requestId, int status, const QString &fingerprint,
                                         const QString &keyType, bool canRemember)
{
    if (m_stopRequested) {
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

void SshSession::onWorkerFinished(const QString &detail, bool success)
{
    if (m_finalStateSet)
        return;
    m_finalStateSet = true;

    const bool userStopped = m_stopRequested || state() == Disconnecting;
    if (userStopped) {
        m_closeDetail = detail.isEmpty() ? QStringLiteral("Disconnected") : detail;
        setState(Closed, m_closeDetail);
    } else if (success) {
        m_closeDetail = detail.isEmpty() ? QStringLiteral("Connection closed") : detail;
        setState(Closed, m_closeDetail);
    } else {
        const QString message = m_failure.isEmpty() ? detail : m_failure;
        m_closeDetail = message.isEmpty() ? QStringLiteral("Connection failed") : message;
        setState(Failed, m_closeDetail);
    }
    // finished() is emitted from onThreadFinished once the worker thread has ended.
}

void SshSession::onThreadFinished()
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

void SshSession::destroySession()
{
    if (m_worker) {
        if (m_pendingHostKeyId != 0) {
            m_worker->answerHostKey(m_pendingHostKeyId, false, false);
            m_pendingHostKeyId = 0;
        }
        m_worker->requestStop();
    }
    if (m_thread) {
        disconnect(m_thread, nullptr, this, nullptr);
        m_thread->quit();
        if (!m_thread->wait(12000)) {
            m_thread->terminate();
            m_thread->wait(1000);
        }
        if (m_worker)
            delete m_worker.data();
        delete m_thread;
        m_thread = nullptr;
        m_worker = nullptr;
    }
}
