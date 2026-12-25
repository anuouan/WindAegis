#include "TelnetSession.h"

#include "TelnetProtocol.h"

#include <QAbstractSocket>
#include <QMetaObject>
#include <QTcpSocket>
#include <QTimer>

namespace {

QString commandName(uchar command)
{
    switch (command) {
    case TELCMD_WILL: return QStringLiteral("WILL");
    case TELCMD_WONT: return QStringLiteral("WONT");
    case TELCMD_DO: return QStringLiteral("DO");
    case TELCMD_DONT: return QStringLiteral("DONT");
    case TELCMD_SB: return QStringLiteral("SB");
    case TELCMD_SE: return QStringLiteral("SE");
    default: return QStringLiteral("CMD(%1)").arg(static_cast<int>(command));
    }
}

QString optionName(uchar option)
{
    switch (option) {
    case TELOPT_BINARY: return QStringLiteral("BINARY");
    case TELOPT_ECHO: return QStringLiteral("ECHO");
    case TELOPT_SGA: return QStringLiteral("SGA");
    case TELOPT_TTYPE: return QStringLiteral("TTYPE");
    case TELOPT_NAWS: return QStringLiteral("NAWS");
    default: return QStringLiteral("OPT(%1)").arg(static_cast<int>(option));
    }
}

const int kConnectTimeoutMs = 15000;
const int kReadChunkSize = 65536;
const int kMaxSubnegotiationSize = 4096;

} // namespace

TelnetSession::TelnetSession(const Options &options, QObject *parent)
    : TerminalSession(parent)
    , m_options(options)
{
    m_connectTimer.setSingleShot(true);
    m_connectTimer.setInterval(kConnectTimeoutMs);
    connect(&m_connectTimer, &QTimer::timeout, this, &TelnetSession::onConnectTimeout);
}

TelnetSession::~TelnetSession()
{
    m_stopping = true;
    destroySocket();
}

QString TelnetSession::displayName() const
{
    return m_options.telnetNegotiation ? QStringLiteral("Telnet") : QStringLiteral("Raw TCP");
}

QString TelnetSession::endpoint() const
{
    return QStringLiteral("%1:%2").arg(m_options.host).arg(m_options.port);
}

void TelnetSession::start()
{
    if (state() != Idle)
        return;

    if (m_options.host.trimmed().isEmpty()) {
        setState(Failed, QStringLiteral("No host configured."));
        emitFinished();
        return;
    }

    setState(Connecting, QStringLiteral("Connecting to %1:%2…").arg(m_options.host).arg(m_options.port));

    m_stopping = false;
    m_parseState = Normal;
    m_pendingCommand = 0;
    m_sbBuffer.clear();
    m_sbOverflow = false;
    m_nawsEnabled = false;
    m_ttypeEnabled = false;
    m_willNaws = false;
    m_willTtype = false;
    m_willSga = false;
    m_readScheduled = false;

    m_socket = new QTcpSocket(this);
    connect(m_socket, &QTcpSocket::connected, this, &TelnetSession::onConnected);
    connect(m_socket, &QTcpSocket::readyRead, this, &TelnetSession::onReadyRead);
    connect(m_socket, &QTcpSocket::disconnected, this, &TelnetSession::onDisconnected);
    connect(m_socket, &QAbstractSocket::errorOccurred, this, &TelnetSession::onSocketError);

    m_connectTimer.start();
    m_socket->connectToHost(m_options.host.trimmed(), m_options.port);
}

void TelnetSession::stop()
{
    if (state() == Idle) {
        setState(Closed, QStringLiteral("Disconnected"));
        emitFinished();
        return;
    }
    if (isFinished())
        return;

    m_stopping = true;
    finishSession(Closed, QStringLiteral("Disconnected"));
}

