#include "MainWindow.h"

#include <QApplication>
#include <QCoreApplication>
#include <QFont>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSpinBox>
#include <QStatusBar>
#include <QTabWidget>
#include <QTextCursor>
#include <QThread>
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

#include "SshWorker.h"

namespace {

QString stripAnsiEscapes(const QString &text) {
	// CSI sequences, OSC sequences, character-set selection and 2-byte ESC codes.
	static const QRegularExpression ansi(
		QStringLiteral("\\x1B(?:\\[[0-9;?]*[ -/]*[@-~]|\\][^\\x07\\x1B]*(?:\\x07|\\x1B\\\\)|[()][0-9A-Za-z]|[=>])")
	);
	QString result = text;
	result.remove(ansi);
	result.remove(QChar('\r'));
	return result;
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

MainWindow::MainWindow(QWidget *parent)
	: QMainWindow(parent) {
	setWindowTitle(QStringLiteral("WindTerm Components Demo (Qt %1, libssh %2)")
					   .arg(QString::fromLatin1(qVersion()), SshWorker::libsshVersion()));
	resize(1024, 680);

	QTabWidget *tabs = new QTabWidget(this);
	tabs->addTab(createShellTab(), QStringLiteral("Local Shell (ConPTY)"));
	tabs->addTab(createTelnetTab(), QStringLiteral("Telnet Inspector"));
	tabs->addTab(createSshTab(), QStringLiteral("SSH (libssh)"));
	tabs->addTab(createCryptoUtilitiesTab(), QStringLiteral("Crypto & Utilities"));
	tabs->addTab(createWidgetsTab(), QStringLiteral("Widgets"));
	setCentralWidget(tabs);

	statusBar()->showMessage(QStringLiteral("WindTerm components: Pty/ConPty, Telnet, Utility, Widgets, libssh, Onigmo"));
}

MainWindow::~MainWindow() {
	stopConPty();

	if (m_sshWorker) {
		m_sshWorker->cancel();
	}
	if (m_sshThread) {
		m_sshThread->quit();
		m_sshThread->wait(6000);
		m_sshThread = nullptr;
		m_sshWorker = nullptr;
	}
}

// ---------------------------------------------------------------------------
// Local Shell (ConPTY)
// ---------------------------------------------------------------------------

QWidget *MainWindow::createShellTab() {
	QWidget *tab = new QWidget;
	QVBoxLayout *layout = new QVBoxLayout(tab);

	QHBoxLayout *toolbar = new QHBoxLayout;
	m_ptyStartButton = new QPushButton(QStringLiteral("Start cmd.exe"), tab);
	m_ptyStopButton = new QPushButton(QStringLiteral("Stop"), tab);
	m_ptyStopButton->setEnabled(false);
	m_ptyStatus = new QLabel(QStringLiteral("Stopped"), tab);
	toolbar->addWidget(m_ptyStartButton);
	toolbar->addWidget(m_ptyStopButton);
	toolbar->addWidget(m_ptyStatus, 1);
	layout->addLayout(toolbar);

	m_ptyOutput = createMonospaceOutput(tab);
	layout->addWidget(m_ptyOutput, 1);

	QHBoxLayout *inputRow = new QHBoxLayout;
	m_ptyInput = new QLineEdit(tab);
	m_ptyInput->setPlaceholderText(QStringLiteral("Type a command and press Enter (e.g. ver, dir, echo hello)"));
	m_ptyInput->setEnabled(false);
	QPushButton *sendButton = new QPushButton(QStringLiteral("Send"), tab);
	inputRow->addWidget(new QLabel(QStringLiteral("Input:"), tab));
	inputRow->addWidget(m_ptyInput, 1);
	inputRow->addWidget(sendButton);
	layout->addLayout(inputRow);

	connect(m_ptyStartButton, &QPushButton::clicked, this, &MainWindow::startConPty);
	connect(m_ptyStopButton, &QPushButton::clicked, this, &MainWindow::stopConPty);
	connect(m_ptyInput, &QLineEdit::returnPressed, this, &MainWindow::sendConPtyInput);
	connect(sendButton, &QPushButton::clicked, this, &MainWindow::sendConPtyInput);
	return tab;
}

void MainWindow::startConPty() {
	if (!ConPty::isAvailable()) {
		m_ptyStatus->setText(QStringLiteral("ConPTY is not available on this Windows version"));
		return;
	}

	if (m_conpty) {
		stopConPty();
	}

	m_conpty = new ConPty(this);
	connect(m_conpty, &Pty::readyRead, this, &MainWindow::onPtyReadyRead);
	connect(m_conpty, &Pty::errorOccurred, this, &MainWindow::onPtyError);

	if (!m_conpty->createProcess(QStringLiteral("cmd.exe"), QStringLiteral("/k chcp 65001>nul"),
								 QString(), QStringList(), 24, 80)) {
		const QString error = m_conpty->errorString();
		delete m_conpty;
		m_conpty = nullptr;
		m_ptyStatus->setText(QStringLiteral("Failed to start: %1").arg(error));
		return;
	}

	m_ptyStatus->setText(QStringLiteral("Running (ConPTY 24x80)"));
	m_ptyStartButton->setEnabled(false);
	m_ptyStopButton->setEnabled(true);
	m_ptyInput->setEnabled(true);
	m_ptyInput->setFocus();
}

void MainWindow::stopConPty() {
	if (m_conpty) {
		ConPty *pty = m_conpty;
		m_conpty = nullptr;
		pty->disconnect(this);
		// ~ConPty() stops the pseudo console and joins the pipe thread.
		delete pty;
	}
	if (m_ptyStartButton) {
		m_ptyStartButton->setEnabled(true);
	}
	if (m_ptyStopButton) {
		m_ptyStopButton->setEnabled(false);
	}
	if (m_ptyInput) {
		m_ptyInput->setEnabled(false);
	}
	if (m_ptyStatus) {
		m_ptyStatus->setText(QStringLiteral("Stopped"));
	}
}

void MainWindow::onPtyReadyRead() {
	if (!m_conpty) {
		return;
	}
	const QByteArray data = m_conpty->readAll();
	if (data.isEmpty()) {
		return;
	}
	const QString text = stripAnsiEscapes(QString::fromUtf8(data));
	if (text.isEmpty()) {
		return;
	}
	m_ptyOutput->moveCursor(QTextCursor::End);
	m_ptyOutput->insertPlainText(text);
	m_ptyOutput->ensureCursorVisible();
}

void MainWindow::onPtyError() {
	if (!m_conpty) {
		return;
	}
	const QString error = m_conpty->errorString();
	if (error.isEmpty()) {
		return;
	}
	m_ptyStatus->setText(QStringLiteral("Process exited: %1").arg(error));
	m_ptyOutput->appendPlainText(QStringLiteral("\n[ConPTY] %1").arg(error));
	m_ptyStartButton->setEnabled(true);
	m_ptyStopButton->setEnabled(false);
	m_ptyInput->setEnabled(false);
}

void MainWindow::sendConPtyInput() {
	if (!m_conpty) {
		return;
	}
	const QString text = m_ptyInput->text();
	m_conpty->write((text + QStringLiteral("\r\n")).toUtf8());
	m_ptyInput->clear();
}

// ---------------------------------------------------------------------------
// Telnet Inspector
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
// SSH (libssh)
// ---------------------------------------------------------------------------

QWidget *MainWindow::createSshTab() {
	QWidget *tab = new QWidget;
	QVBoxLayout *layout = new QVBoxLayout(tab);

	QFormLayout *form = new QFormLayout;
	m_sshHost = new QLineEdit(tab);
	m_sshHost->setPlaceholderText(QStringLiteral("host name or IP address"));
	m_sshPort = new QLineEdit(QStringLiteral("22"), tab);
	m_sshUser = new QLineEdit(tab);
	m_sshPassword = new QLineEdit(tab);
	m_sshPassword->setEchoMode(QLineEdit::Password);
	m_sshCommand = new QLineEdit(QStringLiteral("uname -a"), tab);
	form->addRow(QStringLiteral("Host:"), m_sshHost);
	form->addRow(QStringLiteral("Port:"), m_sshPort);
	form->addRow(QStringLiteral("User:"), m_sshUser);
	form->addRow(QStringLiteral("Password:"), m_sshPassword);
	form->addRow(QStringLiteral("Command:"), m_sshCommand);
	layout->addLayout(form);

	QHBoxLayout *buttons = new QHBoxLayout;
	m_sshConnectButton = new QPushButton(QStringLiteral("Connect && Run"), tab);
	m_sshDisconnectButton = new QPushButton(QStringLiteral("Cancel"), tab);
	m_sshDisconnectButton->setEnabled(false);
	m_sshStatus = new QLabel(QStringLiteral("Not connected. libssh %1 (mbedTLS backend)")
								 .arg(SshWorker::libsshVersion()), tab);
	buttons->addWidget(m_sshConnectButton);
	buttons->addWidget(m_sshDisconnectButton);
	buttons->addWidget(m_sshStatus, 1);
	layout->addLayout(buttons);

	layout->addWidget(new QLabel(QStringLiteral("Remote output:"), tab));
	m_sshOutput = createMonospaceOutput(tab);
	layout->addWidget(m_sshOutput, 1);

	connect(m_sshConnectButton, &QPushButton::clicked, this, &MainWindow::connectSsh);
	connect(m_sshDisconnectButton, &QPushButton::clicked, this, &MainWindow::disconnectSsh);
	return tab;
}

void MainWindow::connectSsh() {
	if (m_sshThread) {
		return;
	}

	SshWorker::Options options;
	options.host = m_sshHost->text().trimmed();
	if (options.host.isEmpty()) {
		m_sshStatus->setText(QStringLiteral("Enter a host name first."));
		m_sshHost->setFocus();
		return;
	}
	bool ok = false;
	const int port = m_sshPort->text().trimmed().toInt(&ok);
	options.port = static_cast<quint16>((ok && port > 0 && port < 65536) ? port : 22);
	options.user = m_sshUser->text().trimmed();
	options.password = m_sshPassword->text();
	options.command = m_sshCommand->text().isEmpty() ? QStringLiteral("whoami") : m_sshCommand->text();

	m_sshOutput->clear();
	m_sshStatus->setText(QStringLiteral("Connecting to %1:%2 ...").arg(options.host).arg(options.port));
	m_sshConnectButton->setEnabled(false);
	m_sshDisconnectButton->setEnabled(true);

	QThread *thread = new QThread(this);
	SshWorker *worker = new SshWorker;
	worker->setOptions(options);
	worker->moveToThread(thread);

	connect(thread, &QThread::started, worker, &SshWorker::run);
	connect(worker, &SshWorker::output, this, &MainWindow::onSshOutput);
	connect(worker, &SshWorker::error, this, &MainWindow::onSshError);
	connect(worker, &SshWorker::finished, thread, &QThread::quit);
	connect(worker, &SshWorker::finished, worker, &QObject::deleteLater);
	connect(thread, &QThread::finished, this, &MainWindow::onSshFinished);
	connect(thread, &QThread::finished, thread, &QObject::deleteLater);

	m_sshThread = thread;
	m_sshWorker = worker;
	thread->start();
}

void MainWindow::disconnectSsh() {
	if (m_sshWorker) {
		m_sshWorker->cancel();
		m_sshStatus->setText(QStringLiteral("Cancelling..."));
		m_sshDisconnectButton->setEnabled(false);
	}
}

void MainWindow::onSshOutput(const QString &text) {
	m_sshOutput->moveCursor(QTextCursor::End);
	m_sshOutput->insertPlainText(text);
	m_sshOutput->ensureCursorVisible();
}

void MainWindow::onSshError(const QString &message) {
	m_sshOutput->appendPlainText(QStringLiteral("\n[ssh error] %1").arg(message));
	m_sshStatus->setText(message);
}

void MainWindow::onSshFinished() {
	m_sshThread = nullptr;
	m_sshWorker = nullptr;
	m_sshConnectButton->setEnabled(true);
	m_sshDisconnectButton->setEnabled(false);
	if (m_sshStatus->text() == QStringLiteral("Cancelling...")) {
		m_sshStatus->setText(QStringLiteral("Disconnected"));
	} else if (m_sshStatus->text().startsWith(QStringLiteral("Connecting"))) {
		m_sshStatus->setText(QStringLiteral("Disconnected"));
	}
}

// ---------------------------------------------------------------------------
// Crypto & Utilities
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
// Widgets showcase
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
