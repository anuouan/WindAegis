#pragma once

#include "TerminalSession.h"

#include <QByteArray>
#include <QMutex>
#include <QPointer>
#include <QString>
#include <QThread>
#include <QWaitCondition>

#include <atomic>

/// Worker that runs the blocking libssh session on its own thread.
/// All public methods are thread-safe and may be called from any thread.
class SshSessionWorker : public QObject {
    Q_OBJECT

public:
    struct Options {
        enum AuthMethod { Password, PrivateKey };

        QString host;
        quint16 port = 22;
        QString user;
        AuthMethod authMethod = Password;
        QString password;
        QString privateKeyPath;
        QString passphrase;
        QString knownHostsPath;
        QString termType = QStringLiteral("xterm-256color");
        int rows = 24;
        int columns = 80;
        /// Sends an SSH global keepalive request after this many idle milliseconds.
        /// Values <= 0 disable keepalives (and dead-peer detection).
        int keepaliveIntervalMs = 30000;
        /// Reconnects automatically after a transport loss once the session connected.
        bool autoReconnect = true;
        int reconnectInitialDelayMs = 1000;
        int reconnectMaxDelayMs = 30000;
        int connectTimeoutSeconds = 10;
    };

    explicit SshSessionWorker(const Options &options, QObject *parent = nullptr);
    ~SshSessionWorker() override;

    static QString libsshVersion();

    void requestStop();
    void enqueueInput(const QByteArray &data);
    void enqueueResize(int rows, int columns);
    void answerHostKey(quint64 requestId, bool accept, bool remember);

    std::atomic<int> inFlightBytes{ 0 };

public slots:
    void run();

signals:
    void dataReceived(const QByteArray &data);
    void status(const QString &message);
    void connected(const QString &message);
    void failed(const QString &message);
    void hostKeyQuestion(quint64 requestId, int status, const QString &fingerprint,
                         const QString &keyType, bool canRemember);
    /// Emitted when an established connection is lost and a reconnect is scheduled.
    void reconnecting(const QString &message);
    void finished(const QString &detail, bool success);

private:
    Options m_options;
    std::atomic_bool m_stop{ false };

    mutable QMutex m_mutex;
    QByteArray m_inbox;
    QWaitCondition m_answerCondition;
    quint64 m_pendingRequestId = 0;
    bool m_answerSet = false;
    bool m_answerAccept = false;
    bool m_answerRemember = false;

    std::atomic<int> m_pendingResize{ -1 };

    bool waitForHostKeyAnswer(bool acceptByDefault, bool &accept, bool &remember);
};

/// Interactive SSH session (PTY + shell channel), running libssh on a worker thread.
class SshSession : public TerminalSession {
    Q_OBJECT

public:
    struct Options {
        enum AuthMethod { Password, PrivateKey };
        enum HostKeyPolicy { Ask, AcceptUnknown, RejectUnknown };

        QString host;
        quint16 port = 22;
        QString user;
        AuthMethod authMethod = Password;
        QString password;
        QString privateKeyPath;
        QString passphrase;
        QString knownHostsPath;
        HostKeyPolicy hostKeyPolicy = Ask;
        QString termType = QStringLiteral("xterm-256color");
        int rows = 24;
        int columns = 80;
        int keepaliveIntervalMs = 30000;
        bool autoReconnect = true;
        int reconnectInitialDelayMs = 1000;
        int reconnectMaxDelayMs = 30000;
        int connectTimeoutSeconds = 10;
    };

    explicit SshSession(const Options &options, QObject *parent = nullptr);
    ~SshSession() override;

    QString displayName() const override;
    QString endpoint() const override;

    static QString libsshVersion();
    /// Initializes libssh once for the lifetime of the process. Returns false
    /// when libssh initialization failed. Safe to call from any thread.
    static bool ensureLibsshInitialized();

public slots:
    void start() override;
    void stop() override;
    void write(const QByteArray &data) override;
    void resize(int rows, int columns) override;
    void answerHostKey(bool accept, bool remember) override;

signals:
    void hostKeyPrompt(int status, const QString &fingerprint, const QString &keyType,
                       const QString &host, quint16 port, bool canRemember);
    void statusMessage(const QString &message);

private slots:
    void onWorkerConnected(const QString &message);
    void onWorkerReconnecting(const QString &message);
    void onWorkerFailed(const QString &message);
    void onWorkerFinished(const QString &detail, bool success);
    void onWorkerHostKeyQuestion(quint64 requestId, int status, const QString &fingerprint,
                                 const QString &keyType, bool canRemember);
    void onWorkerStatus(const QString &message);
    void onThreadFinished();

private:
    void destroySession();
    bool resolveKnownHosts(QString *path, QString *error);

    Options m_options;
    SshSessionWorker::Options m_workerOptions;
    QPointer<SshSessionWorker> m_worker;
    QThread *m_thread = nullptr;
    quint64 m_pendingHostKeyId = 0;
    QString m_failure;
    QString m_closeDetail;
    bool m_stopRequested = false;
    bool m_finalStateSet = false;
    int m_pendingRows = 0;
    int m_pendingColumns = 0;
};
