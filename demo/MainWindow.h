#pragma once

#include "ConnectionProfile.h"
#include "session/SshSession.h"

#include <QMainWindow>
#include <QPointer>
#include <QString>

class QAction;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QProgressDialog;
class QSpinBox;
class QSplitter;
class QStackedWidget;
class QTabWidget;
class QTimer;
class QWidget;

class ConnectionStore;
class PerformanceMonitor;
class PopupWidget;
class ScrollBar;
class SftpTransfer;
class TerminalTab;

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr, int perfHeartbeatMs = 5000);
    ~MainWindow() override;

public slots:
    /// Opens an interactive local shell tab (kept for the --screenshot demo mode).
    void startConPty();

protected:
    void closeEvent(QCloseEvent *event) override;

private slots:
    void onConnectionSelectionChanged();
    void onConnectionActivated();
    void onStoreChanged();
    void onNewConnection();
    void onEditConnection();
    void onDeleteConnection();
    void onConnectSelected();
    void showConnectionContextMenu(const QPoint &pos);
    void onTabChanged(int index);
    void onTabCloseRequested(int index);
    void onReconnect();
    void onDisconnect();
    void onCloseTab();
    void onCopy();
    void onPaste();
    void onSelectAll();
    void onFind();
    void onZoomIn();
    void onZoomOut();
    void onZoomReset();
    void onClearScrollback();
    void onResetTerminal();
    void onToggleSidebar();
    void onToggleDarkTheme();
    void onShowTelnetInspector();
    void onShowCryptoUtilities();
    void onShowWidgets();
    void onSftpTransfer();
    void onAbout();
    void updateStatus();
    void updateActions();

private:
    // --- app shell ---
    QWidget *createSidebar();
    QWidget *createWelcomePage();
    void createActions();
    void createMenus();
    void createToolBar();
    void rebuildConnectionList(const QString &selectId = QString());
    QString selectedProfileId() const;
    void selectProfile(const QString &id);

    // --- sessions ---
    TerminalTab *currentTerminalTab() const;
    TerminalTab *connectProfile(const ConnectionProfile &profile,
                                const ConnectionCredentials &credentials,
                                SshSession::Options::HostKeyPolicy policy = SshSession::Options::Ask);
    void promptAndConnect(const QString &profileId);
    void handleHostKeyPrompt(TerminalTab *tab, int status, const QString &fingerprint,
                             const QString &keyType, const QString &host, quint16 port,
                             bool canRemember);
    void shutdownSessions();
    void handleSftpHostKeyPrompt(SftpTransfer *transfer, int status, const QString &fingerprint,
                                 const QString &keyType, const QString &host, quint16 port,
                                 bool canRemember);
    void shutdownSftpTransfer();
    QString sessionSummary() const;
    void openDiagnosticsTab(QWidget *page, const QString &title, QPointer<QWidget> *slot);
    void forgetDiagnosticsTab(QWidget *page);

    // --- diagnostics tabs (preserved from the original component demo) ---
    QWidget *createTelnetTab();
    QWidget *createCryptoUtilitiesTab();
    QWidget *createWidgetsTab();
    void updateTelnetInfo();
    void runCryptoDemo();
    void runRegexDemo();
    void runUtilityChecks();
    void showWidgetsPopup();

    ConnectionStore *m_store = nullptr;
    PerformanceMonitor *m_perf = nullptr;

    QSplitter *m_splitter = nullptr;
    QWidget *m_sidebar = nullptr;
    QListWidget *m_connectionList = nullptr;
    QAction *m_actEditConnection = nullptr;
    QAction *m_actDeleteConnection = nullptr;
    QAction *m_actConnectSelected = nullptr;

    // SFTP file transfer (single active transfer at a time).
    QAction *m_actSftpTransfer = nullptr;
    QPointer<SftpTransfer> m_sftp;
    QPointer<QProgressDialog> m_sftpProgress;

    QStackedWidget *m_stack = nullptr;
    QWidget *m_welcomePage = nullptr;
    QTabWidget *m_tabs = nullptr;

    QLabel *m_statusLabel = nullptr;
    QLabel *m_endpointLabel = nullptr;
    QLabel *m_cursorLabel = nullptr;
    QLabel *m_sizeLabel = nullptr;
    QTimer *m_statusTimer = nullptr;

    // Actions whose enabled state depends on the active tab.
    QAction *m_actReconnect = nullptr;
    QAction *m_actDisconnect = nullptr;
    QAction *m_actCloseTab = nullptr;
    QAction *m_actCopy = nullptr;
    QAction *m_actPaste = nullptr;
    QAction *m_actSelectAll = nullptr;
    QAction *m_actFind = nullptr;
    QAction *m_actZoomIn = nullptr;
    QAction *m_actZoomOut = nullptr;
    QAction *m_actZoomReset = nullptr;
    QAction *m_actClearScrollback = nullptr;
    QAction *m_actResetTerminal = nullptr;
    QAction *m_actToggleSidebar = nullptr;
    QAction *m_actDarkTheme = nullptr;

    // Diagnostics: Telnet inspector
    QPointer<QWidget> m_telnetTab;
    QPointer<QSpinBox> m_telnetCommandCode;
    QPointer<QLabel> m_telnetCommandName;
    QPointer<QSpinBox> m_telnetOptionCode;
    QPointer<QLabel> m_telnetOptionName;
    QPointer<QListWidget> m_telnetOptionList;

    // Diagnostics: Crypto & utilities
    QPointer<QWidget> m_cryptoTab;
    QPointer<QLineEdit> m_cryptoPassword;
    QPointer<QPlainTextEdit> m_cryptoOutput;
    QPointer<QPlainTextEdit> m_regexOutput;
    QPointer<QPlainTextEdit> m_utilityOutput;

    // Diagnostics: Widgets showcase
    QPointer<QWidget> m_widgetsTab;
    QPointer<ScrollBar> m_scrollBar;
    QPointer<QLabel> m_scrollValueLabel;
    QPointer<PopupWidget> m_popup;
};