void TelnetSession::write(const QByteArray &data)
{
    if (data.isEmpty() || !m_socket || state() != Connected)
        return;

    if (!m_options.telnetNegotiation) {
        writeRaw(data);
        return;
    }

    QByteArray out;
    out.reserve(data.size() + 16);
    auto appendEscaped = [&out](char c) {
        out.append(c);
        if (static_cast<uchar>(c) == TELCMD_IAC)
            out.append(c);
    };

    for (int i = 0; i < data.size(); ++i) {
        const char c = data.at(i);
        if (c == '\r') {
            if (i + 1 >= data.size()) {
                // A trailing CR is a bare carriage return (typically the Enter
                // key): expand it to CR LF so the peer receives a valid NVT
                // end-of-line sequence.
                appendEscaped('\r');
                appendEscaped('\n');
            } else {
                const char next = data.at(i + 1);
                if (next == '\n') {
                    appendEscaped('\r');
                } else if (next == '\0') {
                    // CR NUL is the NVT encoding of a bare carriage return.
                    appendEscaped('\r');
                    appendEscaped('\0');
                    ++i;
                } else {
                    appendEscaped('\r');
                    appendEscaped('\n');
                }
            }
        } else {
            appendEscaped(c);
        }
    }

    writeRaw(out);
}

void TelnetSession::resize(int rows, int columns)
{
    if (rows <= 0 || columns <= 0)
        return;
    m_pendingRows = rows;
    m_pendingColumns = columns;
    if (state() == Connected && m_options.telnetNegotiation && m_nawsEnabled)
        sendWindowSize();
}

void TelnetSession::onConnected()
{
    if (m_stopping)
        return;

    m_connectTimer.stop();
    setState(Connected, QStringLiteral("Connected to %1:%2").arg(m_options.host).arg(m_options.port));

    if (!m_options.telnetNegotiation)
        return;

    // Offer the options a terminal client typically wants to use.
    m_willTtype = true;
    m_willNaws = true;
    m_willSga = true;
    sendNegotiation(TELCMD_WILL, TELOPT_TTYPE);
    sendNegotiation(TELCMD_WILL, TELOPT_NAWS);
    sendNegotiation(TELCMD_WILL, TELOPT_SGA);
}

void TelnetSession::onReadyRead()
{
    m_readScheduled = false;
    if (!m_socket || m_stopping)
        return;

    const QByteArray chunk = m_socket->read(kReadChunkSize);
    if (!chunk.isEmpty()) {
        if (m_options.telnetNegotiation)
            processInput(chunk);
        else
            emitOutput(chunk);
    }

    if (m_socket && m_socket->bytesAvailable() > 0 && !m_readScheduled) {
        m_readScheduled = true;
        QMetaObject::invokeMethod(this, "onReadyRead", Qt::QueuedConnection);
    }
}

void TelnetSession::onDisconnected()
{
    if (m_stopping || isFinished())
        return;
    finishSession(Closed, QStringLiteral("Connection closed by remote host"));
}

void TelnetSession::onSocketError()
{
    if (m_stopping || isFinished() || !m_socket)
        return;

    const QString error = m_socket->errorString();
    if (state() == Connecting)
        finishSession(Failed, QStringLiteral("Connection failed: %1").arg(error));
    else
        finishSession(Closed, QStringLiteral("Connection error: %1").arg(error));
}

void TelnetSession::onConnectTimeout()
{
    if (state() != Connecting || isFinished())
        return;
    finishSession(Failed, QStringLiteral("Connection to %1:%2 timed out.").arg(m_options.host).arg(m_options.port));
}

