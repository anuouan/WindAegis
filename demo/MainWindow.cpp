#include "MainWindow.h"

#include "ConnectionDialog.h"
#include "ConnectionStore.h"
#include "Logging.h"
#include "PerformanceMonitor.h"
#include "TerminalTab.h"
#include "Theme.h"
#include "session/SftpTransfer.h"
#include "session/TerminalSession.h"
#include "terminal/TerminalEmulator.h"
#include "terminal/TerminalView.h"

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressDialog>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTabWidget>
#include <QTextCursor>
#include <QThread>
#include <QTimer>
#include <QToolBar>
#include <QVBoxLayout>
#include <QWidget>

#include <climits>
#include <cstdlib>
#include <string>

#include <oniguruma.h>

#include "CircularBuffer.h"
#include "ConPty.h"
#include "Cryptographic.h"
#include "MemoryPointer.h"
#include "PopupWidget.h"
#include "ScopeGuard.h"
#include "ScrollBar.h"
#include "Splitter.h"
#include "TelnetProtocol.h"
#include "ThreadLocal.h"

namespace {

const char kActNewConnection[] = "actNewConnection";
const char kActNewLocalShell[] = "actNewLocalShell";
const char kActQuit[] = "actQuit";
const char kActTelnetInspector[] = "actTelnetInspector";
const char kActCryptoUtilities[] = "actCryptoUtilities";
const char kActWidgetsShowcase[] = "actWidgetsShowcase";
const char kActSftpTransfer[] = "actSftpTransfer";
const char kActFind[] = "actFind";
const char kActAbout[] = "actAbout";

// Extra item data role: true for protocol group header rows in the sidebar.
const int kSidebarGroupRole = Qt::UserRole + 1;

QString formatByteCount(quint64 bytes) {
	const char *units[] = { "B", "KB", "MB", "GB", "TB" };
	double value = static_cast<double>(bytes);
	int unit = 0;
	while (value >= 1024.0 && unit < 4) {
		value /= 1024.0;
		++unit;
	}
	return unit == 0 ? QStringLiteral("%1 B").arg(bytes)
					 : QStringLiteral("%1 %2").arg(value, 0, 'f', 1).arg(QLatin1String(units[unit]));
}

QPlainTextEdit *createMonospaceOutput(QWidget *parent) {
	QPlainTextEdit *edit = new QPlainTextEdit(parent);
	edit->setReadOnly(true);
	edit->setLineWrapMode(QPlainTextEdit::NoWrap);
	QFont font(QStringLiteral("Consolas"));
	font.setStyleHint(QFont::Monospace);
	font.setPointSize(10);
	edit->setFont(font);
	return edit;
}

// Group headers are disabled and non-selectable; profile rows carry the id.
bool isProfileSidebarItem(const QListWidgetItem *item) {
	return item && !item->data(kSidebarGroupRole).toBool();
}

QString sidebarGroupLabel(ConnectionProtocol protocol, int count) {
	return QString::fromUtf8("\xE2\x96\xBE ") + ConnectionProfile::protocolDisplayName(protocol)
		   + QStringLiteral(" (%1)").arg(count);
}

QString telnetStateName(TelnetOptionState state) {
	switch (state) {
	case TELOPT_STATE_INACTIVE:
		return QStringLiteral("inactive");
	case TELOPT_STATE_ACTIVE:
		return QStringLiteral("active");
	case TELOPT_STATE_INACTIVE_REQUESTED:
		return QStringLiteral("inactive, requested");
	case TELOPT_STATE_ACTIVE_REQUESTED:
		return QStringLiteral("active, requested");
	}
	return QStringLiteral("unknown");
}

} // namespace

MainWindow::MainWindow(QWidget *parent, int perfHeartbeatMs)
	: QMainWindow(parent) {
	setObjectName(QStringLiteral("mainWindow"));
	setWindowTitle(QStringLiteral("WindTerm Terminal (Qt %1, libssh %2)")
					   .arg(QString::fromLatin1(qVersion()), SshSession::libsshVersion()));
	resize(1200, 780);

	m_store = new ConnectionStore(this);
	connect(m_store, &ConnectionStore::changed, this, &MainWindow::onStoreChanged);

	createActions();
	createMenus();
	createToolBar();

	m_splitter = new QSplitter(Qt::Horizontal, this);
	m_splitter->setObjectName(QStringLiteral("mainSplitter"));
	m_splitter->setChildrenCollapsible(false);
	m_sidebar = createSidebar();
	m_splitter->addWidget(m_sidebar);

	m_stack = new QStackedWidget(m_splitter);
	m_welcomePage = createWelcomePage();
	m_stack->addWidget(m_welcomePage);

	m_tabs = new QTabWidget(m_stack);
	m_tabs->setObjectName(QStringLiteral("sessionTabs"));
	m_tabs->setDocumentMode(true);
	m_tabs->setMovable(true);
	m_tabs->setTabsClosable(true);
	connect(m_tabs, &QTabWidget::currentChanged, this, &MainWindow::onTabChanged);
	connect(m_tabs, &QTabWidget::tabCloseRequested, this, &MainWindow::onTabCloseRequested);
	m_stack->addWidget(m_tabs);
	m_stack->setCurrentWidget(m_welcomePage);

	m_splitter->addWidget(m_stack);
	m_splitter->setStretchFactor(0, 0);
	m_splitter->setStretchFactor(1, 1);
	m_splitter->setSizes({ 260, 940 });
	setCentralWidget(m_splitter);

	// Status bar.
	statusBar()->setSizeGripEnabled(true);
	m_statusLabel = new QLabel(tr("Ready"));
	m_statusLabel->setMinimumWidth(140);
	statusBar()->addWidget(m_statusLabel, 1);
	m_endpointLabel = new QLabel;
	m_endpointLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
	statusBar()->addPermanentWidget(m_endpointLabel);
	m_cursorLabel = new QLabel;
	m_cursorLabel->setMinimumWidth(110);
	statusBar()->addPermanentWidget(m_cursorLabel);
	m_sizeLabel = new QLabel;
	m_sizeLabel->setMinimumWidth(60);
	statusBar()->addPermanentWidget(m_sizeLabel);

	m_statusTimer = new QTimer(this);
	m_statusTimer->setInterval(200);
	connect(m_statusTimer, &QTimer::timeout, this, &MainWindow::updateStatus);
	m_statusTimer->start();

	// Connection profiles.
	QString loadError;
	const bool loaded = m_store->load(&loadError);
	rebuildConnectionList();
	if (!loaded && !loadError.isEmpty()) {
		statusBar()->showMessage(loadError, 8000);
		qWarning(lcApp()).noquote()
			<< QStringLiteral("failed to load saved connections: %1").arg(loadError);
	}

	// Restore window layout.
	{
		QSettings settings;
		const QByteArray geometry = settings.value(QStringLiteral("window/geometry")).toByteArray();
		if (!geometry.isEmpty())
			restoreGeometry(geometry);
		const QByteArray state = settings.value(QStringLiteral("window/state")).toByteArray();
		if (!state.isEmpty())
			restoreState(state);
		const QByteArray splitterState = settings.value(QStringLiteral("window/splitter")).toByteArray();
		if (!splitterState.isEmpty())
			m_splitter->restoreState(splitterState);
		const bool sidebarVisible = settings.value(QStringLiteral("window/sidebarVisible"), true).toBool();
		m_sidebar->setVisible(sidebarVisible);
	}

	updateStatus();
	updateActions();

	qInfo(lcPerf()).noquote()
		<< QStringLiteral("startup: main window constructed at +%1 ms (profiles=%2, tabs=%3)")
			.arg(Perf::uptimeMs())
			.arg(m_store->profiles().size())
			.arg(m_tabs->count());
	m_perf = new PerformanceMonitor([this]() { return sessionSummary(); }, this);
	m_perf->start(perfHeartbeatMs);
}

MainWindow::~MainWindow() {
	shutdownSftpTransfer();
	shutdownSessions();
	if (m_perf)
		m_perf->stop();
	qInfo(lcApp()).noquote()
		<< QStringLiteral("main window destroyed at +%1 ms").arg(Perf::uptimeMs());
}

QString MainWindow::sessionSummary() const {
	int terminalTabs = 0;
	int connected = 0;
	int connecting = 0;
	int failed = 0;
	int closed = 0;
	int other = 0;
	if (m_tabs) {
		for (int i = 0; i < m_tabs->count(); ++i) {
			TerminalTab *tab = qobject_cast<TerminalTab *>(m_tabs->widget(i));
			if (!tab)
				continue;
			++terminalTabs;
			switch (tab->state()) {
			case TerminalSession::Connected:
				++connected;
				break;
			case TerminalSession::Connecting:
				++connecting;
				break;
			case TerminalSession::Failed:
				++failed;
				break;
			case TerminalSession::Closed:
				++closed;
				break;
			default:
				++other;
				break;
			}
		}
	}
	return QStringLiteral("terminalTabs=%1 connected=%2 connecting=%3 failed=%4 closed=%5 other=%6")
		.arg(terminalTabs)
		.arg(connected)
		.arg(connecting)
		.arg(failed)
		.arg(closed)
		.arg(other);
}

// ---------------------------------------------------------------------------
// App shell
// ---------------------------------------------------------------------------

