#pragma once

#include "TerminalSession.h"

#include <QByteArray>
#include <QString>
#include <QTimer>

class QTcpSocket;

// Telnet (RFC 854) or raw TCP client session. Runs entirely on the GUI thread
// using QTcpSocket's asynchronous API.
class TelnetSession : public TerminalSession
{
    Q_OBJECT
public:
    struct Options {
        QString host;
        quint16 port = 23;
        QString termType = QStringLiteral("xterm-256color");
        bool telnetNegotiation = true;
        int rows = 24;
        int columns = 80;
    };

    explicit TelnetSession(const Options &options, QObject *parent = nullptr);
    ~TelnetSession() override;

    QString displayName() const override;
    QString endpoint() const override;

public slots:
    void start() override;
    void stop() override;
    void write(const QByteArray &data) override;
    void resize(int rows, int columns) override;

signals:
    void negotiationEvent(const QString &description);

private slots:
    void onConnected();
    void onReadyRead();
    void onDisconnected();
    void onSocketError();
    void onConnectTimeout();

private:
    enum ParseState {
        Normal,
        Iac,
        Will,
        Wont,
        Do,
        Dont,
        Sb,
        SbIac
    };

    void processInput(const QByteArray &data);
    void processTelnetByte(uchar byte);
    void handleSubnegotiation();
    void handleOptionCommand(uchar command, uchar option);
    void writeRaw(const QByteArray &data);
    void sendNegotiation(uchar command, uchar option);
    void sendSubnegotiation(const QByteArray &payload);
    void sendWindowSize();
    void destroySocket();
    void finishSession(State finalState, const QString &detail);

    Options m_options;
    QTcpSocket *m_socket = nullptr;
    QTimer m_connectTimer;
    ParseState m_parseState = Normal;
    uchar m_pendingCommand = 0;
    QByteArray m_sbBuffer;
    bool m_sbOverflow = false;
    bool m_nawsEnabled = false;
    bool m_ttypeEnabled = false;
    bool m_willNaws = false;
    bool m_willTtype = false;
    bool m_willSga = false;
    int m_pendingRows = 0;
    int m_pendingColumns = 0;
    bool m_readScheduled = false;
    bool m_stopping = false;
};