void TelnetSession::processInput(const QByteArray &data)
{
    QByteArray output;
    output.reserve(data.size());

    for (int i = 0; i < data.size(); ++i) {
        const uchar byte = static_cast<uchar>(data.at(i));
        switch (m_parseState) {
        case Normal:
            if (byte == TELCMD_IAC) {
                m_parseState = Iac;
            } else {
                output.append(static_cast<char>(byte));
            }
            break;

        case Iac:
            if (byte == TELCMD_IAC) {
                output.append(static_cast<char>(TELCMD_IAC));
                m_parseState = Normal;
            } else if (byte == TELCMD_WILL || byte == TELCMD_WONT
                       || byte == TELCMD_DO || byte == TELCMD_DONT) {
                m_pendingCommand = byte;
                m_parseState = byte == TELCMD_WILL ? Will
                             : byte == TELCMD_WONT ? Wont
                             : byte == TELCMD_DO   ? Do
                                                   : Dont;
            } else if (byte == TELCMD_SB) {
                m_sbBuffer.clear();
                m_sbOverflow = false;
                m_parseState = Sb;
            } else {
                // Two-byte command (NOP, GA, DM, AYT, ...) or malformed sequence: ignore.
                m_parseState = Normal;
            }
            break;

        case Will:
            m_parseState = Normal;
            handleOptionCommand(TELCMD_WILL, byte);
            break;

        case Wont:
            m_parseState = Normal;
            handleOptionCommand(TELCMD_WONT, byte);
            break;

        case Do:
            m_parseState = Normal;
            handleOptionCommand(TELCMD_DO, byte);
            break;

        case Dont:
            m_parseState = Normal;
            handleOptionCommand(TELCMD_DONT, byte);
            break;

        case Sb:
            if (byte == TELCMD_IAC) {
                m_parseState = SbIac;
            } else if (m_sbBuffer.size() < kMaxSubnegotiationSize) {
                m_sbBuffer.append(static_cast<char>(byte));
            } else {
                m_sbOverflow = true;
            }
            break;

        case SbIac:
            if (byte == TELCMD_SE) {
                m_parseState = Normal;
                handleSubnegotiation();
                m_sbBuffer.clear();
            } else if (byte == TELCMD_IAC) {
                if (m_sbBuffer.size() < kMaxSubnegotiationSize)
                    m_sbBuffer.append(static_cast<char>(TELCMD_IAC));
                else
                    m_sbOverflow = true;
                m_parseState = Sb;
            } else {
                // Unexpected IAC inside a subnegotiation: treat as data and stay in Sb.
                if (m_sbBuffer.size() < kMaxSubnegotiationSize)
                    m_sbBuffer.append(static_cast<char>(byte));
                else
                    m_sbOverflow = true;
                m_parseState = Sb;
            }
            break;
        }
    }

    if (!output.isEmpty())
        emitOutput(output);
}

void TelnetSession::processTelnetByte(uchar byte)
{
    QByteArray one(1, static_cast<char>(byte));
    processInput(one);
}

void TelnetSession::handleSubnegotiation()
{
    if (m_sbOverflow || m_sbBuffer.isEmpty())
        return;

    const uchar option = static_cast<uchar>(m_sbBuffer.at(0));
    if (option == TELOPT_TTYPE && m_sbBuffer.size() >= 2
        && static_cast<uchar>(m_sbBuffer.at(1)) == TELSUB_SEND) {
        QByteArray payload;
        payload.append(static_cast<char>(TELOPT_TTYPE));
        payload.append(static_cast<char>(TELSUB_IS));
        payload.append(m_options.termType.toUtf8());
        sendSubnegotiation(payload);
        emit negotiationEvent(QStringLiteral("SB TTYPE IS %1").arg(m_options.termType));
    }
}

