#pragma once

#include <QMainWindow>
#include <QString>

class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QThread;

class ConPty;
class PopupWidget;
class ScrollBar;
class SshWorker;

class MainWindow : public QMainWindow {
	Q_OBJECT

public:
	explicit MainWindow(QWidget *parent = nullptr);
	~MainWindow() override;

public slots:
	void startConPty();
	void stopConPty();

private slots:
	void onPtyReadyRead();
	void onPtyError();
	void sendConPtyInput();
	void updateTelnetInfo();
	void connectSsh();
	void disconnectSsh();
	void onSshOutput(const QString &text);
	void onSshError(const QString &message);
	void onSshFinished();
	void runCryptoDemo();
	void runRegexDemo();
	void runUtilityChecks();
	void showWidgetsPopup();

private:
	QWidget *createShellTab();
	QWidget *createTelnetTab();
	QWidget *createSshTab();
	QWidget *createCryptoUtilitiesTab();
	QWidget *createWidgetsTab();

	// Local shell (ConPTY)
	QPlainTextEdit *m_ptyOutput = nullptr;
	QLineEdit *m_ptyInput = nullptr;
	QPushButton *m_ptyStartButton = nullptr;
	QPushButton *m_ptyStopButton = nullptr;
	QLabel *m_ptyStatus = nullptr;
	ConPty *m_conpty = nullptr;

	// Telnet inspector
	QSpinBox *m_telnetCommandCode = nullptr;
	QLabel *m_telnetCommandName = nullptr;
	QSpinBox *m_telnetOptionCode = nullptr;
	QLabel *m_telnetOptionName = nullptr;
	QListWidget *m_telnetOptionList = nullptr;

	// SSH client
	QLineEdit *m_sshHost = nullptr;
	QLineEdit *m_sshPort = nullptr;
	QLineEdit *m_sshUser = nullptr;
	QLineEdit *m_sshPassword = nullptr;
	QLineEdit *m_sshCommand = nullptr;
	QPushButton *m_sshConnectButton = nullptr;
	QPushButton *m_sshDisconnectButton = nullptr;
	QPlainTextEdit *m_sshOutput = nullptr;
	QLabel *m_sshStatus = nullptr;
	QThread *m_sshThread = nullptr;
	SshWorker *m_sshWorker = nullptr;

	// Crypto & utilities
	QLineEdit *m_cryptoPassword = nullptr;
	QPlainTextEdit *m_cryptoOutput = nullptr;
	QPlainTextEdit *m_regexOutput = nullptr;
	QPlainTextEdit *m_utilityOutput = nullptr;

	// Widgets showcase
	ScrollBar *m_scrollBar = nullptr;
	QLabel *m_scrollValueLabel = nullptr;
	PopupWidget *m_popup = nullptr;
};