QWidget *MainWindow::createSidebar() {
	QWidget *panel = new QWidget(this);
	panel->setObjectName(QStringLiteral("connectionSidebar"));
	panel->setMinimumWidth(190);

	QVBoxLayout *layout = new QVBoxLayout(panel);
	layout->setContentsMargins(6, 6, 6, 6);
	layout->setSpacing(6);

	QLabel *heading = new QLabel(tr("Connections"), panel);
	QFont headingFont = heading->font();
	headingFont.setBold(true);
	heading->setFont(headingFont);
	layout->addWidget(heading);

	m_connectionList = new QListWidget(panel);
	m_connectionList->setObjectName(QStringLiteral("connectionList"));
	m_connectionList->setSelectionMode(QAbstractItemView::SingleSelection);
	m_connectionList->setContextMenuPolicy(Qt::CustomContextMenu);
	m_connectionList->setAlternatingRowColors(false);
	m_connectionList->setWordWrap(false);
	layout->addWidget(m_connectionList, 1);

	connect(m_connectionList, &QListWidget::itemSelectionChanged, this, &MainWindow::onConnectionSelectionChanged);
	connect(m_connectionList, &QListWidget::itemActivated, this, &MainWindow::onConnectionActivated);
	connect(m_connectionList, &QListWidget::customContextMenuRequested, this, &MainWindow::showConnectionContextMenu);

	QGridLayout *buttons = new QGridLayout;
	buttons->setSpacing(6);
	QPushButton *connectButton = new QPushButton(tr("Connect"), panel);
	connectButton->setToolTip(tr("Connect to the selected profile (or double-click it)"));
	QPushButton *newButton = new QPushButton(tr("New…"), panel);
	newButton->setToolTip(tr("Create a new connection profile"));
	QPushButton *editButton = new QPushButton(tr("Edit…"), panel);
	QPushButton *deleteButton = new QPushButton(tr("Delete"), panel);
	buttons->addWidget(connectButton, 0, 0, 1, 2);
	buttons->addWidget(newButton, 1, 0);
	buttons->addWidget(editButton, 1, 1);
	buttons->addWidget(deleteButton, 2, 0, 1, 2);
	layout->addLayout(buttons);

	connect(connectButton, &QPushButton::clicked, this, &MainWindow::onConnectSelected);
	connect(newButton, &QPushButton::clicked, this, &MainWindow::onNewConnection);
	connect(editButton, &QPushButton::clicked, this, &MainWindow::onEditConnection);
	connect(deleteButton, &QPushButton::clicked, this, &MainWindow::onDeleteConnection);

	return panel;
}

QWidget *MainWindow::createWelcomePage() {
	QWidget *page = new QWidget(this);
	page->setObjectName(QStringLiteral("welcomePage"));
	QVBoxLayout *outer = new QVBoxLayout(page);
	outer->addStretch(1);

	QLabel *title = new QLabel(tr("WindTerm Terminal"), page);
	QFont titleFont = title->font();
	titleFont.setPointSize(qMax(20, titleFont.pointSize() + 10));
	titleFont.setBold(true);
	title->setFont(titleFont);
	title->setAlignment(Qt::AlignCenter);
	outer->addWidget(title);

	QLabel *subtitle = new QLabel(tr("Connect to a local shell, an SSH host, a Telnet service or a raw TCP endpoint."), page);
	subtitle->setAlignment(Qt::AlignCenter);
	subtitle->setStyleSheet(QStringLiteral("color: palette(mid);"));
	outer->addWidget(subtitle);
	outer->addSpacing(18);

	QHBoxLayout *buttons = new QHBoxLayout;
	buttons->setSpacing(12);
	buttons->addStretch(1);
	QPushButton *newButton = new QPushButton(tr("New Connection…"), page);
	newButton->setDefault(true);
	QPushButton *localButton = new QPushButton(tr("Start Local Shell"), page);
	buttons->addWidget(newButton);
	buttons->addWidget(localButton);
	buttons->addStretch(1);
	outer->addLayout(buttons);
	outer->addSpacing(14);

	QLabel *hint = new QLabel(
		tr("Double-click a saved connection in the sidebar to open it.\n"
		   "Passwords and passphrases are kept in memory for the session and are never written to disk."),
		page);
	hint->setAlignment(Qt::AlignCenter);
	hint->setWordWrap(true);
	hint->setStyleSheet(QStringLiteral("color: palette(mid);"));
	outer->addWidget(hint);
	outer->addStretch(2);

	connect(newButton, &QPushButton::clicked, this, &MainWindow::onNewConnection);
	connect(localButton, &QPushButton::clicked, this, &MainWindow::startConPty);
	return page;
}

void MainWindow::createActions() {
	// --- File ---
	QAction *newConnection = new QAction(tr("New Connection…"), this);
	newConnection->setObjectName(QLatin1String(kActNewConnection));
	newConnection->setShortcut(QKeySequence(QStringLiteral("Ctrl+N")));
	connect(newConnection, &QAction::triggered, this, &MainWindow::onNewConnection);

	QAction *newLocal = new QAction(tr("New Local Shell"), this);
	newLocal->setObjectName(QLatin1String(kActNewLocalShell));
	newLocal->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+T")));
	connect(newLocal, &QAction::triggered, this, &MainWindow::startConPty);

	QAction *quit = new QAction(tr("Quit"), this);
	quit->setObjectName(QLatin1String(kActQuit));
	quit->setShortcut(QKeySequence(QStringLiteral("Ctrl+Q")));
	quit->setMenuRole(QAction::QuitRole);
	connect(quit, &QAction::triggered, this, &QWidget::close);

	// --- Connection list ---
	m_actConnectSelected = new QAction(tr("Connect"), this);
	connect(m_actConnectSelected, &QAction::triggered, this, &MainWindow::onConnectSelected);
	m_actEditConnection = new QAction(tr("Edit…"), this);
	connect(m_actEditConnection, &QAction::triggered, this, &MainWindow::onEditConnection);
	m_actDeleteConnection = new QAction(tr("Delete"), this);
	connect(m_actDeleteConnection, &QAction::triggered, this, &MainWindow::onDeleteConnection);

	// --- Edit ---
	m_actCopy = new QAction(tr("Copy"), this);
	m_actCopy->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+C")));
	connect(m_actCopy, &QAction::triggered, this, &MainWindow::onCopy);

	m_actPaste = new QAction(tr("Paste"), this);
	m_actPaste->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+V")));
	connect(m_actPaste, &QAction::triggered, this, &MainWindow::onPaste);

	m_actSelectAll = new QAction(tr("Select All"), this);
	m_actSelectAll->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+A")));
	connect(m_actSelectAll, &QAction::triggered, this, &MainWindow::onSelectAll);

	m_actFind = new QAction(tr("Find…"), this);
	m_actFind->setObjectName(QLatin1String(kActFind));
	m_actFind->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+F")));
	connect(m_actFind, &QAction::triggered, this, &MainWindow::onFind);

	m_actClearScrollback = new QAction(tr("Clear Scrollback"), this);
	connect(m_actClearScrollback, &QAction::triggered, this, &MainWindow::onClearScrollback);

	m_actResetTerminal = new QAction(tr("Reset Terminal"), this);
	connect(m_actResetTerminal, &QAction::triggered, this, &MainWindow::onResetTerminal);

	// --- View ---
	m_actZoomIn = new QAction(tr("Zoom In"), this);
	m_actZoomIn->setShortcut(QKeySequence(Qt::CTRL + Qt::Key_Equal));
	connect(m_actZoomIn, &QAction::triggered, this, &MainWindow::onZoomIn);

	m_actZoomOut = new QAction(tr("Zoom Out"), this);
	m_actZoomOut->setShortcut(QKeySequence(Qt::CTRL + Qt::Key_Minus));
	connect(m_actZoomOut, &QAction::triggered, this, &MainWindow::onZoomOut);

	m_actZoomReset = new QAction(tr("Reset Zoom"), this);
	m_actZoomReset->setShortcut(QKeySequence(Qt::CTRL + Qt::Key_0));
	connect(m_actZoomReset, &QAction::triggered, this, &MainWindow::onZoomReset);

	m_actToggleSidebar = new QAction(tr("Show Sidebar"), this);
	m_actToggleSidebar->setCheckable(true);
	m_actToggleSidebar->setChecked(true);
	m_actToggleSidebar->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+B")));
	connect(m_actToggleSidebar, &QAction::triggered, this, &MainWindow::onToggleSidebar);

	m_actDarkTheme = new QAction(tr("Dark Theme"), this);
	m_actDarkTheme->setCheckable(true);
	m_actDarkTheme->setChecked(ThemeSupport::current(qApp) == Theme::Dark);
	m_actDarkTheme->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+D")));
	connect(m_actDarkTheme, &QAction::triggered, this, &MainWindow::onToggleDarkTheme);

	// --- Session ---
	m_actReconnect = new QAction(tr("Reconnect"), this);
	m_actReconnect->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+R")));
	connect(m_actReconnect, &QAction::triggered, this, &MainWindow::onReconnect);

	m_actDisconnect = new QAction(tr("Disconnect"), this);
	connect(m_actDisconnect, &QAction::triggered, this, &MainWindow::onDisconnect);

	m_actCloseTab = new QAction(tr("Close Tab"), this);
	m_actCloseTab->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+W")));
	connect(m_actCloseTab, &QAction::triggered, this, &MainWindow::onCloseTab);

	// --- Tools ---
	QAction *telnetInspector = new QAction(tr("Telnet Inspector"), this);
	telnetInspector->setObjectName(QLatin1String(kActTelnetInspector));
	connect(telnetInspector, &QAction::triggered, this, &MainWindow::onShowTelnetInspector);

	QAction *cryptoUtilities = new QAction(tr("Crypto && Utilities"), this);
	cryptoUtilities->setObjectName(QLatin1String(kActCryptoUtilities));
	connect(cryptoUtilities, &QAction::triggered, this, &MainWindow::onShowCryptoUtilities);

	QAction *widgetsShowcase = new QAction(tr("Widgets Showcase"), this);
	widgetsShowcase->setObjectName(QLatin1String(kActWidgetsShowcase));
	connect(widgetsShowcase, &QAction::triggered, this, &MainWindow::onShowWidgets);

	m_actSftpTransfer = new QAction(tr("SFTP Transfer…"), this);
	m_actSftpTransfer->setObjectName(QLatin1String(kActSftpTransfer));
	connect(m_actSftpTransfer, &QAction::triggered, this, &MainWindow::onSftpTransfer);

	// --- Help ---
	QAction *about = new QAction(tr("About"), this);
	about->setObjectName(QLatin1String(kActAbout));
	about->setMenuRole(QAction::AboutRole);
	connect(about, &QAction::triggered, this, &MainWindow::onAbout);
}