void TelnetSession::handleOptionCommand(uchar command, uchar option)
{
    emit negotiationEvent(QStringLiteral("← %1 %2").arg(commandName(command), optionName(option)));

    switch (command) {
    case TELCMD_WILL:
        if (option == TELOPT_ECHO || option == TELOPT_SGA
            || option == TELOPT_BINARY || option == TELOPT_TTYPE) {
            sendNegotiation(TELCMD_DO, option);
        } else {
            sendNegotiation(TELCMD_DONT, option);
        }
        break;

    case TELCMD_WONT:
        if (option == TELOPT_NAWS)
            m_nawsEnabled = false;
        if (option == TELOPT_TTYPE)
            m_ttypeEnabled = false;
        sendNegotiation(TELCMD_DONT, option);
        break;

    case TELCMD_DO:
        if (option == TELOPT_NAWS) {
            if (!m_willNaws) {
                m_willNaws = true;
                sendNegotiation(TELCMD_WILL, option);
            }
            m_nawsEnabled = true;
            sendWindowSize();
        } else if (option == TELOPT_TTYPE) {
            if (!m_willTtype) {
                m_willTtype = true;
                sendNegotiation(TELCMD_WILL, option);
            }
            m_ttypeEnabled = true;
        } else if (option == TELOPT_SGA) {
            if (!m_willSga) {
                m_willSga = true;
                sendNegotiation(TELCMD_WILL, option);
            }
        } else if (option == TELOPT_BINARY) {
            sendNegotiation(TELCMD_WILL, option);
        } else {
            sendNegotiation(TELCMD_WONT, option);
        }
        break;

    case TELCMD_DONT:
        if (option == TELOPT_NAWS) {
            m_nawsEnabled = false;
            m_willNaws = false;
        } else if (option == TELOPT_TTYPE) {
            m_ttypeEnabled = false;
            m_willTtype = false;
        } else if (option == TELOPT_SGA) {
            m_willSga = false;
        }
        sendNegotiation(TELCMD_WONT, option);
        break;

    default:
        break;
    }
}

void TelnetSession::writeRaw(const QByteArray &data)
{
    if (!m_socket || m_stopping)
        return;
    m_socket->write(data);
}

void TelnetSession::sendNegotiation(uchar command, uchar option)
{
    QByteArray packet;
    packet.append(static_cast<char>(TELCMD_IAC));
    packet.append(static_cast<char>(command));
    packet.append(static_cast<char>(option));
    writeRaw(packet);
    emit negotiationEvent(QStringLiteral("→ %1 %2").arg(commandName(command), optionName(option)));
}

void TelnetSession::sendSubnegotiation(const QByteArray &payload)
{
    QByteArray packet;
    packet.reserve(payload.size() + 6);
    packet.append(static_cast<char>(TELCMD_IAC));
    packet.append(static_cast<char>(TELCMD_SB));
    for (int i = 0; i < payload.size(); ++i) {
        const char c = payload.at(i);
        packet.append(c);
        if (static_cast<uchar>(c) == TELCMD_IAC)
            packet.append(c);
    }
    packet.append(static_cast<char>(TELCMD_IAC));
    packet.append(static_cast<char>(TELCMD_SE));
    writeRaw(packet);
}

void TelnetSession::sendWindowSize()
{
    const int rows = m_pendingRows > 0 ? m_pendingRows : m_options.rows;
    const int columns = m_pendingColumns > 0 ? m_pendingColumns : m_options.columns;

    QByteArray payload;
    payload.append(static_cast<char>(TELOPT_NAWS));
    payload.append(static_cast<char>((columns >> 8) & 0xFF));
    payload.append(static_cast<char>(columns & 0xFF));
    payload.append(static_cast<char>((rows >> 8) & 0xFF));
    payload.append(static_cast<char>(rows & 0xFF));
    sendSubnegotiation(payload);
    emit negotiationEvent(QStringLiteral("SB NAWS %1x%2").arg(columns).arg(rows));
}

void TelnetSession::destroySocket()
{
    if (!m_socket)
        return;
    QTcpSocket *socket = m_socket;
    m_socket = nullptr;
    socket->disconnect(this);
    socket->abort();
    socket->deleteLater();
}

void TelnetSession::finishSession(State finalState, const QString &detail)
{
    if (isFinished())
        return;
    m_connectTimer.stop();
    m_readScheduled = false;
    destroySocket();
    setState(finalState, detail);
    emitFinished();
}
