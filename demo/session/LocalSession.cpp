#include "LocalSession.h"

#include "ConPty.h"

#include <QFileInfo>

namespace {
const int kFinalizeDelayMs = 200;
}

LocalSession::LocalSession(const Options &options, QObject *parent)
    : TerminalSession(parent)
    , m_options(options)
{
    m_drainTimer.setSingleShot(true);
    m_drainTimer.setInterval(0);
    connect(&m_drainTimer, &QTimer::timeout, this, &LocalSession::onPtyReadyRead);

    m_finalizeTimer.setSingleShot(true);
    m_finalizeTimer.setInterval(kFinalizeDelayMs);
    connect(&m_finalizeTimer, &QTimer::timeout, this, &LocalSession::finalizeClose);
}

LocalSession::~LocalSession()
{
    m_drainTimer.stop();
    m_finalizeTimer.stop();
    cleanupPty();
}

QString LocalSession::displayName() const
{
    const QFileInfo info(m_options.command);
    const QString base = info.fileName().isEmpty() ? m_options.command : info.fileName();
    return QStringLiteral("Local — %1").arg(base);
}

QString LocalSession::endpoint() const
{
    return QStringLiteral("Local (%1)").arg(m_options.command);
}

void LocalSession::start()
{
    if (state() != Idle)
        return;

    if (m_options.command.trimmed().isEmpty()) {
        setState(Failed, QStringLiteral("No local command configured."));
        emitFinished();
        return;
    }

    if (!ConPty::isAvailable()) {
        setState(Failed, QStringLiteral("ConPTY is not available (Windows 10 1809 or later is required)."));
        emitFinished();
        return;
    }

    setState(Connecting, QStringLiteral("Starting %1…").arg(m_options.command));

    m_pty = new ConPty();
    connect(m_pty, &Pty::readyRead, this, [this]() {
        // Coalesce bursts of 512-byte reads into a single drain on the event loop.
        if (!m_closing && !m_drainTimer.isActive())
            m_drainTimer.start();
    });
    connect(m_pty, &Pty::errorOccurred, this, &LocalSession::onPtyError);

    const int rows = m_pendingRows > 0 ? m_pendingRows : m_options.rows;
    const int columns = m_pendingColumns > 0 ? m_pendingColumns : m_options.columns;

    if (!m_pty->createProcess(m_options.command, m_options.arguments, m_options.workingDirectory,
                              QStringList(), static_cast<qint16>(rows), static_cast<qint16>(columns))) {
        QString error = m_pty->errorString();
        if (error.trimmed().isEmpty())
            error = QStringLiteral("Failed to start %1.").arg(m_options.command);
        cleanupPty();
        setState(Failed, error.trimmed());
        emitFinished();
        return;
    }

    setState(Connected, QStringLiteral("Running %1 (ConPTY %2x%3)").arg(m_options.command).arg(rows).arg(columns));
}

void LocalSession::stop()
{
    if (state() == Idle) {
        setState(Closed, QStringLiteral("Disconnected"));
        emitFinished();
        return;
    }
    if (isFinished())
        return;

    m_closing = true;
    m_finalizeTimer.stop();
    m_drainTimer.stop();
    drain();
    cleanupPty();
    setState(Closed, QStringLiteral("Disconnected"));
    emitFinished();
}

void LocalSession::write(const QByteArray &data)
{
    if (data.isEmpty() || !m_pty || state() != Connected)
        return;
    m_pty->write(data);
}

void LocalSession::resize(int rows, int columns)
{
    if (rows <= 0 || columns <= 0)
        return;
    m_pendingRows = rows;
    m_pendingColumns = columns;
    if (m_pty && state() == Connected)
        m_pty->resizeWindow(static_cast<qint16>(rows), static_cast<qint16>(columns));
}

void LocalSession::onPtyReadyRead()
{
    drain();
}

void LocalSession::onPtyError()
{
    if (m_closing || !m_pty)
        return;
    if (state() != Connected && state() != Connecting)
        return;

    const QString detail = m_pty->errorString().trimmed();
    m_exitDetail = detail.isEmpty() ? QStringLiteral("Process exited") : detail;
    m_closing = true;

    // The process has exited, but output still sitting in the pipe may not have
    // reached the buffer yet. Keep draining for a short grace period.
    if (!m_finalizeTimer.isActive())
        m_finalizeTimer.start();
}

void LocalSession::finalizeClose()
{
    m_drainTimer.stop();
    drain();
    cleanupPty();
    m_closing = false;

    setState(Closed, m_exitDetail.isEmpty() ? QStringLiteral("Process exited") : m_exitDetail);
    emitFinished();
}

void LocalSession::drain()
{
    if (!m_pty)
        return;
    const QByteArray data = m_pty->readAll();
    if (!data.isEmpty())
        emitOutput(data);
}

void LocalSession::cleanupPty()
{
    if (!m_pty)
        return;
    ConPty *pty = m_pty;
    m_pty = nullptr;
    pty->disconnect(this);
    delete pty;
}