void MainWindow::createMenus() {
	auto action = [this](const char *name) { return findChild<QAction *>(QLatin1String(name)); };

	QMenu *fileMenu = menuBar()->addMenu(tr("&File"));
	fileMenu->addAction(action(kActNewConnection));
	fileMenu->addAction(action(kActNewLocalShell));
	fileMenu->addSeparator();
	fileMenu->addAction(m_actCloseTab);
	fileMenu->addSeparator();
	fileMenu->addAction(action(kActQuit));

	QMenu *editMenu = menuBar()->addMenu(tr("&Edit"));
	editMenu->addAction(m_actCopy);
	editMenu->addAction(m_actPaste);
	editMenu->addAction(m_actSelectAll);
	editMenu->addAction(m_actFind);
	editMenu->addSeparator();
	editMenu->addAction(m_actClearScrollback);
	editMenu->addAction(m_actResetTerminal);

	QMenu *viewMenu = menuBar()->addMenu(tr("&View"));
	viewMenu->addAction(m_actZoomIn);
	viewMenu->addAction(m_actZoomOut);
	viewMenu->addAction(m_actZoomReset);
	viewMenu->addSeparator();
	viewMenu->addAction(m_actToggleSidebar);
	viewMenu->addAction(m_actDarkTheme);

	QMenu *sessionMenu = menuBar()->addMenu(tr("&Session"));
	sessionMenu->addAction(m_actReconnect);
	sessionMenu->addAction(m_actDisconnect);
	sessionMenu->addSeparator();
	sessionMenu->addAction(m_actCloseTab);

	QMenu *toolsMenu = menuBar()->addMenu(tr("&Tools"));
	toolsMenu->addAction(action(kActTelnetInspector));
	toolsMenu->addAction(action(kActCryptoUtilities));
	toolsMenu->addAction(action(kActWidgetsShowcase));
	toolsMenu->addAction(action(kActSftpTransfer));

	QMenu *helpMenu = menuBar()->addMenu(tr("&Help"));
	helpMenu->addAction(action(kActAbout));
}

void MainWindow::createToolBar() {
	auto action = [this](const char *name) { return findChild<QAction *>(QLatin1String(name)); };

	QToolBar *toolbar = addToolBar(tr("Main"));
	toolbar->setObjectName(QStringLiteral("mainToolBar"));
	toolbar->setMovable(false);
	toolbar->setToolButtonStyle(Qt::ToolButtonTextOnly);
	toolbar->addAction(action(kActNewConnection));
	toolbar->addAction(action(kActNewLocalShell));
	toolbar->addSeparator();
	toolbar->addAction(m_actReconnect);
	toolbar->addAction(m_actDisconnect);
	toolbar->addAction(m_actCloseTab);
	toolbar->addSeparator();
	toolbar->addAction(m_actCopy);
	toolbar->addAction(m_actPaste);
	toolbar->addAction(m_actFind);
	toolbar->addSeparator();
	toolbar->addAction(m_actZoomIn);
	toolbar->addAction(m_actZoomOut);
	toolbar->addAction(m_actZoomReset);
}

void MainWindow::rebuildConnectionList(const QString &selectId) {
	if (!m_connectionList)
		return;

	const QVector<ConnectionProfile> &profiles = m_store->profiles();

	m_connectionList->blockSignals(true);
	m_connectionList->clear();
	const ConnectionProtocol groups[] = { ConnectionProtocol::Local, ConnectionProtocol::Ssh,
										  ConnectionProtocol::Telnet, ConnectionProtocol::RawTcp };
	for (ConnectionProtocol protocol : groups) {
		int count = 0;
		for (const ConnectionProfile &profile : profiles) {
			if (profile.protocol == protocol)
				++count;
		}
		if (count == 0)
			continue;

		// Group header row: bold, disabled, non-selectable, no profile id.
		QListWidgetItem *header = new QListWidgetItem(sidebarGroupLabel(protocol, count), m_connectionList);
		header->setData(Qt::UserRole, QString());
		header->setData(kSidebarGroupRole, true);
		header->setFlags(Qt::NoItemFlags);
		QFont headerFont = m_connectionList->font();
		headerFont.setBold(true);
		header->setFont(headerFont);
		header->setForeground(palette().brush(QPalette::Mid));
		header->setSizeHint(QSize(0, 24));

		for (const ConnectionProfile &profile : profiles) {
			if (profile.protocol != protocol)
				continue;
			const QString label = QStringLiteral("    %1\n    %2")
									  .arg(profile.name, profile.endpointText());
			QListWidgetItem *item = new QListWidgetItem(label, m_connectionList);
			item->setData(Qt::UserRole, profile.id);
			item->setData(kSidebarGroupRole, false);
			item->setToolTip(profile.summary());
		}
	}
	if (!selectId.isEmpty()) {
		for (int i = 0; i < m_connectionList->count(); ++i) {
			QListWidgetItem *item = m_connectionList->item(i);
			if (isProfileSidebarItem(item) && item->data(Qt::UserRole).toString() == selectId) {
				m_connectionList->setCurrentRow(i);
				break;
			}
		}
	}
	m_connectionList->blockSignals(false);
	onConnectionSelectionChanged();
}

QString MainWindow::selectedProfileId() const {
	if (!m_connectionList)
		return QString();
	const QListWidgetItem *item = m_connectionList->currentItem();
	return isProfileSidebarItem(item) ? item->data(Qt::UserRole).toString() : QString();
}

void MainWindow::selectProfile(const QString &id) {
	if (!m_connectionList || id.isEmpty())
		return;
	for (int i = 0; i < m_connectionList->count(); ++i) {
		QListWidgetItem *item = m_connectionList->item(i);
		if (isProfileSidebarItem(item) && item->data(Qt::UserRole).toString() == id) {
			m_connectionList->setCurrentRow(i);
			break;
		}
	}
}

void MainWindow::updateStatus() {
	if (!m_statusLabel)
		return;

	TerminalTab *tab = currentTerminalTab();
	if (!tab) {
		m_statusLabel->setText(tr("Ready"));
		m_endpointLabel->clear();
		m_cursorLabel->clear();
		m_sizeLabel->clear();
		return;
	}

	m_statusLabel->setText(tab->stateDetail());
	m_endpointLabel->setText(tab->endpoint());
	TerminalView *view = tab->view();
	const QPoint cursor = view->cursorPosition();
	m_cursorLabel->setText(tr("Ln %1, Col %2").arg(cursor.y() + 1).arg(cursor.x() + 1));
	m_sizeLabel->setText(QStringLiteral("%1x%2").arg(view->emulator()->columns()).arg(view->emulator()->rows()));
}

void MainWindow::updateActions() {
	TerminalTab *tab = currentTerminalTab();
	const bool hasTab = tab != nullptr;
	const bool active = hasTab && tab->isActiveSession();
	const bool connected = hasTab && tab->state() == TerminalSession::Connected;

	if (m_actReconnect)
		m_actReconnect->setEnabled(hasTab && !active && tab->hasCredentials());
	if (m_actDisconnect)
		m_actDisconnect->setEnabled(active);
	if (m_actCloseTab)
		m_actCloseTab->setEnabled(m_tabs && m_tabs->count() > 0 && m_stack && m_stack->currentWidget() == m_tabs);
	if (m_actCopy)
		m_actCopy->setEnabled(hasTab && tab->view()->hasSelection());
	if (m_actPaste)
		m_actPaste->setEnabled(hasTab);
	if (m_actSelectAll)
		m_actSelectAll->setEnabled(hasTab);
	if (m_actFind)
		m_actFind->setEnabled(hasTab);
	if (m_actZoomIn)
		m_actZoomIn->setEnabled(hasTab);
	if (m_actZoomOut)
		m_actZoomOut->setEnabled(hasTab);
	if (m_actZoomReset)
		m_actZoomReset->setEnabled(hasTab);
	if (m_actClearScrollback)
		m_actClearScrollback->setEnabled(hasTab);
	if (m_actResetTerminal)
		m_actResetTerminal->setEnabled(hasTab);
	if (m_actToggleSidebar)
		m_actToggleSidebar->setChecked(m_sidebar && m_sidebar->isVisible());
	if (m_actDarkTheme)
		m_actDarkTheme->setChecked(ThemeSupport::current(qApp) == Theme::Dark);

	if (m_actConnectSelected)
		m_actConnectSelected->setEnabled(!selectedProfileId().isEmpty());
	if (m_actEditConnection)
		m_actEditConnection->setEnabled(!selectedProfileId().isEmpty());
	if (m_actDeleteConnection)
		m_actDeleteConnection->setEnabled(!selectedProfileId().isEmpty());
	if (m_actSftpTransfer)
		m_actSftpTransfer->setEnabled(!selectedProfileId().isEmpty() && !(m_sftp && !m_sftp->isFinished()));
	Q_UNUSED(connected);
}

// ---------------------------------------------------------------------------
// Connection profiles
// ---------------------------------------------------------------------------

void MainWindow::onConnectionSelectionChanged() {
	updateActions();
}

void MainWindow::onConnectionActivated() {
	const QString id = selectedProfileId();
	if (!id.isEmpty())
		promptAndConnect(id);
}

void MainWindow::onStoreChanged() {
	const QString keep = selectedProfileId();
	rebuildConnectionList(keep);
}

void MainWindow::onConnectSelected() {
	const QString id = selectedProfileId();
	if (!id.isEmpty())
		promptAndConnect(id);
}

void MainWindow::showConnectionContextMenu(const QPoint &pos) {
	QListWidgetItem *item = m_connectionList->itemAt(pos);
	if (!isProfileSidebarItem(item))
		return;
	m_connectionList->setCurrentItem(item);

	QMenu menu(this);
	QAction *connectAction = menu.addAction(tr("Connect"));
	menu.addSeparator();
	QAction *editAction = menu.addAction(tr("Edit…"));
	QAction *deleteAction = menu.addAction(tr("Delete"));
	QAction *chosen = menu.exec(m_connectionList->viewport()->mapToGlobal(pos));
	if (chosen == connectAction)
		onConnectSelected();
	else if (chosen == editAction)
		onEditConnection();
	else if (chosen == deleteAction)
		onDeleteConnection();
}

void MainWindow::onNewConnection() {
	ConnectionDialog dialog(this);
	dialog.setProfile(ConnectionProfile(), true);
	if (dialog.exec() != QDialog::Accepted)
		return;

	const int index = m_store->add(dialog.profile());
	QString saveError;
	if (!m_store->save(&saveError) && !saveError.isEmpty())
		statusBar()->showMessage(saveError, 8000);

	const ConnectionProfile stored = m_store->profiles().value(index);
	rebuildConnectionList(stored.id);
	selectProfile(stored.id);

	if (!dialog.connectAfterSave())
		return;

	const ConnectionCredentials credentials = dialog.credentials();
	if (stored.protocol == ConnectionProtocol::Ssh && stored.sshAuth == SshAuth::Password && credentials.password.isEmpty()) {
		// No password was typed in the dialog; ask for it before connecting.
		promptAndConnect(stored.id);
	} else {
		connectProfile(stored, credentials);
	}
}

