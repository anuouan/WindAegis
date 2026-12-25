#include "TerminalTab.h"

#include "Logging.h"
#include "PerformanceMonitor.h"
#include "terminal/TerminalEmulator.h"
#include "terminal/TerminalView.h"
#include "session/LocalSession.h"
#include "session/TelnetSession.h"

#include <QApplication>
#include <QCheckBox>
#include <QElapsedTimer>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QToolButton>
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

    m_findBar = new QWidget(this);
    m_findBar->setObjectName(QStringLiteral("findBar"));
    QHBoxLayout *findLayout = new QHBoxLayout(m_findBar);
    findLayout->setContentsMargins(6, 3, 6, 3);
    findLayout->setSpacing(4);

    m_findEdit = new QLineEdit(m_findBar);
    m_findEdit->setObjectName(QStringLiteral("findEdit"));
    m_findEdit->setPlaceholderText(tr("Find in terminal"));
    m_findEdit->setClearButtonEnabled(true);
    m_findEdit->installEventFilter(this);

    m_findCase = new QCheckBox(tr("Match case"), m_findBar);
    m_findCase->setObjectName(QStringLiteral("findMatchCase"));

    m_findStatus = new QLabel(m_findBar);
    m_findStatus->setObjectName(QStringLiteral("findStatus"));

    m_findPrev = new QToolButton(m_findBar);
    m_findPrev->setObjectName(QStringLiteral("findPrevButton"));
    m_findPrev->setText(tr("Prev"));
    m_findPrev->setToolTip(tr("Previous match (Shift+Enter)"));
    m_findPrev->setEnabled(false);

    m_findNext = new QToolButton(m_findBar);
    m_findNext->setObjectName(QStringLiteral("findNextButton"));
    m_findNext->setText(tr("Next"));
    m_findNext->setToolTip(tr("Next match (Enter)"));
    m_findNext->setEnabled(false);

    m_findClose = new QToolButton(m_findBar);
    m_findClose->setObjectName(QStringLiteral("findCloseButton"));
    m_findClose->setText(tr("Close"));
    m_findClose->setToolTip(tr("Close find bar (Esc)"));

    findLayout->addWidget(m_findEdit, 1);
    findLayout->addWidget(m_findCase);
    findLayout->addWidget(m_findStatus);
    findLayout->addWidget(m_findPrev);
    findLayout->addWidget(m_findNext);
    findLayout->addWidget(m_findClose);
    m_findBar->hide();
    layout->addWidget(m_findBar);

    m_view = new TerminalView(this);
    layout->addWidget(m_view, 1);

    connect(m_findEdit, &QLineEdit::textChanged, this, [this](const QString &text) {
        m_view->setSearchQuery(text, m_findCase->isChecked());
    });
    connect(m_findCase, &QCheckBox::toggled, this, [this](bool checked) {
        m_view->setSearchQuery(m_findEdit->text(), checked);
    });
    connect(m_findPrev, &QToolButton::clicked, m_view, &TerminalView::findPrevious);
    connect(m_findNext, &QToolButton::clicked, m_view, &TerminalView::findNext);
    connect(m_findClose, &QToolButton::clicked, this, &TerminalTab::hideFindBar);
    connect(m_view, &TerminalView::searchResultsChanged, this, [this](int, int) {
        updateFindStatus();
    });
    connect(m_view, &TerminalView::findRequested, this, &TerminalTab::showFindBar);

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
        if (m_view && m_view->emulator()) {
            QElapsedTimer feedTimer;
            feedTimer.start();
            m_view->emulator()->feed(data);
            Perf::recordFeed(data.size(), feedTimer.nsecsElapsed());
        }
    });
    connect(m_session, &TerminalSession::stateChanged, this, &TerminalTab::onStateChanged);
    connect(m_session, &TerminalSession::finished, this, &TerminalTab::onSessionFinished);

    // Reflect the state right away for transports that report synchronously.
    m_state = TerminalSession::Connecting;
    updateTitle();

    m_connectTimer.start();
    qInfo(lcSession()).noquote()
        << QStringLiteral("session start: tab='%1' protocol=%2 endpoint=%3")
               .arg(m_title, ConnectionProfile::protocolToString(m_profile.protocol), endpoint());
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
    if (m_session && !m_session->isFinished()) {
        qInfo(lcSession()).noquote()
            << QStringLiteral("session stop requested: tab='%1' state=%2")
                   .arg(m_title, QString::number(static_cast<int>(m_state)));
        m_session->stop();
    }
}

