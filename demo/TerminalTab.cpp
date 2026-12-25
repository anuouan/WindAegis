#include "TerminalTab.h"

#include "terminal/TerminalEmulator.h"
#include "terminal/TerminalView.h"
#include "session/LocalSession.h"
#include "session/TelnetSession.h"

#include <QApplication>
#include <QVBoxLayout>

TerminalTab::TerminalTab(const ConnectionProfile &profile, QWidget *parent)
    : QWidget(parent)
    , m_profile(profile)
    , m_title(profile.name)
{
    setObjectName(QStringLiteral("terminalTab"));

    QVBoxLayout *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    m_view = new TerminalView(this);
    layout->addWidget(m_view);

    connect(m_view, &TerminalView::dataWritten, this, [this](const QByteArray &data) {
        if (m_session && m_session->isConnected())
            m_session->write(data);
    });
    connect(m_view, &TerminalView::titleChanged, this, &TerminalTab::onViewTitleChanged);
    connect(m_view, &TerminalView::sizeInCharsChanged, this, &TerminalTab::onViewSizeChanged);
    connect(m_view, &TerminalView::bell, this, &TerminalTab::onBell);
}

TerminalTab::~TerminalTab()
{
    // Tear the session down without emitting callbacks into a partially
    // destroyed owner.
    TerminalSession *session = m_session;
    m_session = nullptr;
    if (!session)
        return;
    session->disconnect(this);
    if (!session->isFinished())
        session->stop();
    delete session;
}

void TerminalTab::destroySession()
{
    TerminalSession *session = m_session;
    m_session = nullptr;
    if (!session)
        return;
    session->disconnect(this);
    if (!session->isFinished())
        session->stop();
    session->deleteLater();
}

QString TerminalTab::stateDetail() const
{
    if (!m_stateDetail.isEmpty())
        return m_stateDetail;
    switch (m_state) {
    case TerminalSession::Idle:
        return tr("Not connected");
    case TerminalSession::Connecting:
        return tr("Connecting…");
    case TerminalSession::Connected:
        return tr("Connected");
    case TerminalSession::Disconnecting:
        return tr("Disconnecting…");
    case TerminalSession::Closed:
        return tr("Disconnected");
    case TerminalSession::Failed:
        return tr("Failed");
    }
    return QString();
}

bool TerminalTab::isActiveSession() const
{
    return m_state == TerminalSession::Connecting || m_state == TerminalSession::Connected
           || m_state == TerminalSession::Disconnecting;
}

bool TerminalTab::isFinished() const
{
    return m_state == TerminalSession::Idle || m_state == TerminalSession::Closed
           || m_state == TerminalSession::Failed;
}

void TerminalTab::startSession(const ConnectionCredentials &credentials,
                               SshSession::Options::HostKeyPolicy policy)
{
    destroySession();

    m_credentials = credentials;
    m_hasCredentials = true;
    m_hostKeyPolicy = policy;
    m_stateDetail.clear();
    m_state = TerminalSession::Idle;

    TerminalEmulator *emulator = m_view->emulator();
    emulator->reset(true);
    m_customTitle.clear();
    updateTitle();

    const int rows = emulator->rows();
    const int columns = emulator->columns();

    switch (m_profile.protocol) {
    case ConnectionProtocol::Local: {
        LocalSession::Options options;
        options.command = m_profile.localCommand;
        options.arguments = m_profile.localArguments;
        options.workingDirectory = m_profile.workingDirectory;
        options.rows = rows;
        options.columns = columns;
        LocalSession *session = new LocalSession(options, this);
        m_session = session;
        break;
    }
    case ConnectionProtocol::Telnet:
    case ConnectionProtocol::RawTcp: {
        TelnetSession::Options options;
        options.host = m_profile.host;
        options.port = m_profile.port;
        options.telnetNegotiation = m_profile.protocol == ConnectionProtocol::Telnet;
        options.rows = rows;
        options.columns = columns;
        TelnetSession *session = new TelnetSession(options, this);
        connect(session, &TelnetSession::negotiationEvent, this, [this](const QString &description) {
            emit statusMessage(description);
        });
        m_session = session;
        break;
    }
    case ConnectionProtocol::Ssh: {
        SshSession::Options options;
        options.host = m_profile.host;
        options.port = m_profile.port;
        options.user = m_profile.username;
        options.authMethod = m_profile.sshAuth == SshAuth::PrivateKey ? SshSession::Options::PrivateKey
                                                                       : SshSession::Options::Password;
        options.password = m_credentials.password;
        options.privateKeyPath = m_profile.privateKeyPath;
        options.passphrase = m_credentials.passphrase;
        options.hostKeyPolicy = m_hostKeyPolicy;
        options.rows = rows;
        options.columns = columns;
        SshSession *session = new SshSession(options, this);
        connect(session, &SshSession::hostKeyPrompt, this, &TerminalTab::hostKeyPrompt);
        connect(session, &SshSession::statusMessage, this, &TerminalTab::statusMessage);
        m_session = session;
        break;
    }
    }

    if (!m_session)
        return;

    connect(m_session, &TerminalSession::output, this, [this](const QByteArray &data) {
        if (m_view && m_view->emulator())
            m_view->emulator()->feed(data);
    });
    connect(m_session, &TerminalSession::stateChanged, this, &TerminalTab::onStateChanged);
    connect(m_session, &TerminalSession::finished, this, &TerminalTab::onSessionFinished);

    // Reflect the state right away for transports that report synchronously.
    m_state = TerminalSession::Connecting;
    updateTitle();

    m_session->start();
    if (m_session) {
        const TerminalSession::State current = m_session->state();
        if (current != m_state)
            onStateChanged(current, m_session->stateDetail());
    }
    m_view->focusTerminal();
}

void TerminalTab::restartSession()
{
    startSession(m_credentials, m_hostKeyPolicy);
}

void TerminalTab::stopSession()
{
    if (m_session && !m_session->isFinished())
        m_session->stop();
}

void TerminalTab::onStateChanged(TerminalSession::State state, const QString &detail)
{
    m_state = state;
    m_stateDetail = detail;
    emit stateChanged(state, detail);
}

void TerminalTab::onSessionFinished()
{
    emit sessionFinished();
}

void TerminalTab::onViewTitleChanged(const QString &title)
{
    m_customTitle = title.trimmed();
    updateTitle();
}

void TerminalTab::updateTitle()
{
    QString title;
    if (!m_customTitle.isEmpty()) {
        title = m_customTitle;
    } else {
        title = m_profile.name;
        if (title.isEmpty())
            title = m_profile.endpointText();
    }

    if (m_state == TerminalSession::Connecting)
        title += tr(" (connecting…)");
    else if (m_state == TerminalSession::Failed)
        title += tr(" (failed)");

    if (title != m_title) {
        m_title = title;
        emit titleChanged(m_title);
    }
}

void TerminalTab::onViewSizeChanged(int rows, int columns)
{
    if (m_session && (m_session->state() == TerminalSession::Connected
                      || m_session->state() == TerminalSession::Connecting))
        m_session->resize(rows, columns);
}

void TerminalTab::onBell()
{
    QApplication::beep();
    emit bell();
}