void MainWindow::onEditConnection() {
	const QString id = selectedProfileId();
	if (id.isEmpty())
		return;
	const ConnectionProfile existing = m_store->profile(id);
	if (existing.id.isEmpty())
		return;

	ConnectionDialog dialog(this);
	dialog.setProfile(existing, false);
	if (dialog.exec() != QDialog::Accepted)
		return;

	ConnectionProfile updated = dialog.profile();
	updated.id = existing.id;
	if (!m_store->update(updated))
		return;
	QString saveError;
	if (!m_store->save(&saveError) && !saveError.isEmpty())
		statusBar()->showMessage(saveError, 8000);

	rebuildConnectionList(updated.id);
	selectProfile(updated.id);

	if (!dialog.connectAfterSave())
		return;

	const ConnectionCredentials credentials = dialog.credentials();
	if (updated.protocol == ConnectionProtocol::Ssh && updated.sshAuth == SshAuth::Password && credentials.password.isEmpty())
		promptAndConnect(updated.id);
	else
		connectProfile(updated, credentials);
}

void MainWindow::onDeleteConnection() {
	const QString id = selectedProfileId();
	if (id.isEmpty())
		return;
	const ConnectionProfile profile = m_store->profile(id);
	if (profile.id.isEmpty())
		return;

	const QMessageBox::StandardButton answer = QMessageBox::question(
		this, tr("Delete Connection"),
		tr("Delete the connection \"%1\"?\nOpen terminal tabs are not affected.").arg(profile.name),
		QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
	if (answer != QMessageBox::Yes)
		return;

	m_store->remove(id);
	QString saveError;
	if (!m_store->save(&saveError) && !saveError.isEmpty())
		statusBar()->showMessage(saveError, 8000);
	if (m_connectionList) {
		for (int i = 0; i < m_connectionList->count(); ++i) {
			if (isProfileSidebarItem(m_connectionList->item(i))) {
				m_connectionList->setCurrentRow(i);
				break;
			}
		}
	}
	updateActions();
}

void MainWindow::promptAndConnect(const QString &profileId) {
	ConnectionProfile profile = m_store->profile(profileId);
	if (profile.id.isEmpty())
		return;

	ConnectionCredentials credentials;
	if (profile.protocol == ConnectionProtocol::Ssh) {
		if (profile.username.trimmed().isEmpty()) {
			bool ok = false;
			const QString user = QInputDialog::getText(
				this, tr("SSH Username"),
				tr("Username for %1:%2:").arg(profile.host).arg(profile.port),
				QLineEdit::Normal, QString(), &ok).trimmed();
			if (!ok || user.isEmpty())
				return;
			profile.username = user;
		}
		if (profile.sshAuth == SshAuth::Password) {
			bool ok = false;
			credentials.password = QInputDialog::getText(
				this, tr("SSH Password"),
				tr("Password for %1@%2:%3:").arg(profile.username, profile.host).arg(profile.port),
				QLineEdit::Password, QString(), &ok);
			if (!ok)
				return;
		} else {
			bool ok = false;
			credentials.passphrase = QInputDialog::getText(
				this, tr("Private Key Passphrase"),
				tr("Passphrase for %1@%2:%3 (leave empty if the key is not encrypted):")
					.arg(profile.username, profile.host).arg(profile.port),
				QLineEdit::Password, QString(), &ok);
			if (!ok)
				return;
		}
	}

	connectProfile(profile, credentials);
}

// ---------------------------------------------------------------------------
// Sessions and tabs
// ---------------------------------------------------------------------------

TerminalTab *MainWindow::currentTerminalTab() const {
	if (!m_tabs || !m_stack || m_stack->currentWidget() != m_tabs)
		return nullptr;
	return qobject_cast<TerminalTab *>(m_tabs->currentWidget());
}

TerminalTab *MainWindow::connectProfile(const ConnectionProfile &profile,
										const ConnectionCredentials &credentials,
										SshSession::Options::HostKeyPolicy policy) {
	TerminalTab *tab = new TerminalTab(profile);
	const int index = m_tabs->addTab(tab, profile.name);
	m_tabs->setTabToolTip(index, profile.summary());
	qInfo(lcUi()).noquote()
		<< QStringLiteral("tab opened: name='%1' protocol=%2 endpoint=%3 tabIndex=%4 tabCount=%5")
			.arg(profile.name,
				 ConnectionProfile::protocolToString(profile.protocol),
				 profile.endpointText())
			.arg(index)
			.arg(m_tabs->count());

	auto refreshToolTip = [this, tab]() {
		const int i = m_tabs->indexOf(tab);
		if (i < 0)
			return;
		QString tip = tab->profile().summary();
		const QString detail = tab->stateDetail();
		if (!detail.isEmpty())
			tip += QStringLiteral("\n") + detail;
		m_tabs->setTabToolTip(i, tip);
	};

	connect(tab, &TerminalTab::titleChanged, this, [this, tab](const QString &title) {
		const int i = m_tabs->indexOf(tab);
		if (i >= 0)
			m_tabs->setTabText(i, title);
	});

	connect(tab, &TerminalTab::stateChanged, this,
			[this, tab, refreshToolTip](TerminalSession::State, const QString &detail) {
				refreshToolTip();
				if (tab == currentTerminalTab()) {
					if (!detail.isEmpty())
						statusBar()->showMessage(detail, 5000);
					updateStatus();
				}
				updateActions();
			});

	connect(tab, &TerminalTab::statusMessage, this, [this](const QString &message) {
		if (!message.isEmpty())
			statusBar()->showMessage(message, 5000);
	});

	connect(tab, &TerminalTab::hostKeyPrompt, this,
			[this, tab](int status, const QString &fingerprint, const QString &keyType,
						const QString &host, quint16 port, bool canRemember) {
				handleHostKeyPrompt(tab, status, fingerprint, keyType, host, port, canRemember);
			});

	connect(tab, &TerminalTab::sessionFinished, this, [this, tab, refreshToolTip]() {
		refreshToolTip();
		if (tab == currentTerminalTab())
			updateStatus();
		updateActions();
	});

	connect(tab, &TerminalTab::bell, this, [this, tab]() {
		if (tab == currentTerminalTab())
			statusBar()->showMessage(tr("Bell"), 1000);
	});

	m_stack->setCurrentWidget(m_tabs);
	m_tabs->setCurrentIndex(index);

	tab->startSession(credentials, policy);

	updateStatus();
	updateActions();
	return tab;
}

void MainWindow::handleHostKeyPrompt(TerminalTab *tab, int status, const QString &fingerprint,
									 const QString &keyType, const QString &host, quint16 port,
									 bool canRemember) {
	if (!tab)
		return;
	if (!qobject_cast<SshSession *>(tab->session()))
		return;

	const QString target = QStringLiteral("%1:%2").arg(host).arg(port);
	const QString keyLabel = keyType.isEmpty() ? tr("Server") : keyType;
	bool accept = false;
	bool remember = false;

	if (status == 0) {
		QMessageBox box(this);
		box.setIcon(QMessageBox::Question);
		box.setWindowTitle(tr("Unknown Host Key"));
		box.setText(tr("The authenticity of host '%1' can't be established.").arg(target));
		box.setInformativeText(tr("%1 key fingerprint is:\n%2").arg(keyLabel, fingerprint));
		QPushButton *rememberButton = nullptr;
		if (canRemember)
			rememberButton = box.addButton(tr("Accept && Remember"), QMessageBox::AcceptRole);
		QPushButton *onceButton = box.addButton(tr("Accept Once"), QMessageBox::YesRole);
		QPushButton *rejectButton = box.addButton(tr("Reject"), QMessageBox::RejectRole);
		box.setDefaultButton(rejectButton);
		box.setEscapeButton(rejectButton);
		box.exec();
		const QAbstractButton *clicked = box.clickedButton();
		accept = (clicked != nullptr && (clicked == rememberButton || clicked == onceButton));
		remember = (clicked != nullptr && clicked == rememberButton);
	} else if (status == 1) {
		QMessageBox box(this);
		box.setIcon(QMessageBox::Critical);
		box.setWindowTitle(tr("Host Key Changed"));
		box.setText(tr("WARNING: The host key for '%1' has changed!").arg(target));
		box.setInformativeText(
			tr("Someone could be eavesdropping on you right now (man-in-the-middle attack).\n"
			   "The %1 key fingerprint is:\n%2\n\n"
			   "Choose \"Connect Anyway\" only if you know the host was reinstalled or its key rotated.")
				.arg(keyLabel, fingerprint));
		QPushButton *anywayButton = box.addButton(tr("Connect Anyway"), QMessageBox::DestructiveRole);
		QPushButton *cancelButton = box.addButton(tr("Cancel"), QMessageBox::RejectRole);
		box.setDefaultButton(cancelButton);
		box.setEscapeButton(cancelButton);
		box.exec();
		accept = (box.clickedButton() == anywayButton);
		Q_UNUSED(anywayButton);
	} else {
		QMessageBox box(this);
		box.setIcon(QMessageBox::Warning);
		box.setWindowTitle(tr("Host Key Verification Failed"));
		box.setText(tr("The host key for '%1' could not be verified.").arg(target));
		box.setInformativeText(tr("%1 key fingerprint is:\n%2").arg(keyLabel, fingerprint));
		QPushButton *anywayButton = box.addButton(tr("Connect Anyway"), QMessageBox::AcceptRole);
		QPushButton *cancelButton = box.addButton(tr("Cancel"), QMessageBox::RejectRole);
		box.setDefaultButton(cancelButton);
		box.setEscapeButton(cancelButton);
		box.exec();
		accept = (box.clickedButton() == anywayButton);
		Q_UNUSED(anywayButton);
	}

	SshSession *session = qobject_cast<SshSession *>(tab->session());
	if (!session)
		return; // The tab was closed while the dialog was open.
	qInfo(lcSession()).noquote()
		<< QStringLiteral("host key prompt answered: profile='%1' target=%2 keyType=%3 status=%4 accept=%5 remember=%6")
			.arg(tab->profile().name, target, keyType.isEmpty() ? QStringLiteral("unknown") : keyType)
			.arg(status)
			.arg(accept ? QStringLiteral("true") : QStringLiteral("false"))
			.arg(remember ? QStringLiteral("true") : QStringLiteral("false"));
	session->answerHostKey(accept, remember);
}

void MainWindow::shutdownSessions() {
	if (!m_tabs)
		return;

	QList<QPointer<TerminalTab>> tabs;
	for (int i = 0; i < m_tabs->count(); ++i) {
		if (TerminalTab *tab = qobject_cast<TerminalTab *>(m_tabs->widget(i)))
			tabs.append(tab);
	}

	bool anyActive = false;
	int activeCount = 0;
	for (const QPointer<TerminalTab> &tab : tabs) {
		if (tab && tab->isActiveSession()) {
			anyActive = true;
			++activeCount;
			tab->stopSession();
		}
	}
	if (!anyActive)
		return;

	qInfo(lcSession()).noquote()
		<< QStringLiteral("shutting down %1 active session(s)").arg(activeCount);
	QElapsedTimer timer;
	timer.start();
	bool stillActive = false;
	while (timer.elapsed() < 8000) {
		stillActive = false;
		for (const QPointer<TerminalTab> &tab : tabs) {
			if (tab && tab->isActiveSession()) {
				stillActive = true;
				break;
			}
		}
		if (!stillActive)
			break;
		QCoreApplication::processEvents(QEventLoop::AllEvents, 25);
		QThread::msleep(10);
	}
	if (stillActive) {
		qWarning(lcSession()).noquote()
			<< QStringLiteral("session shutdown timed out after %1 ms; some sessions are still active")
				.arg(timer.elapsed());
	} else {
		qInfo(lcSession()).noquote()
			<< QStringLiteral("sessions shut down in %1 ms").arg(timer.elapsed());
	}
}

void MainWindow::handleSftpHostKeyPrompt(SftpTransfer *transfer, int status, const QString &fingerprint,
										 const QString &keyType, const QString &host, quint16 port,
										 bool canRemember) {
	if (!transfer)
		return;

	const QString target = QStringLiteral("%1:%2").arg(host).arg(port);
	const QString keyLabel = keyType.isEmpty() ? tr("Server") : keyType;
	bool accept = false;
	bool remember = false;

	if (status == 0) {
		QMessageBox box(this);
		box.setIcon(QMessageBox::Question);
		box.setWindowTitle(tr("Unknown Host Key"));
		box.setText(tr("The authenticity of host '%1' can't be established.").arg(target));
		box.setInformativeText(tr("%1 key fingerprint is:\n%2").arg(keyLabel, fingerprint));
		QPushButton *rememberButton = nullptr;
		if (canRemember)
			rememberButton = box.addButton(tr("Accept && Remember"), QMessageBox::AcceptRole);
		QPushButton *onceButton = box.addButton(tr("Accept Once"), QMessageBox::YesRole);
		QPushButton *rejectButton = box.addButton(tr("Reject"), QMessageBox::RejectRole);
		box.setDefaultButton(rejectButton);
		box.setEscapeButton(rejectButton);
		box.exec();
		const QAbstractButton *clicked = box.clickedButton();
		accept = (clicked != nullptr && (clicked == rememberButton || clicked == onceButton));
		remember = (clicked != nullptr && clicked == rememberButton);
	} else if (status == 1) {
		QMessageBox box(this);
		box.setIcon(QMessageBox::Critical);
		box.setWindowTitle(tr("Host Key Changed"));
		box.setText(tr("WARNING: The host key for '%1' has changed!").arg(target));
		box.setInformativeText(
			tr("Someone could be eavesdropping on you right now (man-in-the-middle attack).\n"
			   "The %1 key fingerprint is:\n%2\n\n"
			   "Choose \"Connect Anyway\" only if you know the host was reinstalled or its key rotated.")
				.arg(keyLabel, fingerprint));
		QPushButton *anywayButton = box.addButton(tr("Connect Anyway"), QMessageBox::DestructiveRole);
		QPushButton *cancelButton = box.addButton(tr("Cancel"), QMessageBox::RejectRole);
		box.setDefaultButton(cancelButton);
		box.setEscapeButton(cancelButton);
		box.exec();
		accept = (box.clickedButton() == anywayButton);
		Q_UNUSED(anywayButton);
	} else {
		QMessageBox box(this);
		box.setIcon(QMessageBox::Warning);
		box.setWindowTitle(tr("Host Key Verification Failed"));
		box.setText(tr("The host key for '%1' could not be verified.").arg(target));
		box.setInformativeText(tr("%1 key fingerprint is:\n%2").arg(keyLabel, fingerprint));
		QPushButton *anywayButton = box.addButton(tr("Connect Anyway"), QMessageBox::AcceptRole);
		QPushButton *cancelButton = box.addButton(tr("Cancel"), QMessageBox::RejectRole);
		box.setDefaultButton(cancelButton);
		box.setEscapeButton(cancelButton);
		box.exec();
		accept = (box.clickedButton() == anywayButton);
		Q_UNUSED(anywayButton);
	}

	qInfo(lcSession()).noquote()
		<< QStringLiteral("sftp host key prompt answered: target=%1 keyType=%2 status=%3 accept=%4 remember=%5")
			.arg(target, keyType.isEmpty() ? QStringLiteral("unknown") : keyType)
			.arg(status)
			.arg(accept ? QStringLiteral("true") : QStringLiteral("false"))
			.arg(remember ? QStringLiteral("true") : QStringLiteral("false"));
	transfer->answerHostKey(accept, remember);
}

void MainWindow::onSftpTransfer() {
	const QString profileId = selectedProfileId();
	if (profileId.isEmpty())
		return;
	ConnectionProfile profile = m_store->profile(profileId);
	if (profile.id.isEmpty())
		return;
	if (profile.protocol != ConnectionProtocol::Ssh) {
		QMessageBox::warning(this, tr("SFTP Transfer"), tr("SFTP transfer requires an SSH connection profile."));
		return;
	}
	if (m_sftp && !m_sftp->isFinished()) {
		QMessageBox::warning(this, tr("SFTP Transfer"), tr("A transfer is already in progress."));
		return;
	}

	bool ok = false;
	const QStringList directions = { tr("Upload local file"), tr("Download remote file") };
	const QString direction = QInputDialog::getItem(this, tr("SFTP Transfer"), tr("Direction:"),
													directions, 0, false, &ok);
	if (!ok || direction.isEmpty())
		return;
	const bool upload = (direction == directions.at(0));

	QString localPath;
	QString remotePath;
	if (upload) {
		localPath = QFileDialog::getOpenFileName(this, tr("Select file to upload"));
		if (localPath.isEmpty())
			return;
		remotePath = QInputDialog::getText(this, tr("SFTP Transfer"), tr("Remote path:"),
										   QLineEdit::Normal,
										   QStringLiteral("/%1").arg(QFileInfo(localPath).fileName()), &ok)
						 .trimmed();
		if (!ok || remotePath.isEmpty())
			return;
	} else {
		remotePath = QInputDialog::getText(this, tr("SFTP Transfer"), tr("Remote path:"),
										   QLineEdit::Normal, QStringLiteral("/"), &ok)
						 .trimmed();
		if (!ok || remotePath.isEmpty())
			return;
		localPath = QFileDialog::getSaveFileName(this, tr("Save remote file"),
												 QFileInfo(remotePath).fileName());
		if (localPath.isEmpty())
			return;
	}

	ConnectionCredentials credentials;
	if (profile.username.trimmed().isEmpty()) {
		bool nameOk = false;
		const QString user = QInputDialog::getText(
			this, tr("SSH Username"),
			tr("Username for %1:%2:").arg(profile.host).arg(profile.port),
			QLineEdit::Normal, QString(), &nameOk).trimmed();
		if (!nameOk || user.isEmpty())
			return;
		profile.username = user;
	}
	if (profile.sshAuth == SshAuth::Password) {
		bool passOk = false;
		credentials.password = QInputDialog::getText(
			this, tr("SSH Password"),
			tr("Password for %1@%2:%3:").arg(profile.username, profile.host).arg(profile.port),
			QLineEdit::Password, QString(), &passOk);
		if (!passOk)
			return;
	} else {
		bool passOk = false;
		credentials.passphrase = QInputDialog::getText(
			this, tr("Private Key Passphrase"),
			tr("Passphrase for %1@%2:%3 (leave empty if the key is not encrypted):")
				.arg(profile.username, profile.host).arg(profile.port),
			QLineEdit::Password, QString(), &passOk);
		if (!passOk)
			return;
	}

	const bool resume = QMessageBox::question(this, tr("SFTP Transfer"),
											  tr("Resume if a partial file exists?"),
											  QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes;

	SftpTransfer::Options options;
	options.host = profile.host;
	options.port = profile.port;
	options.user = profile.username;
	options.authMethod = (profile.sshAuth == SshAuth::PrivateKey) ? SftpTransfer::Options::PrivateKey
																  : SftpTransfer::Options::Password;
	options.password = credentials.password;
	options.privateKeyPath = profile.privateKeyPath;
	options.passphrase = credentials.passphrase;
	options.hostKeyPolicy = SftpTransfer::Options::Ask;
	options.localPath = localPath;
	options.remotePath = remotePath;
	options.upload = upload;
	options.resume = resume;

	qInfo(lcUi()).noquote()
		<< QStringLiteral("sftp transfer requested: profile='%1' direction=%2 local='%3' remote='%4' resume=%5")
				.arg(profile.name, upload ? QStringLiteral("upload") : QStringLiteral("download"),
					 localPath, remotePath, resume ? QStringLiteral("true") : QStringLiteral("false"));

	SftpTransfer *transfer = new SftpTransfer(options, this);
	m_sftp = transfer;

	connect(transfer, &SftpTransfer::stateChanged, this,
			[this, transfer](SftpTransfer::State state, const QString &detail) {
				qInfo(lcSession()).noquote()
					<< QStringLiteral("sftp state changed: state=%1 detail='%2'").arg(static_cast<int>(state)).arg(detail);
				if (!detail.isEmpty())
					statusBar()->showMessage(detail, 5000);
				Q_UNUSED(transfer);
				updateActions();
			});

	connect(transfer, &SftpTransfer::statusMessage, this, [this](const QString &message) {
		if (!message.isEmpty())
			statusBar()->showMessage(message, 5000);
	});

	connect(transfer, &SftpTransfer::hostKeyPrompt, this,
			[this, transfer](int status, const QString &fingerprint, const QString &keyType,
							 const QString &host, quint16 port, bool canRemember) {
				handleSftpHostKeyPrompt(transfer, status, fingerprint, keyType, host, port, canRemember);
			});

	connect(transfer, &SftpTransfer::progress, this,
			[this, transfer, upload](quint64 done, quint64 total, qint64 bytesPerSec) {
				if (!m_sftpProgress) {
					QProgressDialog *dialog = new QProgressDialog(
						upload ? tr("Uploading…") : tr("Downloading…"), tr("Cancel"), 0, 1000, this);
					dialog->setWindowTitle(tr("SFTP Transfer"));
					dialog->setWindowModality(Qt::WindowModal);
					dialog->setMinimumDuration(0);
					dialog->setAutoReset(false);
					dialog->setAutoClose(false);
					dialog->setValue(0);
					connect(dialog, &QProgressDialog::canceled, transfer, &SftpTransfer::cancel);
					m_sftpProgress = dialog;
				}
				QProgressDialog *dialog = m_sftpProgress;
				if (!dialog)
					return;
				QString label;
				if (total > 0 && total <= static_cast<quint64>(INT_MAX)) {
					dialog->setRange(0, static_cast<int>(total));
					dialog->setValue(static_cast<int>(done));
					label = tr("%1 of %2 (%3%)").arg(formatByteCount(done), formatByteCount(total))
								.arg(total > 0 ? static_cast<int>(done * 100 / total) : 100);
				} else if (total > 0) {
					dialog->setRange(0, 1000);
					dialog->setValue(static_cast<int>(done * 1000 / total));
					label = tr("%1 of %2").arg(formatByteCount(done), formatByteCount(total));
				} else {
					dialog->setRange(0, 0);
					label = formatByteCount(done);
				}
				if (bytesPerSec > 0)
					label += tr(" — %1/s").arg(formatByteCount(static_cast<quint64>(bytesPerSec)));
				dialog->setLabelText(label);
			});

	connect(transfer, &SftpTransfer::finished, this,
			[this, transfer](const QString &detail, bool success, quint64 transferred) {
				if (m_sftpProgress) {
					m_sftpProgress->disconnect(transfer);
					m_sftpProgress->close();
					m_sftpProgress->deleteLater();
					m_sftpProgress = nullptr;
				}
				if (m_sftp == transfer)
					m_sftp = nullptr;
				const SftpTransfer::State finalState = transfer->state();
				qInfo(lcUi()).noquote()
					<< QStringLiteral("sftp transfer finished: state=%1 success=%2 transferred=%3 detail='%4'")
							.arg(static_cast<int>(finalState))
							.arg(success ? QStringLiteral("true") : QStringLiteral("false"))
							.arg(transferred)
							.arg(detail);
				updateActions();
				if (success) {
					QMessageBox::information(this, tr("SFTP Transfer"),
											 detail.isEmpty() ? tr("Transfer complete.") : detail);
				} else if (finalState == SftpTransfer::Cancelled) {
					QMessageBox::information(this, tr("SFTP Transfer"),
											 tr("Transfer cancelled after %1.").arg(formatByteCount(transferred)));
				} else {
					QMessageBox::warning(this, tr("SFTP Transfer"),
										 detail.isEmpty() ? tr("Transfer failed.") : detail);
				}
				transfer->deleteLater();
			});

	transfer->start();
	updateActions();
}

void MainWindow::shutdownSftpTransfer() {
	if (m_sftpProgress) {
		m_sftpProgress->disconnect();
		m_sftpProgress->close();
		m_sftpProgress->deleteLater();
		m_sftpProgress = nullptr;
	}
	if (!m_sftp)
		return;
	QPointer<SftpTransfer> transfer = m_sftp;
	if (!transfer->isFinished()) {
		transfer->cancel();
		qInfo(lcSession()).noquote() << QStringLiteral("shutting down active SFTP transfer");
		QElapsedTimer timer;
		timer.start();
		while (timer.elapsed() < 8000 && transfer && !transfer->isFinished()) {
			QCoreApplication::processEvents(QEventLoop::AllEvents, 25);
			QThread::msleep(10);
		}
		if (transfer && !transfer->isFinished()) {
			qWarning(lcSession()).noquote()
				<< QStringLiteral("SFTP transfer shutdown timed out after %1 ms").arg(timer.elapsed());
		} else {
			qInfo(lcSession()).noquote()
				<< QStringLiteral("SFTP transfer shut down in %1 ms").arg(timer.elapsed());
		}
	}
	if (m_sftp == transfer)
		m_sftp = nullptr;
}

void MainWindow::onTabChanged(int index) {
	qDebug(lcUi()).noquote()
		<< QStringLiteral("active tab changed: index=%1 count=%2")
			.arg(index)
			.arg(m_tabs ? m_tabs->count() : 0);
	if (m_tabs && m_tabs->count() > 0 && m_stack->currentWidget() != m_tabs)
		m_stack->setCurrentWidget(m_tabs);
	updateStatus();
	updateActions();
}

void MainWindow::onTabCloseRequested(int index) {
	if (!m_tabs || index < 0 || index >= m_tabs->count())
		return;
	QWidget *page = m_tabs->widget(index);
	if (!page)
		return;

	if (TerminalTab *tab = qobject_cast<TerminalTab *>(page)) {
		qInfo(lcUi()).noquote()
			<< QStringLiteral("tab closed: name='%1' remainingTabs=%2")
				.arg(tab->profile().name)
				.arg(m_tabs->count() - 1);
		tab->stopSession();
		m_tabs->removeTab(index);
		tab->deleteLater();
	} else {
		qInfo(lcUi()).noquote()
			<< QStringLiteral("diagnostics tab closed: title='%1' remainingTabs=%2")
				.arg(m_tabs->tabText(index))
				.arg(m_tabs->count() - 1);
		forgetDiagnosticsTab(page);
		m_tabs->removeTab(index);
		page->deleteLater();
	}

	if (m_tabs->count() == 0)
		m_stack->setCurrentWidget(m_welcomePage);
	updateStatus();
	updateActions();
}

void MainWindow::onReconnect() {
	TerminalTab *tab = currentTerminalTab();
	if (!tab || tab->isActiveSession() || !tab->hasCredentials())
		return;
	tab->restartSession();
	updateStatus();
	updateActions();
}

void MainWindow::onDisconnect() {
	TerminalTab *tab = currentTerminalTab();
	if (tab && tab->isActiveSession())
		tab->stopSession();
}

void MainWindow::onCloseTab() {
	if (m_tabs)
		onTabCloseRequested(m_tabs->currentIndex());
}

void MainWindow::onCopy() {
	if (TerminalTab *tab = currentTerminalTab())
		tab->view()->copySelection();
}

void MainWindow::onPaste() {
	if (TerminalTab *tab = currentTerminalTab())
		tab->view()->pasteClipboard();
}

void MainWindow::onSelectAll() {
	if (TerminalTab *tab = currentTerminalTab())
		tab->view()->selectAll();
}

void MainWindow::onFind() {
	if (TerminalTab *tab = currentTerminalTab())
		tab->showFindBar();
}

void MainWindow::onZoomIn() {
	if (TerminalTab *tab = currentTerminalTab())
		tab->view()->zoomIn();
	updateStatus();
}

void MainWindow::onZoomOut() {
	if (TerminalTab *tab = currentTerminalTab())
		tab->view()->zoomOut();
	updateStatus();
}

void MainWindow::onZoomReset() {
	if (TerminalTab *tab = currentTerminalTab())
		tab->view()->resetZoom();
	updateStatus();
}

void MainWindow::onClearScrollback() {
	if (TerminalTab *tab = currentTerminalTab())
		tab->view()->clearScrollback();
}

void MainWindow::onResetTerminal() {
	if (TerminalTab *tab = currentTerminalTab())
		tab->view()->resetTerminal();
}

void MainWindow::onToggleSidebar() {
	if (!m_sidebar)
		return;
	const bool show = !m_sidebar->isVisible();
	m_sidebar->setVisible(show);
	if (show) {
		const QList<int> sizes = m_splitter->sizes();
		if (sizes.size() == 2 && sizes.at(0) < 100)
			m_splitter->setSizes({ 260, qMax(400, sizes.at(1) - 260) });
	} else if (TerminalTab *tab = currentTerminalTab()) {
		tab->view()->focusTerminal();
	}
	updateActions();
}

void MainWindow::onToggleDarkTheme() {
	const Theme next = ThemeSupport::toggled(ThemeSupport::current(qApp));
	ThemeSupport::apply(qApp, next);
	QSettings settings;
	settings.setValue(QStringLiteral("appearance/theme"), ThemeSupport::name(next));
	qInfo(lcUi()).noquote() << QStringLiteral("theme switched: %1").arg(ThemeSupport::name(next));
	updateActions();
}

void MainWindow::startConPty() {
	ConnectionProfile profile;
	profile.id = QStringLiteral("adhoc-local-shell");
	profile.name = tr("Local Shell");
	profile.protocol = ConnectionProtocol::Local;
	profile.localCommand = QStringLiteral("cmd.exe");
	profile.localArguments = QStringLiteral("/k chcp 65001>nul");
	connectProfile(profile, ConnectionCredentials());
}

void MainWindow::closeEvent(QCloseEvent *event) {
	qInfo(lcApp()).noquote()
		<< QStringLiteral("close requested: tabs=%1").arg(m_tabs ? m_tabs->count() : 0);
	{
		QSettings settings;
		settings.setValue(QStringLiteral("window/geometry"), saveGeometry());
		settings.setValue(QStringLiteral("window/state"), saveState());
		if (m_splitter)
			settings.setValue(QStringLiteral("window/splitter"), m_splitter->saveState());
		settings.setValue(QStringLiteral("window/sidebarVisible"), m_sidebar && m_sidebar->isVisible());
	}
	shutdownSftpTransfer();
	shutdownSessions();
	if (m_perf)
		m_perf->stop();
	qInfo(lcApp()).noquote()
		<< QStringLiteral("main window closed at +%1 ms").arg(Perf::uptimeMs());
	event->accept();
}

// ---------------------------------------------------------------------------
// Diagnostics tabs (on-demand, preserve the original component demo)
// ---------------------------------------------------------------------------

void MainWindow::openDiagnosticsTab(QWidget *page, const QString &title, QPointer<QWidget> *slot) {
	if (!page)
		return;
	if (slot)
		*slot = page;
	const int index = m_tabs->addTab(page, title);
	m_tabs->setTabToolTip(index, tr("Component diagnostic page (not a terminal session)"));
	m_stack->setCurrentWidget(m_tabs);
	m_tabs->setCurrentIndex(index);
	updateStatus();
	updateActions();
}

void MainWindow::forgetDiagnosticsTab(QWidget *page) {
	if (m_telnetTab == page)
		m_telnetTab = nullptr;
	if (m_cryptoTab == page)
		m_cryptoTab = nullptr;
	if (m_widgetsTab == page)
		m_widgetsTab = nullptr;
}

void MainWindow::onShowTelnetInspector() {
	if (m_telnetTab) {
		const int index = m_tabs->indexOf(m_telnetTab);
		if (index >= 0) {
			m_stack->setCurrentWidget(m_tabs);
			m_tabs->setCurrentIndex(index);
			return;
		}
	}
	openDiagnosticsTab(createTelnetTab(), tr("Telnet Inspector"), &m_telnetTab);
}

void MainWindow::onShowCryptoUtilities() {
	if (m_cryptoTab) {
		const int index = m_tabs->indexOf(m_cryptoTab);
		if (index >= 0) {
			m_stack->setCurrentWidget(m_tabs);
			m_tabs->setCurrentIndex(index);
			return;
		}
	}
	openDiagnosticsTab(createCryptoUtilitiesTab(), tr("Crypto & Utilities"), &m_cryptoTab);
}

void MainWindow::onShowWidgets() {
	if (m_widgetsTab) {
		const int index = m_tabs->indexOf(m_widgetsTab);
		if (index >= 0) {
			m_stack->setCurrentWidget(m_tabs);
			m_tabs->setCurrentIndex(index);
			return;
		}
	}
	openDiagnosticsTab(createWidgetsTab(), tr("Widgets Showcase"), &m_widgetsTab);
}

void MainWindow::onAbout() {
	const QString text = tr(
		"<h3>WindTerm Terminal Demo</h3>"
		"<p>A terminal connection front-end built on the open-source WindTerm components.</p>"
		"<p><b>Qt:</b> %1<br>"
		"<b>libssh:</b> %2</p>"
		"<p>Transports: Local shell (ConPTY), SSH (libssh/MbedTLS), Telnet (RFC 854), raw TCP.<br>"
		"Connection profiles: %3</p>")
							 .arg(QString::fromLatin1(qVersion()), SshSession::libsshVersion(),
								  QDir::toNativeSeparators(m_store ? m_store->filePath() : QString()));
	QMessageBox::about(this, tr("About WindTerm Terminal"), text);
}

// ---------------------------------------------------------------------------
// Diagnostics: Telnet Inspector
// ---------------------------------------------------------------------------

QWidget *MainWindow::createTelnetTab() {
	QWidget *tab = new QWidget;
	QVBoxLayout *layout = new QVBoxLayout(tab);

	QFormLayout *form = new QFormLayout;

	QHBoxLayout *commandRow = new QHBoxLayout;
	m_telnetCommandCode = new QSpinBox(tab);
	m_telnetCommandCode->setRange(0, 255);
	m_telnetCommandCode->setValue(TELCMD_IAC);
	m_telnetCommandName = new QLabel(tab);
	m_telnetCommandName->setTextInteractionFlags(Qt::TextSelectableByMouse);
	commandRow->addWidget(m_telnetCommandCode);
	commandRow->addWidget(m_telnetCommandName, 1);
	form->addRow(QStringLiteral("Telnet command code:"), commandRow);

	QHBoxLayout *optionRow = new QHBoxLayout;
	m_telnetOptionCode = new QSpinBox(tab);
	m_telnetOptionCode->setRange(0, 255);
	m_telnetOptionCode->setValue(TELOPT_NAWS);
	m_telnetOptionName = new QLabel(tab);
	m_telnetOptionName->setTextInteractionFlags(Qt::TextSelectableByMouse);
	optionRow->addWidget(m_telnetOptionCode);
	optionRow->addWidget(m_telnetOptionName, 1);
	form->addRow(QStringLiteral("Telnet option code:"), optionRow);

	layout->addLayout(form);
	layout->addWidget(new QLabel(QStringLiteral("Default TelnetProtocol option vector:"), tab));

	m_telnetOptionList = new QListWidget(tab);
	layout->addWidget(m_telnetOptionList, 1);

	connect(m_telnetCommandCode, QOverload<int>::of(&QSpinBox::valueChanged),
			this, &MainWindow::updateTelnetInfo);
	connect(m_telnetOptionCode, QOverload<int>::of(&QSpinBox::valueChanged),
			this, &MainWindow::updateTelnetInfo);

	updateTelnetInfo();
	return tab;
}

void MainWindow::updateTelnetInfo() {
	if (!m_telnetCommandCode || !m_telnetOptionCode || !m_telnetCommandName || !m_telnetOptionName
		|| !m_telnetOptionList)
		return;
	TelnetProtocol telnet;

	const uchar command = static_cast<uchar>(m_telnetCommandCode->value());
	m_telnetCommandName->setText(QString::fromStdString(telnet.GetCommandName(command)));

	const uchar option = static_cast<uchar>(m_telnetOptionCode->value());
	m_telnetOptionName->setText(QString::fromStdString(telnet.GetOptionName(option)));

	m_telnetOptionList->clear();
	TelnetOptionVector &options = telnet.GetOptionVector();
	for (size_t i = 0; i < options.size(); ++i) {
		const TelnetOption &entry = options[i];
		if (entry.nTelnetOption < 0) {
			m_telnetOptionList->addItem(QStringLiteral("[%1] (unused)").arg(static_cast<int>(i)));
			continue;
		}
		const QString side = (entry.eTelnetSide == TELNET_CLIENT) ? QStringLiteral("client")
																  : QStringLiteral("server");
		m_telnetOptionList->addItem(
			QStringLiteral("[%1] %2 (%3) - %4 - %5")
				.arg(static_cast<int>(i))
				.arg(QString::fromStdString(telnet.GetOptionName(static_cast<uchar>(entry.nTelnetOption))))
				.arg(entry.nTelnetOption)
				.arg(side, telnetStateName(entry.eOptionState))
		);
	}
}

// ---------------------------------------------------------------------------
// Diagnostics: Crypto & Utilities
// ---------------------------------------------------------------------------

QWidget *MainWindow::createCryptoUtilitiesTab() {
	QWidget *tab = new QWidget;
	QVBoxLayout *layout = new QVBoxLayout(tab);

	// --- AES-256-CBC + PBKDF2 ---
	QGroupBox *cryptoGroup = new QGroupBox(QStringLiteral("Cryptographic: PBKDF2 (HMAC-SHA3-512, 100000 rounds) + AES-256-CBC"), tab);
	QVBoxLayout *cryptoLayout = new QVBoxLayout(cryptoGroup);
	QHBoxLayout *cryptoRow = new QHBoxLayout;
	m_cryptoPassword = new QLineEdit(QStringLiteral("windterm"), cryptoGroup);
	QPushButton *cryptoButton = new QPushButton(QStringLiteral("Run encrypt/decrypt round-trip"), cryptoGroup);
	cryptoRow->addWidget(new QLabel(QStringLiteral("Password:"), cryptoGroup));
	cryptoRow->addWidget(m_cryptoPassword, 1);
	cryptoRow->addWidget(cryptoButton);
	cryptoLayout->addLayout(cryptoRow);
	m_cryptoOutput = createMonospaceOutput(cryptoGroup);
	m_cryptoOutput->setMaximumHeight(170);
	cryptoLayout->addWidget(m_cryptoOutput);
	layout->addWidget(cryptoGroup);

	// --- Onigmo regex ---
	QGroupBox *regexGroup = new QGroupBox(QStringLiteral("Onigmo regular expressions"), tab);
	QVBoxLayout *regexLayout = new QVBoxLayout(regexGroup);
	QHBoxLayout *regexRow = new QHBoxLayout;
	QPushButton *regexButton = new QPushButton(QStringLiteral("Run regex demo"), regexGroup);
	regexRow->addWidget(new QLabel(QStringLiteral("Pattern: ([A-Za-z_]+)-([0-9]+)  on  \"release-windterm-2026 build-42\""), regexGroup), 1);
	regexRow->addWidget(regexButton);
	regexLayout->addLayout(regexRow);
	m_regexOutput = createMonospaceOutput(regexGroup);
	m_regexOutput->setMaximumHeight(110);
	regexLayout->addWidget(m_regexOutput);
	layout->addWidget(regexGroup);

	// --- Utility components ---
	QGroupBox *utilityGroup = new QGroupBox(QStringLiteral("Utility components: CircularBuffer, MemoryPointer, ScopeGuard, ThreadLocal"), tab);
	QVBoxLayout *utilityLayout = new QVBoxLayout(utilityGroup);
	QHBoxLayout *utilityRow = new QHBoxLayout;
	QPushButton *utilityButton = new QPushButton(QStringLiteral("Run utility checks"), utilityGroup);
	utilityRow->addWidget(new QLabel(QStringLiteral("Exercises the WindTerm utility templates."), utilityGroup), 1);
	utilityRow->addWidget(utilityButton);
	utilityLayout->addLayout(utilityRow);
	m_utilityOutput = createMonospaceOutput(utilityGroup);
	utilityLayout->addWidget(m_utilityOutput, 1);
	layout->addWidget(utilityGroup, 1);

	connect(cryptoButton, &QPushButton::clicked, this, &MainWindow::runCryptoDemo);
	connect(regexButton, &QPushButton::clicked, this, &MainWindow::runRegexDemo);
	connect(utilityButton, &QPushButton::clicked, this, &MainWindow::runUtilityChecks);
	return tab;
}

void MainWindow::runCryptoDemo() {
	if (!m_cryptoPassword || !m_cryptoOutput)
		return;
	const QString passwordText = m_cryptoPassword->text();
	const QByteArray password = passwordText.toUtf8();
	const QByteArray salt = Cryptographic::salt();
	const QByteArray key = Cryptographic::pbkdf2(password, salt);
	const QByteArray plain = QString::fromUtf8("WindTerm AES-256-CBC demo \xE4\xBD\xA0\xE5\xA5\xBD").toUtf8();
	const QByteArray encrypted = Cryptographic::encrypt(plain, key);
	const QByteArray decrypted = Cryptographic::decrypt(encrypted, key);
	const QByteArray wrongKey = Cryptographic::pbkdf2(QByteArrayLiteral("wrong-password"), salt);
	const QByteArray wrongDecrypted = Cryptographic::decrypt(encrypted, wrongKey);

	QStringList lines;
	lines << QStringLiteral("password        : %1").arg(passwordText);
	lines << QStringLiteral("salt (base64)   : %1").arg(QString::fromLatin1(salt));
	lines << QStringLiteral("pbkdf2 (48 B)   : %1").arg(QString::fromLatin1(key.toHex()));
	lines << QStringLiteral("plaintext       : %1").arg(QString::fromUtf8(plain));
	lines << QStringLiteral("ciphertext (b64): %1").arg(QString::fromLatin1(encrypted));
	lines << QStringLiteral("decrypted       : %1").arg(QString::fromUtf8(decrypted));
	lines << QStringLiteral("round-trip      : %1")
				 .arg(decrypted == plain ? QStringLiteral("OK") : QStringLiteral("MISMATCH"));
	lines << QStringLiteral("wrong password  : %1")
				 .arg(wrongDecrypted != plain ? QStringLiteral("rejected (decrypt does not return plaintext)")
											  : QStringLiteral("UNEXPECTEDLY MATCHED"));
	m_cryptoOutput->setPlainText(lines.join('\n'));
}

void MainWindow::runRegexDemo() {
	if (!m_regexOutput)
		return;
	const QByteArray pattern = QByteArrayLiteral("([A-Za-z_]+)-([0-9]+)");
	const QByteArray subject = QByteArrayLiteral("release-windterm-2026 build-42");

	QStringList lines;
	lines << QStringLiteral("pattern: %1").arg(QString::fromLatin1(pattern));
	lines << QStringLiteral("subject: %1").arg(QString::fromLatin1(subject));

	OnigRegex regex = nullptr;
	OnigErrorInfo errorInfo;
	const int rc = onig_new(
		&regex,
		reinterpret_cast<const OnigUChar *>(pattern.constData()),
		reinterpret_cast<const OnigUChar *>(pattern.constData() + pattern.size()),
		ONIG_OPTION_DEFAULT,
		ONIG_ENCODING_ASCII,
		ONIG_SYNTAX_DEFAULT,
		&errorInfo
	);

	if (rc != ONIG_NORMAL) {
		OnigUChar message[ONIG_MAX_ERROR_MESSAGE_LEN];
		onig_error_code_to_str(message, rc, &errorInfo);
		lines << QStringLiteral("compile error: %1")
					 .arg(QString::fromLatin1(reinterpret_cast<const char *>(message)));
	} else {
		OnigRegion *region = onig_region_new();
		OnigIterator it;
		it.at = onig_default_charat;

		OnigPosition start = 0;
		int matchCount = 0;
		while (start <= subject.size()) {
			it.ptr = subject.constData();
			const OnigPosition position = onig_search(
				&it, regex,
				0, subject.size(),
				start, subject.size(),
				region,
				ONIG_OPTION_NONE
			);
			if (position == ONIG_MISMATCH) {
				break;
			}
			if (position < 0) {
				lines << QStringLiteral("search error: %1").arg(static_cast<qint64>(position));
				break;
			}
			++matchCount;
			QStringList groups;
			for (int i = 0; i < region->num_regs; ++i) {
				if (region->beg[i] >= 0) {
					groups << QStringLiteral("$%1='%2'")
								  .arg(i)
								  .arg(QString::fromLatin1(subject.mid(region->beg[i],
																	   region->end[i] - region->beg[i])));
				} else {
					groups << QStringLiteral("$%1=<unmatched>").arg(i);
				}
			}
			lines << QStringLiteral("match %1 at %2: %3")
						 .arg(matchCount)
						 .arg(static_cast<qint64>(position))
						 .arg(groups.join(QStringLiteral(", ")));

			if (region->end[0] <= start) {
				break;
			}
			start = region->end[0];
		}
		if (matchCount == 0) {
			lines << QStringLiteral("no matches");
		}

		onig_region_free(region, 1);
		onig_free(regex);
	}

	m_regexOutput->setPlainText(lines.join('\n'));
}

void MainWindow::runUtilityChecks() {
	if (!m_utilityOutput)
		return;
	QStringList lines;

	// CircularBuffer
	CircularBuffer<int> buffer(4);
	for (int value = 10; value <= 50; value += 10) {
		buffer.append(value);
	}
	lines << QStringLiteral("CircularBuffer<int>(4): appended 10,20,30,40,50 -> currentIndex=%1, minIndex=%2, [%3, %4, %5, %6]")
				 .arg(buffer.currentIndex())
				 .arg(buffer.minIndex())
				 .arg(buffer.at(1)).arg(buffer.at(2)).arg(buffer.at(3)).arg(buffer.at(4));

	// MemoryPointer
	{
		MemoryPointer<int> pointer;
		pointer.reset(static_cast<int *>(std::malloc(sizeof(int))));
		if (pointer) {
			*pointer = 42;
		}
		lines << QStringLiteral("MemoryPointer<int>: value=%1 (freed automatically when leaving the scope)")
					 .arg(pointer ? *pointer : -1);
	}

	// ScopeGuard
	int released = 0;
	{
		ScopeGuard guard([]() {}, [&released]() { ++released; });
		lines << QStringLiteral("ScopeGuard: acquired, released so far=%1").arg(released);
	}
	lines << QStringLiteral("ScopeGuard: released after scope exit=%1").arg(released);

	// ThreadLocal
	{
		ThreadLocal<int> local;
		local.reset(new int(11));
		const int mainValue = local.get() ? *local.get() : -1;

		int workerValue = -1;
		QThread *worker = QThread::create([&local, &workerValue]() {
			const bool initiallyEmpty = (local.get() == nullptr);
			local.reset(new int(22));
			workerValue = (initiallyEmpty && local.get() != nullptr) ? *local.get() : -2;
		});
		worker->start();
		worker->wait(5000);
		delete worker;
		QCoreApplication::processEvents();

		const int mainAfterWorker = local.get() ? *local.get() : -1;
		local.clearAll();
		const int mainAfterClear = local.get() ? *local.get() : -1;
		lines << QStringLiteral("ThreadLocal<int>: main=%1, worker=%2 (isolated), main after worker=%3, after clearAll=%4")
					 .arg(mainValue).arg(workerValue).arg(mainAfterWorker).arg(mainAfterClear);
	}

	m_utilityOutput->setPlainText(lines.join('\n'));
}

// ---------------------------------------------------------------------------
// Diagnostics: Widgets showcase
// ---------------------------------------------------------------------------

QWidget *MainWindow::createWidgetsTab() {
	QWidget *tab = new QWidget;
	QVBoxLayout *layout = new QVBoxLayout(tab);

	// --- Splitter ---
	layout->addWidget(new QLabel(QStringLiteral("Splitter (hideIndex / showIndex):"), tab));
	Splitter *splitter = new Splitter(tab);
	splitter->setMinimumHeight(170);

	QListWidget *files = new QListWidget(splitter);
	files->addItems({ QStringLiteral("main.cpp"), QStringLiteral("MainWindow.cpp"),
					  QStringLiteral("Pty.cpp"), QStringLiteral("ConPty.cpp"),
					  QStringLiteral("ScrollBar.cpp"), QStringLiteral("PopupWidget.cpp") });

	QPlainTextEdit *preview = new QPlainTextEdit(splitter);
	preview->setReadOnly(true);
	preview->setPlainText(QStringLiteral("// WindTerm Splitter demo\n"
										 "// The middle pane can be hidden and restored\n"
										 "// through Splitter::hideIndex(1) / showIndex(1).\n"
										 "splitter->hideIndex(1);\n"
										 "splitter->showIndex(1);\n"));

	QListWidget *properties = new QListWidget(splitter);
	properties->addItems({ QStringLiteral("Qt::Horizontal"), QStringLiteral("3 panes"),
						   QStringLiteral("Middle pane toggleable") });

	splitter->addWidget(files);
	splitter->addWidget(preview);
	splitter->addWidget(properties);
	splitter->setSizes({ 150, 420, 180 });
	layout->addWidget(splitter, 1);

	QPushButton *toggleButton = new QPushButton(QStringLiteral("Toggle middle pane"), tab);
	connect(toggleButton, &QPushButton::clicked, this, [splitter]() {
		const bool visible = splitter->isIndexVisible(1);
		splitter->setIndexVisible(1, !visible);
	});
	layout->addWidget(toggleButton, 0, Qt::AlignLeft);

	// --- ScrollBar (64-bit range) ---
	layout->addWidget(new QLabel(QStringLiteral("ScrollBar with 64-bit range 0 .. 10,000,000,000:"), tab));
	QHBoxLayout *scrollRow = new QHBoxLayout;
	m_scrollBar = new ScrollBar(Qt::Horizontal, tab);
	m_scrollBar->setRange(0, 10000000000LL);
	m_scrollBar->setPage(1000000);
	m_scrollBar->setSingleStep(1000);
	m_scrollBar->setValue(2500000000LL);
	m_scrollValueLabel = new QLabel(tab);
	m_scrollValueLabel->setMinimumWidth(260);
	scrollRow->addWidget(m_scrollBar, 1);
	scrollRow->addWidget(m_scrollValueLabel);
	layout->addLayout(scrollRow);

	m_scrollValueLabel->setText(QStringLiteral("value = %1 / %2")
									.arg(m_scrollBar->value()).arg(m_scrollBar->maximum()));
	connect(m_scrollBar, &ScrollBar::valueChanged, this, [this](qint64 value, qint64) {
		if (m_scrollValueLabel)
			m_scrollValueLabel->setText(QStringLiteral("value = %1 / %2")
											.arg(value).arg(m_scrollBar->maximum()));
	});

	// --- PopupWidget ---
	QPushButton *popupButton = new QPushButton(QStringLiteral("Show PopupWidget"), tab);
	popupButton->setCheckable(true);
	connect(popupButton, &QPushButton::clicked, this, &MainWindow::showWidgetsPopup);
	layout->addWidget(popupButton, 0, Qt::AlignLeft);

	layout->addStretch(1);
	return tab;
}

void MainWindow::showWidgetsPopup() {
	QWidget *anchor = qobject_cast<QWidget *>(sender());
	if (!anchor) {
		return;
	}
	if (m_popup) {
		PopupWidget *old = m_popup;
		m_popup = nullptr;
		old->close();
	}

	PopupWidget *popup = new PopupWidget(anchor);
	m_popup = popup;
	connect(popup, &QObject::destroyed, this, [this, popup]() {
		if (m_popup == popup) {
			m_popup = nullptr;
		}
	});

	QWidget *content = new QWidget;
	QVBoxLayout *contentLayout = new QVBoxLayout(content);
	contentLayout->addWidget(new QLabel(QStringLiteral("This is a WindTerm PopupWidget."), content));
	contentLayout->addWidget(new QLabel(QStringLiteral("It is anchored to its parent button and\nfades in with a QGraphicsOpacityEffect."), content));
	popup->setCentralWidget(content);
	popup->show(PopupWidget::RightArea, PopupWidget::BottomArea);
}