void TerminalTab::onStateChanged(TerminalSession::State state, const QString &detail)
{
    m_state = state;
    m_stateDetail = detail;
    const qint64 elapsedMs = m_connectTimer.isValid() ? m_connectTimer.elapsed() : -1;
    if (state == TerminalSession::Connected) {
        qInfo(lcSession()).noquote()
            << QStringLiteral("session connected: tab='%1' endpoint=%2 connectMs=%3")
                   .arg(m_title, endpoint()).arg(elapsedMs);
    } else if (state == TerminalSession::Failed) {
        qWarning(lcSession()).noquote()
            << QStringLiteral("session failed: tab='%1' endpoint=%2 afterMs=%3 detail='%4'")
                   .arg(m_title, endpoint()).arg(elapsedMs).arg(detail);
    } else if (state == TerminalSession::Closed) {
        qInfo(lcSession()).noquote()
            << QStringLiteral("session closed: tab='%1' endpoint=%2 afterMs=%3 detail='%4'")
                   .arg(m_title, endpoint()).arg(elapsedMs).arg(detail);
    } else {
        qDebug(lcSession()).noquote()
            << QStringLiteral("session state changed: tab='%1' state=%2 detail='%3'")
                   .arg(m_title).arg(static_cast<int>(state)).arg(detail);
    }
    emit stateChanged(state, detail);
}

void TerminalTab::onSessionFinished()
{
    qInfo(lcSession()).noquote()
        << QStringLiteral("session finished: tab='%1' endpoint=%2 state=%3 afterMs=%4")
               .arg(m_title, endpoint()).arg(static_cast<int>(m_state))
               .arg(m_connectTimer.isValid() ? m_connectTimer.elapsed() : -1);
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

bool TerminalTab::isFindBarVisible() const
{
    return m_findBar && m_findBar->isVisible();
}

void TerminalTab::showFindBar()
{
    if (!m_findBar)
        return;
    qDebug(lcUi()).noquote()
        << QStringLiteral("find bar shown: tab='%1' queryLength=%2").arg(m_title).arg(m_findEdit->text().size());
    m_findBar->show();
    if (!m_findEdit->text().isEmpty()) {
        if (m_findEdit->text() != m_view->searchQuery()
            || m_findCase->isChecked() != m_view->isSearchCaseSensitive()) {
            m_view->setSearchQuery(m_findEdit->text(), m_findCase->isChecked());
        }
    }
    updateFindStatus();
    m_findEdit->setFocus(Qt::ShortcutFocusReason);
    m_findEdit->selectAll();
}

void TerminalTab::hideFindBar()
{
    if (!m_findBar)
        return;
    const bool wasVisible = m_findBar->isVisible();
    if (wasVisible) {
        qDebug(lcUi()).noquote()
            << QStringLiteral("find bar hidden: tab='%1'").arg(m_title);
    }
    m_findBar->hide();
    m_view->clearSearch();
    updateFindStatus();
    if (wasVisible)
        m_view->focusTerminal();
}

void TerminalTab::updateFindStatus()
{
    if (!m_findStatus || !m_view || !m_findEdit || !m_findPrev || !m_findNext)
        return;
    const int total = m_view->searchMatchCount();
    const int current = m_view->currentSearchMatch();
    if (m_findEdit->text().isEmpty()) {
        m_findStatus->clear();
    } else if (total == 0) {
        m_findStatus->setText(tr("No results"));
    } else {
        m_findStatus->setText(tr("%1 of %2").arg(current + 1).arg(total));
    }
    m_findPrev->setEnabled(total > 0);
    m_findNext->setEnabled(total > 0);
}

bool TerminalTab::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_findEdit && event->type() == QEvent::KeyPress) {
        QKeyEvent *keyEvent = static_cast<QKeyEvent *>(event);
        if (keyEvent->key() == Qt::Key_Escape) {
            hideFindBar();
            return true;
        }
        if (keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter) {
            if (keyEvent->modifiers() & Qt::ShiftModifier)
                m_view->findPrevious();
            else
                m_view->findNext();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}
