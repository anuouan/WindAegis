#include "SshSession.h"
#include "Logging.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QMetaObject>

#include <libssh/libssh.h>

#include <mutex>

// libssh 0.11.5 does not export ssh_send_keepalive() from the static library
// build, but ssh_global_request() is exported and is what the keepalive helper
// uses internally. Declare it here rather than including libssh's internal
// channels.h header.
extern "C" {
int ssh_global_request(ssh_session session, const char *request, ssh_buffer buffer, int reply);
}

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

const int kMaxInboxBytes = 8 * 1024 * 1024;
const int kFlushThreshold = 32 * 1024;
const int kMaxInFlightBytes = 4 * 1024 * 1024;
const int kReadTimeoutMs = 30;
const int kDefaultConnectTimeoutSeconds = 10;
const int kStopPollMs = 50;
const int kDefaultReconnectInitialDelayMs = 1000;
const int kDefaultReconnectMaxDelayMs = 30000;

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
    auto finish = [this](const QString &detail, bool success) {
        emit finished(detail, success);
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
    const QByteArray term = m_options.termType.toUtf8();
    const int port = static_cast<int>(m_options.port);
    const long connectTimeout = m_options.connectTimeoutSeconds > 0
                                    ? static_cast<long>(m_options.connectTimeoutSeconds)
                                    : static_cast<long>(kDefaultConnectTimeoutSeconds);
    const int keepaliveIntervalMs = m_options.keepaliveIntervalMs;
    const bool autoReconnect = m_options.autoReconnect;

    int rows = m_options.rows > 0 ? m_options.rows : 24;
    int columns = m_options.columns > 0 ? m_options.columns : 80;

    // Retry bookkeeping for the attempt loop.
    int attempt = 0;
    int reconnectDelayMs = m_options.reconnectInitialDelayMs > 0
                               ? m_options.reconnectInitialDelayMs
                               : kDefaultReconnectInitialDelayMs;
    int maxReconnectDelayMs = m_options.reconnectMaxDelayMs > 0
                                  ? m_options.reconnectMaxDelayMs
                                  : kDefaultReconnectMaxDelayMs;
    if (maxReconnectDelayMs < reconnectDelayMs)
        maxReconnectDelayMs = reconnectDelayMs;
    bool everConnected = false;

    // Emits reconnecting and waits out the backoff while remaining responsive to
    // requestStop(), then doubles the delay for the next attempt (capped).
    auto scheduleReconnectAfterLoss = [this, &reconnectDelayMs, &maxReconnectDelayMs,
                                       &attempt](const QString &message) {
        emit reconnecting(message);
        qWarning(lcSession()).noquote() << "scheduling reconnect in" << reconnectDelayMs << "ms"
                                        << "(attempt" << attempt << ")";
        QElapsedTimer waitTimer;
        waitTimer.start();
        while (waitTimer.elapsed() < reconnectDelayMs && !m_stop.load())
            QThread::msleep(kStopPollMs);
        reconnectDelayMs = reconnectDelayMs * 2;
        if (reconnectDelayMs > maxReconnectDelayMs)
            reconnectDelayMs = maxReconnectDelayMs;
    };

    while (!m_stop.load()) {
        ++attempt;

        if (attempt > 1) {
            emit status(QStringLiteral("Reconnecting to %1:%2… (attempt %3)")
                            .arg(m_options.host).arg(m_options.port).arg(attempt - 1));
        } else {
            emit status(QStringLiteral("Connecting to %1:%2…").arg(m_options.host).arg(m_options.port));
        }
        qInfo(lcSession()).noquote() << "ssh connect attempt" << attempt
                                     << "endpoint=" << QStringLiteral("%1@%2:%3")
                                                               .arg(QString::fromUtf8(user), QString::fromUtf8(host))
                                                               .arg(port);

        ssh_session session = ssh_new();
        if (session == nullptr) {
            qWarning(lcSession()).noquote() << "ssh_new failed";
            failNow(QStringLiteral("Failed to allocate an SSH session."));
            return;
        }

        // Per-attempt counters; zero-initialized and outliving the session.
        struct ssh_counter_struct socketCounter {};
        struct ssh_counter_struct rawCounter {};

        auto cleanup = [&session, &socketCounter, &rawCounter](ssh_channel ch, bool graceful) {
            if (session == nullptr)
                return;
            // ssh_channel_close()/ssh_channel_send_eof() flush through a blocking
            // wait; only do that when the transport is healthy, otherwise a dead
            // peer would stall shutdown for the full timeout.
            if (ch != nullptr) {
                if (graceful && sessionHealthy(session)) {
                    ssh_channel_send_eof(ch);
                    ssh_channel_close(ch);
                }
                ssh_channel_free(ch);
            }
            ssh_set_counters(session, nullptr, nullptr);
            ssh_disconnect(session);
            ssh_free(session);
            session = nullptr;
            Q_UNUSED(socketCounter);
            Q_UNUSED(rawCounter);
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
        // Leave StrictHostKeyChecking at libssh's default (enabled). Setting it to 0
        // makes ssh_session_is_known_server() report SSH_KNOWN_HOSTS_OK for hosts
        // that are not in known_hosts at all, which would bypass host key prompts
        // and never persist new host keys.
        if (rc == SSH_OK && !knownHosts.isEmpty())
            rc = ssh_options_set(session, SSH_OPTIONS_KNOWNHOSTS, knownHosts.constData());

        if (rc != SSH_OK) {
            const QString message = QStringLiteral("Invalid SSH options: %1")
                                        .arg(fromSshString(ssh_get_error(session)));
            qWarning(lcSession()).noquote() << "ssh options rejected:" << message;
            cleanup(nullptr, false);
            failNow(message);
            return;
        }

        if (ssh_connect(session) != SSH_OK) {
            const QString detail = sshErrorDetail(session);
            const QString message = QStringLiteral("Connection failed: %1").arg(detail);
            qWarning(lcSession()).noquote() << "ssh_connect failed:" << detail;
            cleanup(nullptr, false);
            // A failed connect is transient: retry if we already had a session,
            // otherwise surface it immediately (preserves initial-connect errors).
            if (everConnected && autoReconnect && !m_stop.load()) {
                scheduleReconnectAfterLoss(message);
                continue;
            }
            if (m_stop.load()) {
                emit failed(QStringLiteral("Connection cancelled."));
                finish(QStringLiteral("Disconnected"), false);
            } else {
                failNow(message);
            }
            return;
        }

        qInfo(lcSession()).noquote() << "ssh connected" << QStringLiteral("banner=") + fromSshString(ssh_get_serverbanner(session))
                                     << QStringLiteral("kex=") + fromSshString(ssh_get_kex_algo(session))
                                     << QStringLiteral("cipher=") + fromSshString(ssh_get_cipher_in(session))
                                     << QStringLiteral("hmac=") + fromSshString(ssh_get_hmac_in(session));

        // --- Host key verification ---------------------------------------
        bool hostKeyRejected = false;
        bool hostKeyCancelled = false;
        QString hostKeyFailure;
        {
            const enum ssh_known_hosts_e known = ssh_session_is_known_server(session);
            if (known == SSH_KNOWN_HOSTS_OK) {
                emit status(QStringLiteral("Host key verified."));
                qInfo(lcSession()).noquote() << "host key verified";
            } else if (known == SSH_KNOWN_HOSTS_ERROR) {
                hostKeyFailure = QStringLiteral("Host key verification failed: %1")
                                     .arg(fromSshString(ssh_get_error(session)));
                qWarning(lcSession()).noquote() << "host key verification error:" << hostKeyFailure;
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
                    qWarning(lcSession()).noquote() << "host key not accepted";
                } else {
                    if (remember && canRemember) {
                        if (ssh_session_update_known_hosts(session) != SSH_OK)
                            emit status(QStringLiteral("Warning: could not save host key to known_hosts: %1")
                                            .arg(fromSshString(ssh_get_error(session))));
                    }
                }
            }
        }

        if (hostKeyCancelled) {
            cleanup(nullptr, false);
            emit failed(QStringLiteral("Connection cancelled."));
            finish(QStringLiteral("Disconnected"), false);
            return;
        }
        if (hostKeyRejected || !hostKeyFailure.isEmpty()) {
            cleanup(nullptr, false);
            failNow(hostKeyFailure);
            return;
        }

        if (m_stop.load()) {
            cleanup(nullptr, false);
            emit failed(QStringLiteral("Connection cancelled."));
            finish(QStringLiteral("Disconnected"), false);
            return;
        }

        // --- Authentication ---------------------------------------------
        emit status(QStringLiteral("Authenticating…"));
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
                    // ssh_pki_import_privkey_file() does not touch the session error
                    // buffer, so reporting ssh_get_error() here would surface a
                    // stale message from the earlier userauth_none() attempt.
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
                qWarning(lcSession()).noquote() << "authentication failed:"
                                                << (authCancelled ? QStringLiteral("cancelled") : authFailure);
            }
        }
        if (authCancelled) {
            cleanup(nullptr, false);
            emit failed(QStringLiteral("Connection cancelled."));
            finish(QStringLiteral("Disconnected"), false);
            return;
        }
        if (authPermanentFailure) {
            cleanup(nullptr, false);
            emit failed(authFailure);
            finish(authFailure, false);
            return;
        }
        qInfo(lcSession()).noquote() << "authentication succeeded"
                                     << (m_options.authMethod == Options::PrivateKey ? "method=privatekey"
                                                                                     : "method=password");

        // --- Shell channel -----------------------------------------------
        ssh_channel channel = ssh_channel_new(session);
        if (channel == nullptr) {
            const QString message = QStringLiteral("Failed to open SSH channel: %1")
                                        .arg(fromSshString(ssh_get_error(session)));
            qWarning(lcSession()).noquote() << "channel alloc failed:" << message;
            cleanup(nullptr, false);
            if (everConnected && autoReconnect && !m_stop.load()) {
                scheduleReconnectAfterLoss(message);
                continue;
            }
            if (m_stop.load()) {
                emit failed(QStringLiteral("Connection cancelled."));
                finish(QStringLiteral("Disconnected"), false);
            } else {
                failNow(message);
            }
            return;
        }

        QString channelFailure;
        bool channelFailed = false;
        if (ssh_channel_open_session(channel) != SSH_OK) {
            channelFailure = QStringLiteral("Failed to open SSH session: %1")
                                 .arg(fromSshString(ssh_get_error(session)));
            channelFailed = true;
        } else if (ssh_channel_request_pty_size(channel, term.constData(), columns, rows) != SSH_OK) {
            channelFailure = QStringLiteral("Failed to request a PTY: %1")
                                 .arg(fromSshString(ssh_get_error(session)));
            channelFailed = true;
        } else if (ssh_channel_request_shell(channel) != SSH_OK) {
            channelFailure = QStringLiteral("Failed to start a remote shell: %1")
                                 .arg(fromSshString(ssh_get_error(session)));
            channelFailed = true;
        }
        if (channelFailed) {
            qWarning(lcSession()).noquote() << "channel setup failed:" << channelFailure;
            cleanup(channel, false);
            channel = nullptr;
            if (everConnected && autoReconnect && !m_stop.load()) {
                scheduleReconnectAfterLoss(channelFailure);
                continue;
            }
            if (m_stop.load()) {
                emit failed(QStringLiteral("Connection cancelled."));
                finish(QStringLiteral("Disconnected"), false);
            } else {
                failNow(channelFailure);
            }
            return;
        }

        everConnected = true;
        // Reset reconnect backoff after a successful connection.
        reconnectDelayMs = m_options.reconnectInitialDelayMs > 0 ? m_options.reconnectInitialDelayMs
                                                                : kDefaultReconnectInitialDelayMs;
        emit connected(QStringLiteral("Connected to %1@%2:%3")
                           .arg(m_options.user, m_options.host).arg(m_options.port));
        qInfo(lcSession()).noquote() << "ssh shell ready"
                                     << QStringLiteral("attempt=") + QString::number(attempt);

        // Track inbound traffic for dead-peer detection and keepalives.
        ssh_set_counters(session, &socketCounter, &rawCounter);
        QElapsedTimer idleTimer;
        idleTimer.start();
        quint64 lastObservedInboundBytes = rawCounter.in_bytes;
        qint64 lastInboundAt = idleTimer.elapsed();
        qint64 lastKeepaliveAt = -1;
        bool keepaliveDeniedLogged = false;

        // --- Interactive I/O loop ----------------------------------------
        QByteArray pendingOut;
        QString failure;
        bool remoteClosed = false;
        bool transportLoss = false;
        bool writeFailed = false;
        int transportErrorCode = 0;
        char buffer[32768];

        while (!m_stop.load()) {
            const int packed = m_pendingResize.exchange(-1);
            if (packed >= 0) {
                const int newRows = packed >> 16;
                const int newCols = packed & 0xFFFF;
                if (newRows != rows || newCols != columns) {
                    rows = newRows;
                    columns = newCols;
                    if (sessionHealthy(session))
                        ssh_channel_change_pty_size(channel, columns, rows);
                }
            }

            if (!sessionHealthy(session)) {
                transportLoss = true;
                failure = QStringLiteral("Connection lost: %1").arg(sshErrorDetail(session));
                break;
            }

            QByteArray input;
            {
                QMutexLocker locker(&m_mutex);
                if (!m_inbox.isEmpty())
                    input.swap(m_inbox);
            }
            writeFailed = false;
            while (!input.isEmpty() && !m_stop.load()) {
                const int written = ssh_channel_write(channel, input.constData(),
                                                      static_cast<uint32_t>(input.size()));
                if (written == SSH_ERROR) {
                    const int code = ssh_get_error_code(session);
                    const bool channelGone = !sessionHealthy(session)
                                             || ssh_channel_is_closed(channel)
                                             || ssh_channel_is_eof(channel)
                                             || code == SSH_REQUEST_DENIED;
                    if (channelGone && sessionHealthy(session)) {
                        remoteClosed = true;
                    } else {
                        transportLoss = true;
                        transportErrorCode = code;
                        failure = QStringLiteral("Write failed: %1").arg(sshErrorDetail(session));
                    }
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
                const bool channelGone = ssh_channel_is_closed(channel) || ssh_channel_is_eof(channel);
                if (channelGone && sessionHealthy(session)) {
                    remoteClosed = true;
                } else {
                    transportLoss = true;
                    failure = QStringLiteral("Read failed: %1").arg(sshErrorDetail(session));
                }
                break;
            } else if (n == 0 && ssh_channel_is_eof(channel)) {
                remoteClosed = true;
                break;
            } else if (n != SSH_AGAIN && n != 0 && n != SSH_EOF) {
                const bool channelGone = ssh_channel_is_closed(channel) || ssh_channel_is_eof(channel);
                if (channelGone && sessionHealthy(session)) {
                    remoteClosed = true;
                } else {
                    transportLoss = true;
                    failure = QStringLiteral("Read failed: %1").arg(sshErrorDetail(session));
                }
                break;
            }

            if (!pendingOut.isEmpty() && (pendingOut.size() >= kFlushThreshold || n <= 0)) {
                inFlightBytes.fetch_add(pendingOut.size());
                emit dataReceived(pendingOut);
                pendingOut.clear();
            }

            // Keepalive / dead-peer detection (only when enabled).
            if (keepaliveIntervalMs > 0) {
                if (rawCounter.in_bytes != lastObservedInboundBytes) {
                    lastObservedInboundBytes = rawCounter.in_bytes;
                    lastInboundAt = idleTimer.elapsed();
                }
                const qint64 now = idleTimer.elapsed();
                const qint64 idleFor = now - lastInboundAt;
                if (idleFor >= keepaliveIntervalMs * 3) {
                    transportLoss = true;
                    failure = QStringLiteral("Connection timed out (no response from server).");
                    break;
                }
                if (idleFor >= keepaliveIntervalMs
                    && (lastKeepaliveAt < 0 || now - lastKeepaliveAt >= keepaliveIntervalMs)) {
                    lastKeepaliveAt = now;
                    // Send a global keepalive request without blocking the I/O loop:
                    // non-blocking mode returns SSH_AGAIN while the reply is pending;
                    // a server refusal (SSH_REQUEST_DENIED) still proves the session
                    // is alive, while any other error means the transport is gone.
                    int pollRc = SSH_AGAIN;
                    for (int attempts = 0; attempts < 3 && pollRc == SSH_AGAIN && !m_stop.load(); ++attempts) {
                        ssh_set_blocking(session, 0);
                        pollRc = ssh_global_request(session, "keepalive@openssh.com", nullptr, 1);
                        ssh_set_blocking(session, 1);
                        if (pollRc == SSH_AGAIN)
                            QThread::msleep(1);
                    }
                    if (pollRc != SSH_OK && pollRc != SSH_AGAIN) {
                        if (ssh_get_error_code(session) == SSH_REQUEST_DENIED) {
                            if (!keepaliveDeniedLogged) {
                                keepaliveDeniedLogged = true;
                                qDebug(lcSession()).noquote() << "keepalive denied by server; session still responsive";
                            }
                        } else {
                            transportLoss = true;
                            failure = QStringLiteral("Connection lost during keepalive: %1")
                                          .arg(sshErrorDetail(session));
                            break;
                        }
                    }
                }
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

        // Decide how to finish: user stop, transport loss, or clean remote close.
        Q_UNUSED(transportErrorCode);

        if (stopped) {
            cleanup(channel, true);
            finish(QStringLiteral("Disconnected"), true);
            return;
        }

        if (transportLoss || !failure.isEmpty()) {
            // Flush any remainder first (done above), then drop the dead session.
            cleanup(channel, false);
            channel = nullptr;

            const QString message = failure.isEmpty() ? QStringLiteral("Connection lost.") : failure;
            qWarning(lcSession()).noquote() << "ssh transport lost:" << message;

            // Clear stale input queued for the dead connection so it is not
            // replayed into a fresh shell after reconnecting.
            {
                QMutexLocker locker(&m_mutex);
                m_inbox.clear();
            }

            if (autoReconnect) {
                scheduleReconnectAfterLoss(message);
                continue;
            }
            emit failed(message);
            finish(message, false);
            return;
        }

        // Clean remote close: eof/closed on a healthy session.
        cleanup(channel, false);
        channel = nullptr;
        if (remoteClosed)
            finish(QStringLiteral("Connection closed by remote host"), true);
        else
            finish(QStringLiteral("Connection closed"), true);
        return;
    }

    // stop was requested before/during the attempt loop.
    finish(QStringLiteral("Disconnected"), true);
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

bool SshSession::ensureLibsshInitialized()
{
    // ssh_init()/ssh_finalize() maintain a global reference counter inside
    // libssh. Pairing them per worker means a worker that does not reach its
    // finalize (for example while being torn down) skews that counter relative
    // to other live sessions. Initialize once for the process instead and let
    // libssh's own static destructor tear the library down at process exit.
    static std::once_flag once;
    static int result = SSH_ERROR;
    std::call_once(once, []() {
        result = ssh_init();
        if (result == SSH_OK) {
            qInfo(lcSession()).noquote() << "libssh initialized:"
                                         << fromSshString(ssh_version(0));
        } else {
            qWarning(lcSession()).noquote() << "libssh initialization failed";
        }
    });
    return result == SSH_OK;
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
    if (m_options.port == 0) {
        const QString detail = QStringLiteral("Invalid port: 0 (expected 1-65535).");
        m_failure = detail;
        setState(Failed, detail);
        emitFinished();
        return;
    }
    if (m_options.connectTimeoutSeconds < 0) {
        const QString detail = QStringLiteral("Invalid connect timeout: %1 seconds (expected 0 or greater).")
                                   .arg(m_options.connectTimeoutSeconds);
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
    m_workerOptions.keepaliveIntervalMs = m_options.keepaliveIntervalMs;
    m_workerOptions.autoReconnect = m_options.autoReconnect;
    m_workerOptions.reconnectInitialDelayMs = m_options.reconnectInitialDelayMs;
    m_workerOptions.reconnectMaxDelayMs = m_options.reconnectMaxDelayMs;
    m_workerOptions.connectTimeoutSeconds = m_options.connectTimeoutSeconds;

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
    connect(worker, &SshSessionWorker::reconnecting, this, &SshSession::onWorkerReconnecting);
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
    m_failure.clear();
    setState(Connected, message);
    if (m_pendingRows > 0 && m_worker)
        m_worker->enqueueResize(m_pendingRows, m_pendingColumns);
}

void SshSession::onWorkerReconnecting(const QString &message)
{
    if (state() == Connected || state() == Connecting) {
        setState(Connecting, message);
        emit statusMessage(message);
    }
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
    if (!m_thread)
        return;

    QThread *thread = m_thread;
    QPointer<SshSessionWorker> worker = m_worker;
    m_thread = nullptr;
    m_worker = nullptr;

    disconnect(thread, nullptr, this, nullptr);
    if (worker)
        disconnect(worker.data(), nullptr, this, nullptr);

    thread->quit();
    // The worker polls m_stop every <=30 ms in its I/O loop and every 50 ms
    // while waiting out a reconnect backoff. The one blocking call that can
    // outlast that is ssh_connect(), bounded by connectTimeoutSeconds.
    const int connectTimeoutSeconds = m_options.connectTimeoutSeconds > 0
                                          ? m_options.connectTimeoutSeconds
                                          : kDefaultConnectTimeoutSeconds;
    const int joinTimeoutMs = qMax(12000, (connectTimeoutSeconds + 5) * 1000);
    if (thread->wait(joinTimeoutMs)) {
        // The worker thread has ended. Tear down the worker and thread from
        // this thread: nothing can touch them any more. The QPointer is null
        // if the worker's deleteLater already ran.
        if (worker)
            delete worker.data();
        delete thread;
        return;
    }

    // A worker stuck inside libssh (for example a blocking connect or a
    // stalled send) must not be killed with QThread::terminate(): doing so can
    // leave libssh/mbedTLS mutexes locked or its global state corrupt. Leave
    // the thread to finish on its own (requestStop() is already set) and
    // reclaim both objects once it actually ends.
    qWarning(lcSession()).noquote()
        << "ssh worker thread did not stop within" << joinTimeoutMs
        << "ms; detaching it to finish in the background";
    connect(thread, &QThread::finished, thread, [thread, worker]() {
        if (worker)
            delete worker.data();
        thread->deleteLater();
    });
}
