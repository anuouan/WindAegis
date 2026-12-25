#include "TerminalSession.h"

TerminalSession::TerminalSession(QObject *parent)
    : QObject(parent)
{
    static bool registered = false;
    if (!registered) {
        qRegisterMetaType<TerminalSession::State>("TerminalSession::State");
        registered = true;
    }
}

TerminalSession::~TerminalSession() = default;

bool TerminalSession::isFinished() const
{
    return m_state == Closed || m_state == Failed || m_state == Idle;
}

void TerminalSession::resize(int rows, int columns)
{
    Q_UNUSED(rows);
    Q_UNUSED(columns);
}

void TerminalSession::answerHostKey(bool accept, bool remember)
{
    Q_UNUSED(accept);
    Q_UNUSED(remember);
}

void TerminalSession::setState(State state, const QString &detail)
{
    if (m_state == state && m_stateDetail == detail)
        return;
    m_state = state;
    m_stateDetail = detail;
    emit stateChanged(m_state, m_stateDetail);
}

void TerminalSession::emitOutput(const QByteArray &data)
{
    if (!data.isEmpty())
        emit output(data);
}

void TerminalSession::emitFinished()
{
    if (m_finishedEmitted)
        return;
    m_finishedEmitted = true;
    emit finished();
}
