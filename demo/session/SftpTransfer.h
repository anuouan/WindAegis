#pragma once

#include <QByteArray>
#include <QMutex>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QThread>
#include <QWaitCondition>

#include <atomic>

/// Worker that runs a single SFTP upload or download on its own thread using
/// libssh's asynchronous SFTP API (pipelined requests). All public methods are
/// thread-safe and may be called from any thread.
class SftpTransferWorker : public QObject {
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
        int connectTimeoutSeconds = 10;
        QString localPath;
        QString remotePath;
        bool upload = true;
        bool resume = false;
    };

    explicit SftpTransferWorker(const Options &options, QObject *parent = nullptr);
    ~SftpTransferWorker() override;

    /// Stops the worker as quickly as possible (used both for cancellation and
    /// for teardown).
    void requestStop();
    /// Requests cancellation of the transfer; the worker finishes with a
    /// "Cancelled" result and keeps the partially transferred file.
    void cancel();
    void answerHostKey(quint64 requestId, bool accept, bool remember);

public slots:
    void run();

signals:
    void progress(quint64 done, quint64 total, qint64 bytesPerSec);
    void status(const QString &message);
    void hostKeyQuestion(quint64 requestId, int status, const QString &fingerprint,
                         const QString &keyType, bool canRemember);
    void connected(const QString &message);
    void failed(const QString &message);
    void finished(const QString &detail, bool success, quint64 transferred);

private:
    Options m_options;
    std::atomic_bool m_stop{ false };
    std::atomic_bool m_cancel{ false };

    mutable QMutex m_mutex;
    QWaitCondition m_answerCondition;
    quint64 m_pendingRequestId = 0;
    bool m_answerSet = false;
    bool m_answerAccept = false;
    bool m_answerRemember = false;

    bool waitForHostKeyAnswer(bool acceptByDefault, bool &accept, bool &remember);
};

/// Single SFTP file transfer (upload or download), running the worker on a
/// dedicated QThread. Progress is reported as (done, total, bytesPerSec);
/// total is 0 when the size is not known (download without remote stat size).
class SftpTransfer : public QObject {
    Q_OBJECT

public:
    struct Options {
        enum AuthMethod { Password, PrivateKey };
        enum HostKeyPolicy { Ask, AcceptUnknown };

        QString host;
        quint16 port = 22;
        QString user;
        AuthMethod authMethod = Password;
        QString password;
        QString privateKeyPath;
        QString passphrase;
        QString knownHostsPath;
        HostKeyPolicy hostKeyPolicy = Ask;
        int connectTimeoutSeconds = 10;
        QString localPath;
        QString remotePath;
        bool upload = true;
        bool resume = false;
    };

    enum State { Idle, Connecting, Transferring, Finished, Failed, Cancelled };
    Q_ENUM(State)

    explicit SftpTransfer(const Options &options, QObject *parent = nullptr);
    ~SftpTransfer() override;

    State state() const;
    QString stateDetail() const;
    quint64 transferred() const;
    bool isFinished() const;

    static bool ensureLibsshInitialized();

public slots:
    void start();
    void cancel();
    void answerHostKey(bool accept, bool remember);

signals:
    void stateChanged(SftpTransfer::State state, const QString &detail);
    void progress(quint64 done, quint64 total, qint64 bytesPerSec);
    void statusMessage(const QString &message);
    void hostKeyPrompt(int status, const QString &fingerprint, const QString &keyType,
                       const QString &host, quint16 port, bool canRemember);
    void finished(const QString &detail, bool success, quint64 transferred);

private slots:
    void onWorkerProgress(quint64 done, quint64 total, qint64 bytesPerSec);
    void onWorkerStatus(const QString &message);
    void onWorkerHostKeyQuestion(quint64 requestId, int status, const QString &fingerprint,
                                 const QString &keyType, bool canRemember);
    void onWorkerConnected(const QString &message);
    void onWorkerFailed(const QString &message);
    void onWorkerFinished(const QString &detail, bool success, quint64 transferred);
    void onThreadFinished();

private:
    void destroySession();
    bool resolveKnownHosts(QString *path, QString *error);
    void setState(State state, const QString &detail);
    void emitFinished();

    Options m_options;
    SftpTransferWorker::Options m_workerOptions;
    QPointer<SftpTransferWorker> m_worker;
    QThread *m_thread = nullptr;
    quint64 m_pendingHostKeyId = 0;
    QString m_failure;
    QString m_finalDetail;
    bool m_finalSuccess = false;
    State m_state = Idle;
    QString m_detail;
    quint64 m_transferred = 0;
    bool m_stopRequested = false;
    bool m_cancelRequested = false;
    bool m_finalStateSet = false;
    bool m_finishedEmitted = false;
};

Q_DECLARE_METATYPE(SftpTransfer::State)
