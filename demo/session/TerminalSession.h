#pragma once

#include <QByteArray>
#include <QMetaType>
#include <QObject>
#include <QString>

// Abstract base class for a terminal connection (local shell, Telnet, SSH...).
// All methods are expected to be called from the thread that owns the object
// (the GUI thread); transports that block must do so on a worker thread.
class TerminalSession : public QObject
{
    Q_OBJECT
public:
    enum State {
        Idle,
        Connecting,
        Connected,
        Disconnecting,
        Closed,
        Failed
    };
    Q_ENUM(State)

    explicit TerminalSession(QObject *parent = nullptr);
    ~TerminalSession() override;

    virtual QString displayName() const = 0;
    virtual QString endpoint() const = 0;

    State state() const { return m_state; }
    QString stateDetail() const { return m_stateDetail; }
    bool isConnected() const { return m_state == Connected; }
    bool isFinished() const;

public slots:
    virtual void start() = 0;
    virtual void stop() = 0;
    virtual void write(const QByteArray &data) = 0;
    virtual void resize(int rows, int columns);
    virtual void answerHostKey(bool accept, bool remember);

signals:
    void output(const QByteArray &data);
    void stateChanged(TerminalSession::State state, const QString &detail);
    void finished();

protected:
    void setState(State state, const QString &detail = QString());
    void emitOutput(const QByteArray &data);
    void emitFinished();

private:
    State m_state = Idle;
    QString m_stateDetail;
    bool m_finishedEmitted = false;
};

Q_DECLARE_METATYPE(TerminalSession::State)
