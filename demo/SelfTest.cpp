#include "SelfTest.h"

#include <QApplication>
#include <QByteArray>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QKeyEvent>
#include <QLabel>
#include <QRegularExpression>
#include <QScrollBar>
#include <QStyle>
#include <QStyleFactory>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTextStream>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

#include <climits>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <utility>

#include <libssh/libssh.h>
#include <oniguruma.h>

#include "CircularBuffer.h"
#include "ConnectionDialog.h"
#include "ConnectionProfile.h"
#include "ConnectionStore.h"
#include "ConPty.h"
#include "Cryptographic.h"
#include "LocalSession.h"
#include "Localization.h"
#include "Logging.h"
#include "MemoryPointer.h"
#include "PerformanceMonitor.h"
#include "PopupWidget.h"
#include "ScopeGuard.h"
#include "ScrollBar.h"
#include "SftpTransfer.h"
#include "SshSession.h"
#include "Splitter.h"
#include "TelnetProtocol.h"
#include "TelnetSession.h"
#include "TerminalEmulator.h"
#include "TerminalView.h"
#include "Theme.h"
#include "ThreadLocal.h"

namespace {

struct CheckResult {
	QString name;
	QString error;
};

int *allocInt(int value) {
	int *p = static_cast<int *>(std::malloc(sizeof(int)));
	if (p) {
		*p = value;
	}
	return p;
}

bool waitUntil(const std::function<bool()> &predicate, int timeoutMs, int sliceMs = 10) {
	QElapsedTimer timer;
	timer.start();
	while (timer.elapsed() < timeoutMs) {
		QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
		if (predicate()) {
			return true;
		}
		QThread::msleep(static_cast<unsigned long>(sliceMs));
	}
	QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
	return predicate();
}

} // namespace

int SelfTest::runAll(QTextStream *out) {
	const CheckResult results[] = {
		{ QStringLiteral("Cryptographic (PBKDF2/AES-256-CBC)"), checkCryptographic() },
		{ QStringLiteral("CircularBuffer"), checkCircularBuffer() },
		{ QStringLiteral("MemoryPointer"), checkMemoryPointer() },
		{ QStringLiteral("ScopeGuard"), checkScopeGuard() },
		{ QStringLiteral("ThreadLocal"), checkThreadLocal() },
		{ QStringLiteral("TelnetProtocol"), checkTelnet() },
		{ QStringLiteral("Onigmo regular expressions"), checkRegex() },
		{ QStringLiteral("libssh (mbedTLS backend)"), checkLibssh() },
		{ QStringLiteral("ConPTY (cmd.exe)"), checkConPty() },
		{ QStringLiteral("Widgets (ScrollBar/Splitter/PopupWidget)"), checkWidgets() },
		{ QStringLiteral("TerminalEmulator (VT100/xterm)"), checkTerminalEmulator() },
		{ QStringLiteral("TerminalView (keyboard/selection/zoom)"), checkTerminalView() },
		{ QStringLiteral("ConnectionStore (JSON profiles)"), checkConnectionStore() },
		{ QStringLiteral("LocalSession (ConPTY)"), checkLocalSession() },
		{ QStringLiteral("TelnetSession (negotiation/NAWS)"), checkTelnetSession() },
		{ QStringLiteral("Logging (levels/rotation/categories)"), checkLogging() },
		{ QStringLiteral("PerformanceMonitor (counters/heartbeat)"), checkPerformanceMonitor() },
		{ QStringLiteral("Session option validation"), checkSessionOptions() },
		{ QStringLiteral("Theme (dark/light palette)"), checkTheme() },
		{ QStringLiteral("Localization (Simplified Chinese default)"), checkLocalization() },
	};

	int failures = 0;
	for (const CheckResult &result : results) {
		if (result.error.isEmpty()) {
			*out << "[PASS] " << result.name << '\n';
		} else {
			++failures;
			*out << "[FAIL] " << result.name << ": " << result.error << '\n';
		}
		out->flush();
	}

	*out << "SELF-TEST RESULT: "
		 << (failures == 0 ? QStringLiteral("ALL PASSED")
						   : QStringLiteral("%1 FAILED").arg(failures))
		 << '\n';
	out->flush();
	return failures;
}

QString SelfTest::checkCryptographic() {
	const QByteArray salt = Cryptographic::salt();
	if (salt.isEmpty()) {
		return QStringLiteral("salt() returned an empty value");
	}

	const QByteArray derived = Cryptographic::pbkdf2(QByteArrayLiteral("windaegis-password"), salt);
	if (derived.size() != 48) {
		return QStringLiteral("pbkdf2() returned %1 bytes, expected 48").arg(derived.size());
	}

	const QByteArray plain = QString::fromUtf8("WindAegis self-test \xE4\xBD\xA0\xE5\xA5\xBD").toUtf8();
	const QByteArray encrypted = Cryptographic::encrypt(plain, derived);
	if (encrypted.isEmpty()) {
		return QStringLiteral("encrypt() returned an empty value");
	}
	if (encrypted.contains(plain)) {
		return QStringLiteral("encrypt() left the plaintext unchanged");
	}

	const QByteArray decrypted = Cryptographic::decrypt(encrypted, derived);
	if (decrypted != plain) {
		return QStringLiteral("decrypt(encrypt(plain)) does not match the plaintext "
							  "(got %1 bytes, expected %2)")
			.arg(decrypted.size()).arg(plain.size());
	}

	// A different key must not decrypt the same ciphertext back to the plaintext.
	const QByteArray wrongKey = Cryptographic::pbkdf2(QByteArrayLiteral("other-password"), salt);
	const QByteArray wrongDecrypted = Cryptographic::decrypt(encrypted, wrongKey);
	if (wrongDecrypted == plain) {
		return QStringLiteral("decrypt() succeeded with the wrong key");
	}

	return QString();
}

QString SelfTest::checkCircularBuffer() {
	CircularBuffer<int> buffer(4);
	if (buffer.capacity() != 4) {
		return QStringLiteral("capacity() is %1, expected 4").arg(buffer.capacity());
	}
	if (buffer.currentIndex() != -1 || buffer.minIndex() != 0) {
		return QStringLiteral("fresh buffer has currentIndex=%1 minIndex=%2")
			.arg(buffer.currentIndex()).arg(buffer.minIndex());
	}

	for (int value = 10; value <= 50; value += 10) {
		buffer.append(value);
	}

	if (buffer.currentIndex() != 4) {
		return QStringLiteral("currentIndex() is %1 after 5 appends, expected 4")
			.arg(buffer.currentIndex());
	}
	if (buffer.minIndex() != 1) {
		return QStringLiteral("minIndex() is %1 after 5 appends into capacity 4, expected 1")
			.arg(buffer.minIndex());
	}
	if (buffer.at(1) != 20 || buffer[1] != 20) {
		return QStringLiteral("oldest retained value is %1, expected 20").arg(buffer.at(1));
	}
	if (buffer.at(4) != 50 || buffer[4] != 50) {
		return QStringLiteral("newest value is %1, expected 50").arg(buffer.at(4));
	}
	if (buffer.at(2) != 30 || buffer.at(3) != 40) {
		return QStringLiteral("wrapped values are %1, %2, expected 30, 40")
			.arg(buffer.at(2)).arg(buffer.at(3));
	}

	// Capacity is rounded up to a power of two.
	CircularBuffer<int> rounded(5);
	if (rounded.capacity() != 8) {
		return QStringLiteral("capacity(5) rounded to %1, expected 8").arg(rounded.capacity());
	}

	return QString();
}

QString SelfTest::checkMemoryPointer() {
	MemoryPointer<int> pointer;
	if (pointer || !pointer.isNull()) {
		return QStringLiteral("default constructed pointer is not null");
	}

	pointer.reset(allocInt(5));
	if (!pointer || pointer.isNull() || *pointer != 5) {
		return QStringLiteral("reset()/dereference failed");
	}

	// Resetting again must free the old allocation and take the new one.
	pointer.reset(allocInt(6));
	if (*pointer != 6) {
		return QStringLiteral("second reset() did not replace the value");
	}

	int *raw = pointer.release();
	if (pointer || !pointer.isNull()) {
		return QStringLiteral("release() did not clear the pointer");
	}
	if (raw == nullptr || *raw != 6) {
		std::free(raw);
		return QStringLiteral("release() returned an invalid pointer");
	}
	std::free(raw);

	// Move construction transfers ownership.
	MemoryPointer<int> source;
	source.reset(allocInt(7));
	MemoryPointer<int> target(std::move(source));
	if (source || !source.isNull()) {
		return QStringLiteral("move construction did not clear the source");
	}
	if (!target || *target != 7) {
		return QStringLiteral("move construction lost the value");
	}

	// Move assignment transfers ownership as well.
	MemoryPointer<int> assigned;
	assigned = std::move(target);
	if (target || !assigned || *assigned != 7) {
		return QStringLiteral("move assignment failed");
	}

	assigned = nullptr;
	if (!assigned.isNull()) {
		return QStringLiteral("assignment from nullptr did not free the pointer");
	}

	return QString();
}

QString SelfTest::checkScopeGuard() {
	int acquired = 0;
	int released = 0;

	{
		ScopeGuard guard([&acquired]() { ++acquired; }, [&released]() { ++released; });
		if (acquired != 1) {
			return QStringLiteral("acquire callback ran %1 times, expected 1").arg(acquired);
		}
		if (released != 0) {
			return QStringLiteral("release callback ran before scope exit");
		}
	}
	if (released != 1) {
		return QStringLiteral("release callback ran %1 times after scope exit, expected 1")
			.arg(released);
	}

	// Moving a guard must keep exactly one release call.
	released = 0;
	{
		ScopeGuard guard([]() {}, [&released]() { ++released; });
		ScopeGuard moved(std::move(guard));
		if (released != 0) {
			return QStringLiteral("moving a guard released it prematurely");
		}
	}
	if (released != 1) {
		return QStringLiteral("moved guard released %1 times, expected 1").arg(released);
	}

	// cancel() suppresses the release callback.
	int canceled = 0;
	{
		ScopeGuard guard([]() {}, [&canceled]() { ++canceled; });
		guard.cancel();
	}
	if (canceled != 0) {
		return QStringLiteral("cancel() did not suppress the release callback");
	}

	return QString();
}

QString SelfTest::checkThreadLocal() {
	ThreadLocal<int> local;
	if (local.get() != nullptr) {
		return QStringLiteral("fresh ThreadLocal returned a value");
	}
	if (local.mainThreadId() != std::this_thread::get_id()) {
		return QStringLiteral("mainThreadId() does not match the constructing thread");
	}

	local.reset(new int(11));
	if (local.get() == nullptr || *local.get() != 11) {
		return QStringLiteral("reset()/get() failed on the main thread");
	}

	// A worker thread must not see the main thread's value.
	bool workerFailed = false;
	QString workerError;

	QThread *worker = QThread::create([&local, &workerFailed, &workerError]() {
		if (local.get() != nullptr) {
			workerFailed = true;
			workerError = QStringLiteral("worker thread observed the main thread's value");
			return;
		}
		local.reset(new int(22));
		if (local.get() == nullptr || *local.get() != 22) {
			workerFailed = true;
			workerError = QStringLiteral("worker thread could not store its own value");
		}
	});
	worker->start();
	if (!worker->wait(5000)) {
		worker->terminate();
		worker->wait();
		delete worker;
		return QStringLiteral("worker thread did not finish in time");
	}
	delete worker;

	// The queued finished() notification clears the worker's entry.
	QCoreApplication::processEvents();
	QCoreApplication::processEvents();

	if (workerFailed) {
		return workerError;
	}
	if (local.get() == nullptr || *local.get() != 11) {
		return QStringLiteral("main thread value changed after the worker thread exited");
	}

	local.clearAll();
	if (local.get() != nullptr) {
		return QStringLiteral("clearAll() did not clear the main thread value");
	}

	return QString();
}

QString SelfTest::checkTelnet() {
	TelnetProtocol telnet;

	if (telnet.name() != QByteArrayLiteral("Telnet")) {
		return QStringLiteral("name() is '%1', expected 'Telnet'")
			.arg(QString::fromLatin1(telnet.name()));
	}

	struct CommandCase {
		uchar code;
		const char *expected;
	};
	const CommandCase commandCases[] = {
		{ TELCMD_IAC, "IAC" },
		{ TELCMD_WILL, "WILL" },
		{ TELCMD_SB, "SB" },
		{ TELCMD_DO, "DO" },
		{ TELCMD_SE, "SE" },
	};
	for (const CommandCase &c : commandCases) {
		const std::string name = telnet.GetCommandName(c.code);
		if (name != c.expected) {
			return QStringLiteral("GetCommandName(%1) is '%2', expected '%3'")
				.arg(c.code).arg(QString::fromStdString(name)).arg(c.expected);
		}
	}

	struct OptionCase {
		uchar code;
		const char *expected;
	};
	const OptionCase optionCases[] = {
		{ TELOPT_NAWS, "NAWS" },
		{ TELOPT_SGA, "SUPPRESS GO AHEAD" },
		{ TELOPT_ECHO, "ECHO" },
		{ TELOPT_TTYPE, "TERMINAL TYPE" },
	};
	for (const OptionCase &c : optionCases) {
		const std::string name = telnet.GetOptionName(c.code);
		if (name != c.expected) {
			return QStringLiteral("GetOptionName(%1) is '%2', expected '%3'")
				.arg(c.code).arg(QString::fromStdString(name)).arg(c.expected);
		}
	}

	TelnetOptionVector &options = telnet.GetOptionVector();
	if (options.size() != TELOPT_INDEX_MAX) {
		return QStringLiteral("option vector has %1 entries, expected %2")
			.arg(static_cast<int>(options.size())).arg(TELOPT_INDEX_MAX);
	}
	if (options[TELOPT_INDEX_NAWS].nTelnetOption != TELOPT_NAWS
		|| options[TELOPT_INDEX_NAWS].eTelnetSide != TELNET_CLIENT) {
		return QStringLiteral("NAWS entry is not initialised correctly");
	}
	if (options[TELOPT_INDEX_ECHO].nTelnetOption != TELOPT_ECHO
		|| options[TELOPT_INDEX_ECHO].eTelnetSide != TELNET_SERVER) {
		return QStringLiteral("ECHO entry is not initialised correctly");
	}

	return QString();
}

QString SelfTest::checkRegex() {
	const QByteArray pattern = QByteArrayLiteral("([a-z]+)([0-9]+)");
	OnigRegex regex = nullptr;
	OnigErrorInfo errorInfo;

	int rc = onig_new(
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
		return QStringLiteral("onig_new() failed: %1")
			.arg(QString::fromLatin1(reinterpret_cast<const char *>(message)));
	}

	OnigRegion *region = onig_region_new();
	OnigIterator it;
	it.at = onig_default_charat;

	const QByteArray subject = QByteArrayLiteral("abc123");
	it.ptr = subject.constData();
	OnigPosition position = onig_search(
		&it, regex,
		0, subject.size(),
		0, subject.size(),
		region,
		ONIG_OPTION_NONE
	);

	QString failure;
	if (position != 0) {
		failure = QStringLiteral("onig_search() returned %1, expected match at 0")
			.arg(static_cast<qint64>(position));
	} else if (region->num_regs != 3) {
		failure = QStringLiteral("match has %1 groups, expected 3").arg(region->num_regs);
	} else if (region->beg[0] != 0 || region->end[0] != 6) {
		failure = QStringLiteral("full match is [%1,%2), expected [0,6)")
			.arg(region->beg[0]).arg(region->end[0]);
	} else if (region->beg[1] != 0 || region->end[1] != 3) {
		failure = QStringLiteral("group 1 is [%1,%2), expected [0,3)")
			.arg(region->beg[1]).arg(region->end[1]);
	} else if (region->beg[2] != 3 || region->end[2] != 6) {
		failure = QStringLiteral("group 2 is [%1,%2), expected [3,6)")
			.arg(region->beg[2]).arg(region->end[2]);
	}

	if (failure.isEmpty()) {
		const QByteArray noMatch = QByteArrayLiteral("zzz");
		it.ptr = noMatch.constData();
		OnigPosition mismatch = onig_search(
			&it, regex,
			0, noMatch.size(),
			0, noMatch.size(),
			region,
			ONIG_OPTION_NONE
		);
		if (mismatch != ONIG_MISMATCH) {
			failure = QStringLiteral("onig_search(\"zzz\") returned %1, expected ONIG_MISMATCH")
				.arg(static_cast<qint64>(mismatch));
		}
	}

	onig_region_free(region, 1);
	onig_free(regex);
	return failure;
}

QString SelfTest::checkLibssh() {
	if (!SshSession::ensureLibsshInitialized()) {
		return QStringLiteral("ssh_init() failed");
	}

	QString failure;
	const char *version = ssh_version(0);
	if (version == nullptr || std::strlen(version) == 0) {
		failure = QStringLiteral("ssh_version() returned an empty string");
	} else if (QRegularExpression(QStringLiteral("^[0-9]+\\.[0-9]+\\.[0-9]+"))
				   .match(QString::fromLatin1(version))
				   .hasMatch() == false) {
		// libssh 0.11.x returns "0.11.5/<crypto>/<zlib>", e.g. "0.11.5/mbedtls/zlib".
		failure = QStringLiteral("ssh_version() returned '%1'").arg(QString::fromLatin1(version));
	}

	ssh_session session = nullptr;
	if (failure.isEmpty()) {
		session = ssh_new();
		if (session == nullptr) {
			failure = QStringLiteral("ssh_new() returned null");
		}
	}

	if (failure.isEmpty()) {
		const char *host = "example.com";
		const char *user = "windaegis";
		unsigned int port = 2222;
		long timeout = 10;

		int setResult = ssh_options_set(session, SSH_OPTIONS_HOST, host);
		if (setResult == SSH_OK) setResult = ssh_options_set(session, SSH_OPTIONS_PORT, &port);
		if (setResult == SSH_OK) setResult = ssh_options_set(session, SSH_OPTIONS_USER, user);
		if (setResult == SSH_OK) setResult = ssh_options_set(session, SSH_OPTIONS_TIMEOUT, &timeout);
		if (setResult != SSH_OK) {
			failure = QStringLiteral("ssh_options_set() failed: %1")
				.arg(QString::fromLatin1(ssh_get_error(session)));
		}
	}

	if (failure.isEmpty()) {
		char *hostValue = nullptr;
		unsigned int portValue = 0;
		if (ssh_options_get(session, SSH_OPTIONS_HOST, &hostValue) != SSH_OK || hostValue == nullptr) {
			failure = QStringLiteral("ssh_options_get(HOST) failed");
		} else if (QString::fromLatin1(hostValue) != QStringLiteral("example.com")) {
			failure = QStringLiteral("HOST option round-tripped as '%1'")
				.arg(QString::fromLatin1(hostValue));
		}
		ssh_string_free_char(hostValue);

		if (failure.isEmpty() && ssh_options_get_port(session, &portValue) != SSH_OK) {
			failure = QStringLiteral("ssh_options_get_port() failed");
		} else if (failure.isEmpty() && portValue != 2222) {
			failure = QStringLiteral("PORT option round-tripped as %1, expected 2222").arg(portValue);
		}
	}

	if (session != nullptr) {
		ssh_free(session);
	}
	return failure;
}

QString SelfTest::checkConPty() {
	if (!ConPty::isAvailable()) {
		return QStringLiteral("ConPTY is not available on this Windows version");
	}

	ConPty pty;
	if (!pty.createProcess(QStringLiteral("cmd.exe"), QStringLiteral("/k"),
						   QString(), QStringList(), 24, 80)) {
		return QStringLiteral("createProcess() failed: %1").arg(pty.errorString());
	}

	QString asyncError;
	QObject::connect(&pty, &Pty::errorOccurred, &pty, [&pty, &asyncError]() {
		asyncError = pty.errorString();
	});

	const QByteArray commands = QByteArrayLiteral("@echo off\r\necho WINDAEGIS_CONPTY_OK\r\n");
	const qint64 written = pty.write(commands);
	const bool resized = pty.resizeWindow(30, 100);

	QByteArray output;
	QElapsedTimer timer;
	timer.start();
	while (timer.elapsed() < 10000) {
		QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
		output.append(pty.readAll());
		if (output.contains("WINDAEGIS_CONPTY_OK")) {
			break;
		}
		QThread::msleep(10);
	}

	const bool resizedBack = pty.resizeWindow(24, 80);

	if (written != commands.size()) {
		return QStringLiteral("write() returned %1, expected %2")
			.arg(written).arg(commands.size());
	}
	if (!resized) {
		return QStringLiteral("resizeWindow(30, 100) failed");
	}
	if (!resizedBack) {
		return QStringLiteral("resizeWindow(24, 80) failed");
	}
	if (!output.contains("WINDAEGIS_CONPTY_OK")) {
		// Show a short preview of what was received to make failures diagnosable.
		QString preview = QString::fromUtf8(output.left(200));
		preview.replace(QLatin1Char('\x1b'), QLatin1String("<ESC>"));
		preview.replace(QLatin1Char('\r'), QLatin1String("<CR>"));
		preview.replace(QLatin1Char('\n'), QLatin1String("<LF>"));
		return QStringLiteral("did not receive the marker within 10s (%1 bytes read%2): %3")
			.arg(output.size())
			.arg(asyncError.isEmpty() ? QString()
									  : QStringLiteral(", error: %1").arg(asyncError))
			.arg(preview);
	}

	return QString();
}

QString SelfTest::checkWidgets() {
	// --- ScrollBar: 64-bit range is mapped onto the 32-bit QScrollBar ---
	ScrollBar bar(Qt::Vertical);
	if (!bar.setRange(0, 5000000000LL)) {
		return QStringLiteral("ScrollBar::setRange(0, 5e9) failed");
	}
	if (bar.minimum() != 0 || bar.maximum() != 5000000000LL) {
		return QStringLiteral("ScrollBar range is [%1, %2], expected [0, 5000000000]")
			.arg(bar.minimum()).arg(bar.maximum());
	}
	if (static_cast<QScrollBar &>(bar).maximum() != INT_MAX) {
		return QStringLiteral("underlying QScrollBar maximum is %1, expected INT_MAX")
			.arg(static_cast<QScrollBar &>(bar).maximum());
	}
	if (!bar.setValue(2500000000LL) || bar.value() != 2500000000LL) {
		return QStringLiteral("setValue(2.5e9) did not stick (value is %1)").arg(bar.value());
	}
	if (!bar.setValue(6000000000LL) || bar.value() != 5000000000LL) {
		return QStringLiteral("setValue above maximum was not clamped (value is %1)")
			.arg(bar.value());
	}
	if (!bar.setValue(-100) || bar.value() != 0) {
		return QStringLiteral("setValue below minimum was not clamped (value is %1)")
			.arg(bar.value());
	}

	// --- Splitter: hide/show a pane ---
	Splitter splitter;
	splitter.addWidget(new QWidget);
	splitter.addWidget(new QWidget);
	splitter.addWidget(new QWidget);
	splitter.resize(300, 200);
	splitter.show();
	QCoreApplication::processEvents();
	QCoreApplication::processEvents();

	if (splitter.count() != 3) {
		return QStringLiteral("Splitter has %1 widgets, expected 3").arg(splitter.count());
	}
	if (!splitter.isIndexVisible(1)) {
		return QStringLiteral("middle pane is hidden right after show()");
	}
	splitter.hideIndex(1);
	QCoreApplication::processEvents();
	if (splitter.isIndexVisible(1)) {
		return QStringLiteral("hideIndex(1) did not hide the middle pane");
	}
	splitter.showIndex(1);
	QCoreApplication::processEvents();
	QCoreApplication::processEvents();
	if (!splitter.isIndexVisible(1)) {
		return QStringLiteral("showIndex(1) did not restore the middle pane");
	}
	splitter.hide();

	// --- PopupWidget: accepts a central widget with a layout ---
	QWidget host;
	host.resize(320, 200);
	PopupWidget popup(&host);
	QWidget *content = new QWidget;
	QVBoxLayout *layout = new QVBoxLayout(content);
	layout->addWidget(new QLabel(QStringLiteral("Popup content"), content));
	popup.setCentralWidget(content);

	if (content->parentWidget() != &popup) {
		return QStringLiteral("setCentralWidget() did not reparent the content widget");
	}
	if (popup.layout() == nullptr) {
		return QStringLiteral("PopupWidget has no layout after setCentralWidget()");
	}
	if (popup.layout()->count() != 1) {
		return QStringLiteral("PopupWidget layout has %1 items, expected 1")
			.arg(popup.layout()->count());
	}

	return QString();
}

QString SelfTest::checkTerminalEmulator() {
	TerminalEmulator emu(24, 80);
	if (emu.rows() != 24 || emu.columns() != 80) {
		return QStringLiteral("initial size is %1x%2, expected 24x80").arg(emu.rows()).arg(emu.columns());
	}

	// Plain text and cursor movement.
	emu.feed(QByteArrayLiteral("Hello"));
	if (!emu.screenText().contains(QStringLiteral("Hello"))) {
		return QStringLiteral("plain text was not rendered: %1").arg(emu.screenText().trimmed());
	}
	if (emu.cursorRow() != 0 || emu.cursorColumn() != 5) {
		return QStringLiteral("cursor after 'Hello' is (%1,%2), expected (0,5)")
			.arg(emu.cursorRow()).arg(emu.cursorColumn());
	}

	// SGR colors.
	emu.feed(QByteArrayLiteral("\x1b[31mR\x1b[0m"));
	const TerminalEmulator::Cell redCell = emu.lineAt(0).at(5);
	if (redCell.ch != U'R') {
		return QStringLiteral("expected 'R' at column 5, found U+%1").arg(QString::number(redCell.ch, 16));
	}
	if (!TerminalEmulator::isIndexedColor(redCell.fg) || TerminalEmulator::colorIndex(redCell.fg) != 1) {
		return QStringLiteral("expected indexed color 1 for SGR 31, got 0x%1").arg(redCell.fg, 8, 16, QLatin1Char('0'));
	}

	// Erase display and cursor home.
	emu.feed(QByteArrayLiteral("\x1b[2J\x1b[H"));
	if (!emu.screenText().trimmed().isEmpty()) {
		return QStringLiteral("ED 2 did not clear the screen: '%1'").arg(emu.screenText().trimmed());
	}

	// Cursor position report (DSR 6).
	QByteArray response;
	QObject::connect(&emu, &TerminalEmulator::response, [&response](const QByteArray &data) {
		response.append(data);
	});
	emu.feed(QByteArrayLiteral("Hi\x1b[6n"));
	if (response != QByteArrayLiteral("\x1b[1;3R")) {
		return QStringLiteral("DSR 6 response was '%1', expected ESC[1;3R")
			.arg(QString::fromLatin1(response).replace(QChar('\x1b'), QLatin1String("<ESC>")));
	}

	// OSC window title.
	emu.feed(QByteArrayLiteral("\x1b]0;WindAegis Title\x07"));
	if (emu.title() != QStringLiteral("WindAegis Title")) {
		return QStringLiteral("OSC title is '%1'").arg(emu.title());
	}

	// Wide (CJK) character occupies two cells.
	emu.feed(QByteArrayLiteral("\r\n"));
	emu.reset();
	const int before = emu.cursorColumn();
	emu.feed(QString::fromUtf8("\xE4\xB8\xAD")); // U+4E2D
	if (emu.cursorColumn() - before != 2) {
		return QStringLiteral("CJK character advanced the cursor by %1, expected 2")
			.arg(emu.cursorColumn() - before);
	}
	if (TerminalEmulator::charWidth(U'\x4E2D') != 2) {
		return QStringLiteral("charWidth(U+4E2D) != 2");
	}

	// DEC special graphics charset (G0).
	emu.reset();
	emu.feed(QByteArrayLiteral("\x1b(0q\x1b(B"));
	const QString decText = emu.lineText(emu.historySize());
	if (!decText.contains(QChar(0x2500))) {
		return QStringLiteral("DEC special graphics 'q' did not produce U+2500: '%1'").arg(decText.trimmed());
	}

	// Alternate screen buffer.
	emu.reset();
	emu.feed(QByteArrayLiteral("main"));
	emu.feed(QByteArrayLiteral("\x1b[?1049h"));
	if (!emu.alternativeScreen()) {
		return QStringLiteral("?1049h did not activate the alternate screen");
	}
	if (emu.historySize() != 0) {
		return QStringLiteral("historySize() should be 0 on the alternate screen, got %1").arg(emu.historySize());
	}
	emu.feed(QByteArrayLiteral("alt"));
	if (!emu.screenText().contains(QStringLiteral("alt"))) {
		return QStringLiteral("text was not written to the alternate screen");
	}
	emu.feed(QByteArrayLiteral("\x1b[?1049l"));
	if (emu.alternativeScreen()) {
		return QStringLiteral("?1049l did not leave the alternate screen");
	}
	if (!emu.screenText().contains(QStringLiteral("main"))) {
		return QStringLiteral("main screen content was not restored");
	}

	// Scrollback: write more lines than the screen can hold.
	emu.reset();
	for (int i = 0; i < 40; ++i) {
		emu.feed(QStringLiteral("line %1\r\n").arg(i));
	}
	if (emu.historySize() <= 0) {
		return QStringLiteral("scrolling 40 lines on a 24-row terminal produced no history");
	}
	if (!emu.fullText().contains(QStringLiteral("line 0"))) {
		return QStringLiteral("fullText() lost the first line after scrolling");
	}
	emu.clearScrollback();
	if (emu.historySize() != 0) {
		return QStringLiteral("clearScrollback() left %1 history lines").arg(emu.historySize());
	}

	// Scroll region: content scrolls only inside the region.
	emu.reset();
	for (int i = 0; i < 6; ++i) {
		emu.feed(QStringLiteral("row%1\r\n").arg(i));
	}
	emu.feed(QByteArrayLiteral("\x1b[2;4r\x1b[4;1H\n"));
	// Row 0 and row 5 are outside [2,4] (1-based), so they must be untouched.
	if (emu.lineText(emu.historySize() + 0).trimmed() != QStringLiteral("row0")) {
		return QStringLiteral("scroll region modified row 1: '%1'")
			.arg(emu.lineText(emu.historySize()).trimmed());
	}
	if (emu.lineText(emu.historySize() + 5).trimmed() != QStringLiteral("row5")) {
		return QStringLiteral("scroll region modified row 6: '%1'")
			.arg(emu.lineText(emu.historySize() + 5).trimmed());
	}
	emu.feed(QByteArrayLiteral("\x1b[r"));

	// Modes and resize.
	emu.feed(QByteArrayLiteral("\x1b[?1h\x1b[?2004h\x1b[?1000h\x1b[?25l"));
	if (!emu.applicationCursorKeys() || !emu.bracketedPaste() || emu.mouseReportingMode() != 1000 || emu.cursorVisible()) {
		return QStringLiteral("DEC private modes were not applied");
	}
	emu.resize(10, 40);
	if (emu.rows() != 10 || emu.columns() != 40) {
		return QStringLiteral("resize(10, 40) resulted in %1x%2").arg(emu.rows()).arg(emu.columns());
	}

	// UTF-8 replacement of invalid sequences must not crash or stall.
	emu.feed(QByteArray::fromRawData("\xff\xfe", 2));
	emu.feed(QByteArrayLiteral("ok"));
	if (!emu.screenText().contains(QStringLiteral("ok"))) {
		return QStringLiteral("emulator did not recover after invalid UTF-8");
	}

	return QString();
}

QString SelfTest::checkTerminalView() {
	TerminalView view;
	view.resize(800, 600);
	view.show();
	QCoreApplication::processEvents();

	QByteArray written;
	QObject::connect(&view, &TerminalView::dataWritten, [&written](const QByteArray &data) {
		written.append(data);
	});

	auto sendKey = [&view](int key, Qt::KeyboardModifiers modifiers, const QString &text) {
		QKeyEvent press(QEvent::KeyPress, key, modifiers, text);
		QApplication::sendEvent(&view, &press);
	};

	sendKey(Qt::Key_A, Qt::NoModifier, QStringLiteral("a"));
	sendKey(Qt::Key_Return, Qt::NoModifier, QStringLiteral("\r"));
	if (written != QByteArrayLiteral("a\r")) {
		return QStringLiteral("typed keys produced '%1', expected 'a\\r'").arg(QString::fromLatin1(written.toHex()));
	}

	written.clear();
	sendKey(Qt::Key_C, Qt::ControlModifier, QStringLiteral("\x03"));
	if (written != QByteArrayLiteral("\x03")) {
		return QStringLiteral("Ctrl+C produced '%1', expected 0x03").arg(QString::fromLatin1(written.toHex()));
	}

	written.clear();
	sendKey(Qt::Key_Up, Qt::NoModifier, QString());
	if (written != QByteArrayLiteral("\x1b[A")) {
		return QStringLiteral("Up arrow produced '%1', expected ESC[A").arg(QString::fromLatin1(written.toHex()));
	}

	written.clear();
	view.emulator()->feed(QByteArrayLiteral("\x1b[?1h"));
	sendKey(Qt::Key_Up, Qt::NoModifier, QString());
	if (written != QByteArrayLiteral("\x1bOA")) {
		return QStringLiteral("Up arrow in application mode produced '%1', expected ESCOA")
			.arg(QString::fromLatin1(written.toHex()));
	}
	view.emulator()->feed(QByteArrayLiteral("\x1b[?1l"));

	// Zoom limits.
	if (view.fontSize() != 10) {
		return QStringLiteral("default font size is %1, expected 10").arg(view.fontSize());
	}
	view.zoomIn();
	if (view.fontSize() != 11) {
		return QStringLiteral("zoomIn() gave %1").arg(view.fontSize());
	}
	view.zoomOut();
	view.zoomOut();
	if (view.fontSize() != 9) {
		return QStringLiteral("zoomOut() gave %1, expected 9").arg(view.fontSize());
	}
	view.resetZoom();
	if (view.fontSize() != 10) {
		return QStringLiteral("resetZoom() gave %1").arg(view.fontSize());
	}

	// Selection and size reporting.
	view.emulator()->feed(QByteArrayLiteral("hello world\r\nsecond line"));
	view.selectAll();
	if (!view.hasSelection()) {
		return QStringLiteral("selectAll() did not create a selection");
	}
	const QString selected = view.selectedText();
	if (!selected.contains(QStringLiteral("hello world"))) {
		return QStringLiteral("selectedText() = '%1'").arg(selected);
	}
	view.clearSelection();
	if (view.hasSelection()) {
		return QStringLiteral("clearSelection() did not clear the selection");
	}

	// Clearing scrollback and resetting.
	for (int i = 0; i < 40; ++i) {
		view.emulator()->feed(QStringLiteral("scroll %1\r\n").arg(i));
	}
	if (view.emulator()->historySize() <= 0) {
		return QStringLiteral("expected scrollback history");
	}
	view.clearScrollback();
	if (view.emulator()->historySize() != 0) {
		return QStringLiteral("clearScrollback() left history");
	}
	view.resetTerminal();
	if (view.emulator()->cursorRow() != 0 || view.emulator()->cursorColumn() != 0
		|| !view.emulator()->screenText().trimmed().isEmpty()) {
		return QStringLiteral("resetTerminal() did not reset the emulator state");
	}

	// Find / search.
	view.clearScrollback();
	view.resetTerminal();
	view.emulator()->feed(QByteArrayLiteral("alpha needle beta\r\nno match here\r\nNEEDLE upper\r\nneedle needle end"));
	view.setSearchQuery(QStringLiteral("needle"), false);
	if (view.searchMatchCount() != 4) {
		return QStringLiteral("case-insensitive search found %1 matches, expected 4").arg(view.searchMatchCount());
	}
	if (view.currentSearchMatch() != 0) {
		return QStringLiteral("initial search match is %1, expected 0").arg(view.currentSearchMatch());
	}
	if (view.searchMatchAt(0).line != 0 || view.searchMatchAt(0).startColumn != 6
		|| view.searchMatchAt(0).endColumn != 11) {
		return QStringLiteral("first match at line %1 columns %2..%3, expected line 0 columns 6..11")
			.arg(view.searchMatchAt(0).line)
			.arg(view.searchMatchAt(0).startColumn)
			.arg(view.searchMatchAt(0).endColumn);
	}
	view.findNext();
	if (view.currentSearchMatch() != 1)
		return QStringLiteral("findNext() gave %1, expected 1").arg(view.currentSearchMatch());
	view.findNext();
	if (view.currentSearchMatch() != 2)
		return QStringLiteral("findNext() gave %1, expected 2").arg(view.currentSearchMatch());
	view.findPrevious();
	if (view.currentSearchMatch() != 1)
		return QStringLiteral("findPrevious() gave %1, expected 1").arg(view.currentSearchMatch());
	view.findPrevious();
	if (view.currentSearchMatch() != 0)
		return QStringLiteral("findPrevious() gave %1, expected 0").arg(view.currentSearchMatch());
	view.findPrevious();
	if (view.currentSearchMatch() != 3)
		return QStringLiteral("findPrevious() wrap gave %1, expected 3").arg(view.currentSearchMatch());
	view.findNext();
	if (view.currentSearchMatch() != 0)
		return QStringLiteral("findNext() wrap gave %1, expected 0").arg(view.currentSearchMatch());
	QCoreApplication::processEvents();

	view.setSearchQuery(QStringLiteral("needle"), true);
	if (view.searchMatchCount() != 3) {
		return QStringLiteral("case-sensitive search found %1 matches, expected 3").arg(view.searchMatchCount());
	}
	view.setSearchQuery(QStringLiteral("NEEDLE"), true);
	if (view.searchMatchCount() != 1) {
		return QStringLiteral("case-sensitive upper search found %1 matches, expected 1").arg(view.searchMatchCount());
	}
	view.setSearchQuery(QStringLiteral("not-there"), false);
	if (view.searchMatchCount() != 0 || view.currentSearchMatch() != -1) {
		return QStringLiteral("unmatched search gave count %1 index %2")
			.arg(view.searchMatchCount())
			.arg(view.currentSearchMatch());
	}
	view.findNext();
	if (view.currentSearchMatch() != -1)
		return QStringLiteral("findNext() with no matches changed index to %1").arg(view.currentSearchMatch());
	view.clearSearch();
	if (!view.searchQuery().isEmpty() || view.searchMatchCount() != 0 || view.currentSearchMatch() != -1) {
		return QStringLiteral("clearSearch() left search state behind");
	}

	// Searching in scrollback and scrolling the current match into view.
	view.resetTerminal();
	view.clearScrollback();
	for (int i = 0; i < 40; ++i)
		view.emulator()->feed(QStringLiteral("history %1 needle\r\n").arg(i));
	const int historySize = view.emulator()->historySize();
	if (historySize <= 0)
		return QStringLiteral("expected scrollback history before searching");
	view.setSearchQuery(QStringLiteral("needle"), true);
	if (view.searchMatchCount() != 40) {
		return QStringLiteral("history search found %1 matches, expected 40").arg(view.searchMatchCount());
	}
	QScrollBar *scrollBar = view.findChild<QScrollBar *>();
	if (!scrollBar)
		return QStringLiteral("terminal view has no scroll bar");
	bool sawHistoryMatch = false;
	for (int i = 0; i < view.searchMatchCount(); ++i) {
		view.findNext();
		const int matchLine = view.searchMatchAt(view.currentSearchMatch()).line;
		if (matchLine < historySize) {
			sawHistoryMatch = true;
			if (scrollBar->value() <= 0) {
				return QStringLiteral("scrolling to history match on line %1 left scroll bar at %2")
					.arg(matchLine)
					.arg(scrollBar->value());
			}
			const int firstVisible = historySize - scrollBar->value();
			const int rows = view.emulator()->rows();
			if (matchLine < firstVisible || matchLine >= firstVisible + rows) {
				return QStringLiteral("history match line %1 is outside visible range %2..%3")
					.arg(matchLine)
					.arg(firstVisible)
					.arg(firstVisible + rows - 1);
			}
			break;
		}
	}
	if (!sawHistoryMatch)
		return QStringLiteral("findNext() never selected a scrollback match");
	view.clearSearch();
	view.findNext();
	if (view.currentSearchMatch() != -1)
		return QStringLiteral("findNext() after clearSearch() changed index");

	view.hide();
	return QString();
}

QString SelfTest::checkConnectionStore() {
	QTemporaryDir dir;
	if (!dir.isValid()) {
		return QStringLiteral("could not create a temporary directory");
	}

	ConnectionStore store;
	const QString path = dir.filePath(QStringLiteral("connections.json"));
	store.setFilePath(path);

	QString error;
	if (!store.load(&error)) {
		return QStringLiteral("load() of a new store failed: %1").arg(error);
	}
	if (store.profiles().isEmpty()) {
		return QStringLiteral("new store was seeded with no profiles");
	}
	const int seeded = store.profiles().size();

	ConnectionProfile added;
	added.name = QStringLiteral("Test SSH");
	added.protocol = ConnectionProtocol::Ssh;
	added.host = QStringLiteral("example.com");
	added.port = 2222;
	added.username = QStringLiteral("alice");
	added.sshAuth = SshAuth::PrivateKey;
	added.privateKeyPath = QStringLiteral("C:/keys/id_ed25519");
	const int index = store.add(added);
	if (index != seeded) {
		return QStringLiteral("add() returned %1, expected %2").arg(index).arg(seeded);
	}
	if (!store.save(&error)) {
		return QStringLiteral("save() failed: %1").arg(error);
	}

	ConnectionStore reloaded;
	reloaded.setFilePath(path);
	if (!reloaded.load(&error)) {
		return QStringLiteral("reload failed: %1").arg(error);
	}
	if (reloaded.profiles().size() != seeded + 1) {
		return QStringLiteral("reloaded %1 profiles, expected %2")
			.arg(reloaded.profiles().size()).arg(seeded + 1);
	}
	ConnectionProfile saved = reloaded.profiles().at(index);
	if (saved.name != added.name || saved.protocol != ConnectionProtocol::Ssh || saved.host != added.host
		|| saved.port != 2222 || saved.username != added.username
		|| saved.sshAuth != SshAuth::PrivateKey || saved.privateKeyPath != added.privateKeyPath) {
		return QStringLiteral("reloaded profile does not match the saved one");
	}
	if (saved.id.isEmpty() || saved.endpointText() != QStringLiteral("alice@example.com:2222")) {
		return QStringLiteral("unexpected profile id/endpoint: id='%1' endpoint='%2'")
			.arg(saved.id, saved.endpointText());
	}

	saved.name = QStringLiteral("Renamed");
	if (!reloaded.update(saved)) {
		return QStringLiteral("update() returned false");
	}
	if (!reloaded.save(&error)) {
		return QStringLiteral("save() after update failed: %1").arg(error);
	}
	ConnectionStore reloaded2;
	reloaded2.setFilePath(path);
	if (!reloaded2.load(&error)) {
		return QStringLiteral("second reload failed: %1").arg(error);
	}
	if (reloaded2.profile(saved.id).name != QStringLiteral("Renamed")) {
		return QStringLiteral("updated name was not persisted");
	}

	if (!reloaded2.remove(saved.id)) {
		return QStringLiteral("remove() returned false");
	}
	if (reloaded2.indexOf(saved.id) != -1) {
		return QStringLiteral("removed profile is still present");
	}
	if (!reloaded2.save(&error)) {
		return QStringLiteral("save() after remove failed: %1").arg(error);
	}

	// Corrupt file handling: load() reports failure and falls back to defaults.
	ConnectionStore corrupt;
	const QString badPath = dir.filePath(QStringLiteral("corrupt.json"));
	corrupt.setFilePath(badPath);
	{
		QFile file(badPath);
		if (!file.open(QIODevice::WriteOnly)) {
			return QStringLiteral("cannot write corrupt file");
		}
		file.write("{ not json");
	}
	QString corruptError;
	if (corrupt.load(&corruptError)) {
		return QStringLiteral("load() of a corrupt file returned true");
	}
	if (corruptError.isEmpty()) {
		return QStringLiteral("load() of a corrupt file did not report an error");
	}
	if (corrupt.profiles().isEmpty()) {
		return QStringLiteral("corrupt store has no fallback profiles");
	}

	return QString();
}

QString SelfTest::checkLocalSession() {
	if (!ConPty::isAvailable()) {
		return QStringLiteral("ConPTY is not available on this Windows version");
	}

	// Failure path: empty command fails synchronously.
	{
		LocalSession::Options bad;
		bad.command.clear();
		LocalSession badSession(bad);
		bool badFinished = false;
		QObject::connect(&badSession, &TerminalSession::finished, [&badFinished]() {
			badFinished = true;
		});
		badSession.start();
		if (badSession.state() != TerminalSession::Failed) {
			return QStringLiteral("empty command should fail, state is %1").arg(int(badSession.state()));
		}
		if (!badFinished) {
			return QStringLiteral("Failed session did not emit finished()");
		}
	}

	LocalSession::Options options;
	options.command = QStringLiteral("cmd.exe");
	options.arguments = QStringLiteral("/k");
	options.rows = 24;
	options.columns = 80;

	LocalSession session(options);
	TerminalEmulator emulator(24, 80);
	QByteArray raw;
	QObject::connect(&session, &TerminalSession::output, [&emulator, &raw](const QByteArray &data) {
		raw.append(data);
		emulator.feed(data);
	});
	bool finished = false;
	TerminalSession::State finalState = TerminalSession::Idle;
	QString finalDetail;
	QObject::connect(&session, &TerminalSession::stateChanged,
					 [&](TerminalSession::State state, const QString &detail) {
						 if (state == TerminalSession::Closed || state == TerminalSession::Failed) {
							 finalState = state;
							 finalDetail = detail;
						 }
					 });
	QObject::connect(&session, &TerminalSession::finished, [&finished]() {
		finished = true;
	});

	session.start();
	if (!waitUntil([&]() { return session.isConnected() || session.isFinished(); }, 10000)) {
		return QStringLiteral("LocalSession did not connect within 10s");
	}
	if (!session.isConnected()) {
		return QStringLiteral("LocalSession failed to start: %1").arg(session.stateDetail());
	}

	// Build the marker from two pieces so the echoed command line does not
	// already contain the full marker text.
	session.write(QByteArrayLiteral("set A=WINDAEGIS_LOCAL\r\n"));
	session.write(QByteArrayLiteral("set B=_OK\r\n"));
	session.write(QByteArrayLiteral("echo %A%%B%\r\n"));

	const bool sawMarker = waitUntil([&]() {
		return emulator.fullText().contains(QStringLiteral("WINDAEGIS_LOCAL_OK"));
	}, 10000);
	if (!sawMarker) {
		QString preview = QString::fromUtf8(raw.left(400));
		preview.replace(QLatin1Char('\x1b'), QLatin1String("<ESC>"));
		preview.replace(QLatin1Char('\r'), QLatin1String("<CR>"));
		preview.replace(QLatin1Char('\n'), QLatin1String("<LF>"));
		session.stop();
		return QStringLiteral("marker not seen within 10s (%1 bytes): %2").arg(raw.size()).arg(preview);
	}

	session.resize(30, 100);
	if (!waitUntil([&]() { return !session.isConnected() || session.state() == TerminalSession::Connected; }, 500)) {
		session.stop();
		return QStringLiteral("session did not survive resize");
	}

	session.stop();
	if (!waitUntil([&]() { return finished; }, 5000)) {
		return QStringLiteral("stop() did not emit finished() within 5s");
	}
	if (finalState != TerminalSession::Closed || !session.isFinished()) {
		return QStringLiteral("after stop(): state=%1 detail='%2'").arg(int(session.state())).arg(finalDetail);
	}

	return QString();
}

QString SelfTest::checkTelnetSession() {
	QTcpServer server;
	if (!server.listen(QHostAddress::LocalHost, 0)) {
		return QStringLiteral("could not listen on localhost: %1").arg(server.errorString());
	}

	QTcpSocket *peer = nullptr;
	QByteArray received;
	QObject::connect(&server, &QTcpServer::newConnection, [&]() {
		peer = server.nextPendingConnection();
		QObject::connect(peer, &QTcpSocket::readyRead, [&]() {
			received.append(peer->readAll());
		});
	});

	TelnetSession::Options options;
	options.host = QStringLiteral("127.0.0.1");
	options.port = server.serverPort();
	options.termType = QStringLiteral("xterm-256color");
	options.rows = 24;
	options.columns = 80;

	TelnetSession session(options);
	QByteArray output;
	QStringList negotiation;
	bool finished = false;
	QObject::connect(&session, &TerminalSession::output, [&output](const QByteArray &data) {
		output.append(data);
	});
	QObject::connect(&session, &TelnetSession::negotiationEvent, [&negotiation](const QString &event) {
		negotiation.append(event);
	});
	QObject::connect(&session, &TerminalSession::finished, [&finished]() {
		finished = true;
	});

	session.start();
	if (!waitUntil([&]() { return session.isConnected() || session.isFinished(); }, 5000)) {
		return QStringLiteral("TelnetSession did not connect within 5s");
	}
	if (!session.isConnected()) {
		return QStringLiteral("TelnetSession failed to connect: %1").arg(session.stateDetail());
	}
	if (!waitUntil([&]() { return peer != nullptr; }, 2000)) {
		return QStringLiteral("server did not accept the connection");
	}

	// The client announces WILL TTYPE/NAWS/SGA on connect.
	const QByteArray willTtype = QByteArrayLiteral("\xff\xfb\x18");
	const QByteArray willNaws = QByteArrayLiteral("\xff\xfb\x1f");
	const QByteArray willSga = QByteArrayLiteral("\xff\xfb\x03");
	if (!waitUntil([&]() {
			return received.contains(willTtype) && received.contains(willNaws) && received.contains(willSga);
		}, 3000)) {
		return QStringLiteral("client did not send WILL TTYPE/NAWS/SGA: %1").arg(QString::fromLatin1(received.toHex()));
	}

	// Server side: DO NAWS, DO TTYPE, WILL ECHO, SB TTYPE SEND, and plain data
	// containing an escaped 0xFF (IAC IAC).
	const QByteArray doNaws = QByteArrayLiteral("\xff\xfd\x1f");
	const QByteArray doTtype = QByteArrayLiteral("\xff\xfd\x18");
	const QByteArray willEcho = QByteArrayLiteral("\xff\xfb\x01");
	const QByteArray sbTtypeSend = QByteArrayLiteral("\xff\xfa\x18\x01\xff\xf0");
	const QByteArray serverData = QByteArrayLiteral("hello \xff\xff world\r\n");
	peer->write(doNaws);
	peer->write(doTtype);
	peer->write(willEcho);
	peer->write(sbTtypeSend);
	peer->write(serverData);
	peer->flush();

	const QByteArray sbNaws80x24 = QByteArrayLiteral("\xff\xfa\x1f\x00\x50\x00\x18\xff\xf0");
	const QByteArray sbTtypeIs = QByteArrayLiteral("\xff\xfa\x18\x00xterm-256color\xff\xf0");
	const QByteArray doEcho = QByteArrayLiteral("\xff\xfd\x01");
	if (!waitUntil([&]() {
			return received.contains(sbNaws80x24) && received.contains(sbTtypeIs) && received.contains(doEcho);
		}, 3000)) {
		return QStringLiteral("missing negotiation reply (NAWS/TTYPE/ECHO): %1").arg(QString::fromLatin1(received.toHex()));
	}
	if (!waitUntil([&]() { return output == QByteArrayLiteral("hello \xff world\r\n"); }, 3000)) {
		return QStringLiteral("data output was '%1', expected 'hello \\xff world\\r\\n'")
			.arg(QString::fromLatin1(output.toHex()));
	}

	// Resize must produce a new NAWS subnegotiation (100 columns, 30 rows).
	received.clear();
	session.resize(30, 100);
	const QByteArray sbNaws100x30 = QByteArrayLiteral("\xff\xfa\x1f\x00\x64\x00\x1e\xff\xf0");
	if (!waitUntil([&]() { return received.contains(sbNaws100x30); }, 3000)) {
		return QStringLiteral("resize did not send NAWS 100x30: %1").arg(QString::fromLatin1(received.toHex()));
	}

	// Outbound data: CR LF stays CR LF (NVT) and IAC is doubled.
	received.clear();
	session.write(QByteArrayLiteral("ls\r"));
	if (!waitUntil([&]() { return received.contains(QByteArrayLiteral("ls\r\n")); }, 3000)) {
		return QStringLiteral("write(\"ls\\r\") did not send \"ls\\r\\n\": %1")
			.arg(QString::fromLatin1(received.toHex()));
	}
	received.clear();
	session.write(QByteArrayLiteral("\xff"));
	if (!waitUntil([&]() { return received.contains(QByteArrayLiteral("\xff\xff")); }, 3000)) {
		return QStringLiteral("write(0xFF) did not escape to IAC IAC: %1")
			.arg(QString::fromLatin1(received.toHex()));
	}

	// Remote close must finish the session.
	session.stop();
	if (!waitUntil([&]() { return finished; }, 3000)) {
		return QStringLiteral("stop() did not emit finished()");
	}
	if (session.state() != TerminalSession::Closed) {
		return QStringLiteral("state after stop() is %1, expected Closed").arg(int(session.state()));
	}

	// Remote-initiated close.
	TelnetSession session2(options);
	bool finished2 = false;
	QObject::connect(&session2, &TerminalSession::finished, [&finished2]() {
		finished2 = true;
	});
	session2.start();
	if (!waitUntil([&]() { return session2.isConnected() || session2.isFinished(); }, 5000)) {
		return QStringLiteral("second TelnetSession did not connect");
	}
	if (!session2.isConnected()) {
		return QStringLiteral("second TelnetSession failed: %1").arg(session2.stateDetail());
	}
	if (peer != nullptr) {
		peer->disconnectFromHost();
	}
	if (!waitUntil([&]() { return finished2 && session2.state() == TerminalSession::Closed; }, 5000)) {
		return QStringLiteral("remote close did not finish the session (state=%1)").arg(int(session2.state()));
	}

	return QString();
}

namespace {

QByteArray readWholeFile(const QString &path) {
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly)) {
		return QByteArray();
	}
	return file.readAll();
}

} // namespace

QString SelfTest::checkLogging() {
	const Log::Options saved = Log::currentOptions();
	QTemporaryDir dir;
	if (!dir.isValid()) {
		return QStringLiteral("cannot create temporary directory for logging test");
	}

	QString error;
	auto run = [&dir]() -> QString {
		Log::Level parsed = Log::Info;
		if (!Log::parseLevel(QStringLiteral("debug"), &parsed) || parsed != Log::Debug) {
			return QStringLiteral("parseLevel(\"debug\") failed");
		}
		if (!Log::parseLevel(QStringLiteral("WARN"), &parsed) || parsed != Log::Warning) {
			return QStringLiteral("parseLevel(\"WARN\") failed");
		}
		if (!Log::parseLevel(QStringLiteral("off"), &parsed) || parsed != Log::Off) {
			return QStringLiteral("parseLevel(\"off\") failed");
		}
		if (Log::parseLevel(QStringLiteral("bogus"), &parsed)) {
			return QStringLiteral("parseLevel accepted an invalid level");
		}
		if (Log::levelName(Log::Warning) != QStringLiteral("warning")
			|| Log::levelTag(Log::Warning) != QStringLiteral("WARN")) {
			return QStringLiteral("levelName/levelTag mismatch");
		}
		if (!Log::defaultLogFilePath().endsWith(QStringLiteral("windaegis.log"))) {
			return QStringLiteral("unexpected default log file path: %1").arg(Log::defaultLogFilePath());
		}

		Log::Options options;
		options.filePath = dir.filePath(QStringLiteral("basic.log"));
		options.level = Log::Info;
		options.console = false;
		options.maxFileSizeBytes = 1024 * 1024;
		options.maxBackups = 2;
		if (!Log::init(options)) {
			return QStringLiteral("Log::init failed for a writable path");
		}
		if (Log::currentFilePath() != options.filePath) {
			return QStringLiteral("currentFilePath mismatch: %1").arg(Log::currentFilePath());
		}
		qInfo(lcApp()) << "hello-logging";
		qDebug(lcApp()) << "debug-must-be-filtered";
		Log::flush();
		QByteArray data = readWholeFile(options.filePath);
		if (!data.contains("hello-logging")) {
			return QStringLiteral("info message missing from log file");
		}
		if (!data.contains("[INFO]") || !data.contains("windaegis.app")) {
			return QStringLiteral("log line format missing level/category");
		}
		if (data.contains("debug-must-be-filtered")) {
			return QStringLiteral("debug message was written at info level");
		}

		options.level = Log::Debug;
		if (!Log::init(options)) {
			return QStringLiteral("Log::init failed for debug level");
		}
		qDebug(lcApp()) << "debug-visible";
		Log::flush();
		data = readWholeFile(options.filePath);
		if (!data.contains("debug-visible")) {
			return QStringLiteral("debug message missing at debug level");
		}

		options.level = Log::Off;
		if (!Log::init(options)) {
			return QStringLiteral("Log::init failed for off level");
		}
		qWarning(lcApp()) << "must-not-appear";
		Log::flush();
		if (Log::currentLevel() != Log::Off) {
			return QStringLiteral("currentLevel() did not report Off");
		}
		if (readWholeFile(options.filePath).contains("must-not-appear")) {
			return QStringLiteral("messages were written while logging was Off");
		}

		// Rotation: 40 lines of ~110 bytes with a 400-byte cap and 2 backups.
		options.filePath = dir.filePath(QStringLiteral("rotate.log"));
		options.level = Log::Info;
		options.maxFileSizeBytes = 400;
		options.maxBackups = 2;
		if (!Log::init(options)) {
			return QStringLiteral("Log::init failed for rotation test");
		}
		const QString padding(40, QLatin1Char('x'));
		for (int i = 0; i < 40; ++i) {
			qInfo(lcApp()).noquote()
				<< QStringLiteral("rotation line %1 %2").arg(i).arg(padding);
		}
		Log::flush();
		const QString base = options.filePath;
		if (!QFile::exists(base) || !QFile::exists(base + QStringLiteral(".1"))
			|| !QFile::exists(base + QStringLiteral(".2"))) {
			return QStringLiteral("rotation did not produce the expected backup files");
		}
		if (QFile::exists(base + QStringLiteral(".3"))) {
			return QStringLiteral("rotation kept more backups than maxBackups");
		}
		const qint64 size = QFileInfo(base).size();
		if (size <= 0 || size > options.maxFileSizeBytes) {
			return QStringLiteral("unexpected active log size after rotation: %1").arg(size);
		}

		// A path whose parent is an existing file must fail cleanly.
		const QString blocker = dir.filePath(QStringLiteral("blocker"));
		QFile blockFile(blocker);
		if (!blockFile.open(QIODevice::WriteOnly)) {
			return QStringLiteral("cannot create blocker file");
		}
		blockFile.write("x");
		blockFile.close();
		Log::Options bad;
		bad.filePath = blocker + QStringLiteral("/nested/bad.log");
		bad.console = false;
		if (Log::init(bad)) {
			return QStringLiteral("Log::init should fail when the log directory cannot be created");
		}
		if (!Log::currentFilePath().isEmpty()) {
			return QStringLiteral("currentFilePath() should be empty after a failed open");
		}

		Log::shutdown();
		if (!Log::currentFilePath().isEmpty()) {
			return QStringLiteral("currentFilePath() should be empty after shutdown");
		}
		return QString();
	};
	error = run();
	Log::init(saved);
	return error;
}

QString SelfTest::checkPerformanceMonitor() {
	const Log::Options saved = Log::currentOptions();
	QTemporaryDir dir;
	if (!dir.isValid()) {
		return QStringLiteral("cannot create temporary directory for performance test");
	}

	QString error;
	auto run = [&dir]() -> QString {
		Log::Options options;
		options.filePath = dir.filePath(QStringLiteral("perf.log"));
		options.level = Log::Info;
		options.console = false;
		if (!Log::init(options)) {
			return QStringLiteral("Log::init failed for performance test");
		}
		if (Perf::uptimeMs() < 0) {
			return QStringLiteral("uptimeMs() returned a negative value");
		}
#ifdef Q_OS_WIN
		const double rss = Perf::processMemoryMb();
		const double peakRss = Perf::peakProcessMemoryMb();
		if (rss <= 0.0) {
			return QStringLiteral("processMemoryMb() returned %1").arg(rss);
		}
		if (peakRss + 0.01 < rss) {
			return QStringLiteral("peakProcessMemoryMb() (%1) is below current (%2)").arg(peakRss).arg(rss);
		}
#endif
		Perf::takeIntervalSnapshot();

		Perf::recordFeed(1234, 5000000LL);
		Perf::recordFeed(10, 999999LL);
		Perf::recordPaint(3000000LL);
		Perf::recordSearch(7000000LL, 4);
		Perf::Snapshot s = Perf::takeIntervalSnapshot();
		if (s.feeds != 2 || s.feedBytes != 1244) {
			return QStringLiteral("feed counters mismatch: feeds=%1 bytes=%2").arg(s.feeds).arg(s.feedBytes);
		}
		if (s.feedTotalNs != 5999999LL || s.feedMaxNs != 5000000LL) {
			return QStringLiteral("feed timing mismatch: total=%1 max=%2").arg(s.feedTotalNs).arg(s.feedMaxNs);
		}
		if (s.paints != 1 || s.paintTotalNs != 3000000LL || s.paintMaxNs != 3000000LL) {
			return QStringLiteral("paint timing mismatch");
		}
		if (s.searches != 1 || s.searchTotalNs != 7000000LL || s.searchMaxNs != 7000000LL) {
			return QStringLiteral("search timing mismatch");
		}
		if (s.slowOps != 0) {
			return QStringLiteral("unexpected slowOps=%1 for fast operations").arg(s.slowOps);
		}
		Perf::Snapshot empty = Perf::takeIntervalSnapshot();
		if (empty.feeds != 0 || empty.paints != 0 || empty.searches != 0
			|| empty.slowOps != 0 || empty.feedBytes != 0) {
			return QStringLiteral("takeIntervalSnapshot() did not reset counters");
		}

		Perf::recordFeed(4096, 60LL * 1000000LL);
		Perf::recordPaint(55LL * 1000000LL);
		Perf::recordSearch(120LL * 1000000LL, 2);
		Perf::recordSlowOp();
		Perf::Snapshot slow = Perf::takeIntervalSnapshot();
		if (slow.slowOps != 4) {
			return QStringLiteral("slowOps mismatch: %1 (expected 4)").arg(slow.slowOps);
		}

		QStringList heartbeats;
		PerformanceMonitor monitor([]() { return QStringLiteral("terminalTabs=1"); });
		if (monitor.isRunning()) {
			return QStringLiteral("new PerformanceMonitor should not be running");
		}
		QObject::connect(&monitor, &PerformanceMonitor::heartbeat, &monitor,
						 [&heartbeats](const QString &summary) { heartbeats.append(summary); });
		monitor.start(150, 30);
		if (!monitor.isRunning()) {
			return QStringLiteral("PerformanceMonitor::start did not mark it running");
		}
		if (!waitUntil([&]() { return heartbeats.size() >= 2; }, 3000)) {
			return QStringLiteral("PerformanceMonitor produced %1 heartbeat(s), expected at least 2")
				.arg(heartbeats.size());
		}
		monitor.stop();
		if (monitor.isRunning()) {
			return QStringLiteral("PerformanceMonitor still running after stop()");
		}
		if (heartbeats.size() < 3 || !heartbeats.last().startsWith(QStringLiteral("shutdown summary"))) {
			return QStringLiteral("missing shutdown summary heartbeat");
		}
		if (!heartbeats.first().startsWith(QStringLiteral("heartbeat #"))
			|| !heartbeats.first().contains(QStringLiteral("sessions=terminalTabs=1"))) {
			return QStringLiteral("unexpected heartbeat format: %1").arg(heartbeats.first());
		}
		Log::flush();
		const QByteArray log = readWholeFile(options.filePath);
		if (!log.contains("slow terminal feed") || !log.contains("slow terminal paint")
			|| !log.contains("slow terminal search")) {
			return QStringLiteral("slow operation warnings missing from log");
		}
		if (!log.contains("performance monitor started")
			|| !log.contains("performance monitor stopped")) {
			return QStringLiteral("monitor lifecycle lines missing from log");
		}
		if (!log.contains("windaegis.perf")) {
			return QStringLiteral("performance category missing from log");
		}
		return QString();
	};
	error = run();
	Log::init(saved);
	return error;
}

QString SelfTest::checkSessionOptions() {
	// Invalid SSH options must fail synchronously before any worker/thread is
	// created, so no network traffic can leak out of a misconfigured session.
	// Validation paths must work in either UI language, so accept either the
	// Simplified Chinese text (default) or the English source text.
	auto containsEither = [](const QString &text, const QString &zh, const QString &en) {
		return text.contains(zh) || text.contains(en);
	};

	auto checkSshFailure = [&containsEither](const SshSession::Options &options, const QString &expectedZh,
											 const QString &expectedEn, const QString &label) -> QString {
		SshSession session(options);
		bool finished = false;
		QObject::connect(&session, &TerminalSession::finished, [&finished]() { finished = true; });
		session.start();
		if (session.state() != TerminalSession::Failed) {
			return QStringLiteral("%1: expected Failed state, got %2").arg(label).arg(int(session.state()));
		}
		if (!containsEither(session.stateDetail(), expectedZh, expectedEn)) {
			return QStringLiteral("%1: stateDetail '%2' contains neither '%3' nor '%4'")
				.arg(label, session.stateDetail(), expectedZh, expectedEn);
		}
		if (!finished) {
			return QStringLiteral("%1: finished() was not emitted").arg(label);
		}
		if (!session.isFinished()) {
			return QStringLiteral("%1: isFinished() is false after Failed state").arg(label);
		}
		return QString();
	};

	auto checkSftpFailure = [&containsEither](const SftpTransfer::Options &options, const QString &expectedZh,
											  const QString &expectedEn, const QString &label) -> QString {
		SftpTransfer transfer(options);
		bool finished = false;
		QObject::connect(&transfer, &SftpTransfer::finished,
						 [&finished](const QString &, bool, quint64) { finished = true; });
		transfer.start();
		if (transfer.state() != SftpTransfer::Failed) {
			return QStringLiteral("%1: expected Failed state, got %2").arg(label).arg(int(transfer.state()));
		}
		if (!containsEither(transfer.stateDetail(), expectedZh, expectedEn)) {
			return QStringLiteral("%1: stateDetail '%2' contains neither '%3' nor '%4'")
				.arg(label, transfer.stateDetail(), expectedZh, expectedEn);
		}
		if (!finished) {
			return QStringLiteral("%1: finished() was not emitted").arg(label);
		}
		if (!transfer.isFinished()) {
			return QStringLiteral("%1: isFinished() is false after Failed state").arg(label);
		}
		if (transfer.transferred() != 0) {
			return QStringLiteral("%1: transferred() should be 0, got %2").arg(label).arg(transfer.transferred());
		}
		return QString();
	};

	SshSession::Options ssh;
	ssh.host = QStringLiteral("example.invalid");
	ssh.port = 0;
	ssh.user = QStringLiteral("probe");
	QString error = checkSshFailure(ssh, QStringLiteral("端口无效: 0"),
									QStringLiteral("Invalid port: 0"), QStringLiteral("ssh port=0"));
	if (!error.isEmpty()) {
		return error;
	}

	ssh.port = 22;
	ssh.connectTimeoutSeconds = -1;
	error = checkSshFailure(ssh, QStringLiteral("连接超时无效: -1 秒"),
							QStringLiteral("Invalid connect timeout: -1"), QStringLiteral("ssh timeout=-1"));
	if (!error.isEmpty()) {
		return error;
	}

	ssh.connectTimeoutSeconds = 10;
	ssh.host.clear();
	error = checkSshFailure(ssh, QStringLiteral("未配置主机。"), QStringLiteral("No host configured."),
							QStringLiteral("ssh host empty"));
	if (!error.isEmpty()) {
		return error;
	}

	SftpTransfer::Options sftp;
	sftp.host = QStringLiteral("example.invalid");
	sftp.port = 0;
	sftp.user = QStringLiteral("probe");
	sftp.localPath = QStringLiteral("local.txt");
	sftp.remotePath = QStringLiteral("/remote.txt");
	error = checkSftpFailure(sftp, QStringLiteral("端口无效: 0"),
							 QStringLiteral("Invalid port: 0"), QStringLiteral("sftp port=0"));
	if (!error.isEmpty()) {
		return error;
	}

	sftp.port = 22;
	sftp.connectTimeoutSeconds = -5;
	error = checkSftpFailure(sftp, QStringLiteral("连接超时无效: -5 秒"),
							 QStringLiteral("Invalid connect timeout: -5"), QStringLiteral("sftp timeout=-5"));
	if (!error.isEmpty()) {
		return error;
	}

	sftp.connectTimeoutSeconds = 10;
	sftp.localPath.clear();
	error = checkSftpFailure(sftp, QStringLiteral("未配置本地文件路径。"),
							 QStringLiteral("No local file path configured."),
							 QStringLiteral("sftp localPath empty"));
	if (!error.isEmpty()) {
		return error;
	}

	sftp.localPath = QStringLiteral("local.txt");
	sftp.remotePath.clear();
	error = checkSftpFailure(sftp, QStringLiteral("未配置远程路径。"), QStringLiteral("No remote path configured."),
							 QStringLiteral("sftp remotePath empty"));
	return error;
}

QString SelfTest::checkTheme() {
	Theme parsed = Theme::Light;
	if (!ThemeSupport::parse(QStringLiteral("dark"), &parsed) || parsed != Theme::Dark)
		return QStringLiteral("parse('dark') did not select Dark");
	if (!ThemeSupport::parse(QStringLiteral(" LIGHT "), &parsed) || parsed != Theme::Light)
		return QStringLiteral("parse(' LIGHT ') did not select Light");
	if (ThemeSupport::parse(QStringLiteral("solarized"), &parsed))
		return QStringLiteral("parse accepted an unknown theme");
	if (ThemeSupport::name(Theme::Dark) != QLatin1String("dark"))
		return QStringLiteral("name(Dark) is not 'dark'");
	if (ThemeSupport::toggled(Theme::Dark) != Theme::Light || ThemeSupport::toggled(Theme::Light) != Theme::Dark)
		return QStringLiteral("toggled() is not an involution");

	// Fusion must be available: ThemeSupport::apply relies on it.
	QApplication *app = qobject_cast<QApplication *>(QCoreApplication::instance());
	if (!app)
		return QStringLiteral("no QApplication instance");
	if (!QStyleFactory::keys().contains(QStringLiteral("Fusion"), Qt::CaseInsensitive))
		return QStringLiteral("Fusion style is not available");

	const Theme original = ThemeSupport::current(app);
	for (const Theme theme : { Theme::Dark, Theme::Light }) {
		ThemeSupport::apply(app, theme);
		if (ThemeSupport::current(app) != theme)
			return QStringLiteral("current() does not report the applied theme '%1'").arg(ThemeSupport::name(theme));
		const QPalette pal = app->palette();
		const int windowValue = pal.color(QPalette::Window).lightness();
		const int textValue = pal.color(QPalette::WindowText).lightness();
		if (theme == Theme::Dark) {
			if (windowValue > 80)
				return QStringLiteral("dark Window colour is too light (lightness=%1)").arg(windowValue);
			if (textValue < 150)
				return QStringLiteral("dark WindowText colour is too dark (lightness=%1)").arg(textValue);
			if (app->styleSheet().isEmpty())
				return QStringLiteral("dark style sheet is empty");
			const int baseValue = pal.color(QPalette::Base).lightness();
			if (baseValue > 80)
				return QStringLiteral("dark Base colour is too light (lightness=%1)").arg(baseValue);
		} else {
			if (windowValue < 150)
				return QStringLiteral("light Window colour is too dark (lightness=%1)").arg(windowValue);
			if (!app->styleSheet().isEmpty())
				return QStringLiteral("light style sheet should be empty");
		}
		// With a style sheet active Qt wraps the Fusion style in a private
		// style-sheet proxy, so accept the proxy name as well.
		const QByteArray styleClass = app->style()->metaObject()->className();
		if (!styleClass.contains("Fusion") && styleClass != "QStyleSheetStyle") {
			return QStringLiteral("style '%1' is neither Fusion nor its style-sheet proxy")
				.arg(QString::fromLatin1(styleClass));
		}
	}
	// Restore the theme that was active before the test ran.
	ThemeSupport::apply(app, original);
	return QString();
}

QString SelfTest::checkLocalization() {
	// Simplified Chinese must be the default UI language.
	if (LocalizationSupport::defaultLanguage() != Language::Zh)
		return QStringLiteral("defaultLanguage() is not Zh");
	if (LocalizationSupport::name(Language::Zh) != QLatin1String("zh"))
		return QStringLiteral("name(Zh) is not 'zh'");
	if (LocalizationSupport::name(Language::En) != QLatin1String("en"))
		return QStringLiteral("name(En) is not 'en'");

	Language parsed = Language::En;
	for (const QString &text : { QStringLiteral("zh"), QStringLiteral("ZH_cn"), QStringLiteral("zh-hans"),
								 QStringLiteral("chinese"), QStringLiteral("简体中文") }) {
		parsed = Language::En;
		if (!LocalizationSupport::parse(text, &parsed) || parsed != Language::Zh)
			return QStringLiteral("parse('%1') did not select Zh").arg(text);
	}
	for (const QString &text : { QStringLiteral("en"), QStringLiteral("english"), QStringLiteral("en_US") }) {
		parsed = Language::Zh;
		if (!LocalizationSupport::parse(text, &parsed) || parsed != Language::En)
			return QStringLiteral("parse('%1') did not select En").arg(text);
	}
	if (LocalizationSupport::parse(QStringLiteral("klingon"), &parsed))
		return QStringLiteral("parse accepted an unknown language");

	QApplication *app = qobject_cast<QApplication *>(QCoreApplication::instance());
	if (!app)
		return QStringLiteral("no QApplication instance");
	const Language original = LocalizationSupport::current(app);

	// Simplified Chinese: menus, dialogs, Qt standard buttons and terminal UI
	// must translate through the embedded translator.
	LocalizationSupport::apply(app, Language::Zh);
	if (LocalizationSupport::current(app) != Language::Zh)
		return QStringLiteral("current() does not report the applied language 'zh'");
	const struct {
		const char *context;
		const char *source;
		const QString expected;
	} zhCases[] = {
		{ "MainWindow", "Connect", QStringLiteral("连接") },
		{ "MainWindow", "Dark Theme", QStringLiteral("深色主题") },
		{ "MainWindow", "&View", QStringLiteral("视图") },
		{ "MainWindow", "Find…", QStringLiteral("查找…") },
		{ "MainWindow", "New Connection…", QStringLiteral("新建连接…") },
		{ "MainWindow", "Edit…", QStringLiteral("编辑…") },
		{ "SftpTransfer", "Cancelling…", QStringLiteral("正在取消…") },
		{ "ConnectionDialog", "Select Private Key", QStringLiteral("选择私钥") },
		{ "QPlatformTheme", "Cancel", QStringLiteral("取消") },
		{ "TerminalTab", "No results", QStringLiteral("无结果") },
		{ "SftpTransfer", "No local file path configured.", QStringLiteral("未配置本地文件路径。") },
		{ "SshSession", "Invalid port: 0 (expected 1-65535).", QStringLiteral("端口无效: 0 (应为 1-65535)。") },
	};
	for (const auto &c : zhCases) {
		const QString actual = QCoreApplication::translate(c.context, c.source);
		if (actual != c.expected)
			return QStringLiteral("zh translate(%1, '%2') = '%3', expected '%4'")
				.arg(QString::fromLatin1(c.context), QString::fromLatin1(c.source), actual, c.expected);
	}
	const QString status = QCoreApplication::translate("MainWindow", "Ln %1, Col %2").arg(3).arg(7);
	if (!status.contains(QStringLiteral("行")) || !status.contains(QStringLiteral("列")))
		return QStringLiteral("zh status 'Ln/Col' not translated: '%1'").arg(status);

	ConnectionDialog dialog;
	if (dialog.windowTitle() != QStringLiteral("连接"))
		return QStringLiteral("ConnectionDialog title is '%1', expected '连接'").arg(dialog.windowTitle());
	ConnectionProfile newProfile;
	newProfile.id.clear();
	dialog.setProfile(newProfile, true);
	if (dialog.windowTitle() != QStringLiteral("新建连接"))
		return QStringLiteral("new ConnectionDialog title is '%1', expected '新建连接'").arg(dialog.windowTitle());

	// English still selectable: translation falls back to the source text.
	LocalizationSupport::apply(app, Language::En);
	if (LocalizationSupport::current(app) != Language::En)
		return QStringLiteral("current() does not report the applied language 'en'");
	if (QCoreApplication::translate("MainWindow", "Connect") != QLatin1String("Connect"))
		return QStringLiteral("en translate('Connect') is not the source text");
	if (QCoreApplication::translate("QPlatformTheme", "Cancel") != QLatin1String("Cancel"))
		return QStringLiteral("en translate('Cancel') is not the source text");
	ConnectionDialog englishDialog;
	if (englishDialog.windowTitle() != QStringLiteral("Connection"))
		return QStringLiteral("en ConnectionDialog title should stay 'Connection', got '%1'").arg(englishDialog.windowTitle());

	// Restore the language that was active before the test ran.
	LocalizationSupport::apply(app, original);
	return QString();
}

int SelfTest::runSshProbe(QTextStream *out) {
	const QString host = qEnvironmentVariable("WT_PROBE_HOST", QStringLiteral("127.0.0.1"));
	const int portValue = qEnvironmentVariableIntValue("WT_PROBE_PORT");
	const quint16 port = portValue > 0 ? static_cast<quint16>(portValue) : quint16(22);
	const QString user = qEnvironmentVariable("WT_PROBE_USER");
	const QString password = qEnvironmentVariable("WT_PROBE_PASSWORD");
	const QString keyPath = qEnvironmentVariable("WT_PROBE_KEY");
	const QString passphrase = qEnvironmentVariable("WT_PROBE_PASSPHRASE");
	const QString marker = qEnvironmentVariable("WT_PROBE_MARKER", QStringLiteral("WINDAEGIS_SSH_PROBE_OK"));
	const QString command = qEnvironmentVariable(
		"WT_PROBE_COMMAND", QStringLiteral("printf 'WINDAEGIS_SSH_PROBE_OK\\n'"));
	const bool expectFail = !qEnvironmentVariable("WT_PROBE_EXPECT_FAIL").isEmpty();

	QTemporaryDir tempDir;
	QString knownHosts = qEnvironmentVariable("WT_PROBE_KNOWNHOSTS");
	if (knownHosts.isEmpty()) {
		knownHosts = tempDir.isValid() ? tempDir.filePath(QStringLiteral("known_hosts"))
									   : QDir(QDir::tempPath()).filePath(QStringLiteral("windaegis_probe_known_hosts"));
	}
	// Start from a clean known_hosts file unless the caller supplied one.
	if (qEnvironmentVariable("WT_PROBE_KNOWNHOSTS").isEmpty()) {
		QFile::remove(knownHosts);
	}

	SshSession::Options options;
	options.host = host;
	options.port = port;
	options.user = user;
	if (!keyPath.isEmpty()) {
		options.authMethod = SshSession::Options::PrivateKey;
		options.privateKeyPath = keyPath;
		options.passphrase = passphrase;
	} else {
		options.authMethod = SshSession::Options::Password;
		options.password = password;
	}
	options.knownHostsPath = knownHosts;
	options.hostKeyPolicy = SshSession::Options::AcceptUnknown;
	options.rows = 24;
	options.columns = 80;

	// Optional test knobs (defaults are unchanged from the production options).
	const QString keepaliveEnv = qEnvironmentVariable("WT_PROBE_KEEPALIVE_MS");
	if (!keepaliveEnv.isEmpty()) {
		options.keepaliveIntervalMs = keepaliveEnv.toInt();
	}
	const QString reconnectEnv = qEnvironmentVariable("WT_PROBE_AUTO_RECONNECT").toLower();
	if (!reconnectEnv.isEmpty()) {
		options.autoReconnect = !(reconnectEnv == QLatin1String("0")
								  || reconnectEnv == QLatin1String("false")
								  || reconnectEnv == QLatin1String("no"));
	}
	const int reconnectDelay = qEnvironmentVariableIntValue("WT_PROBE_RECONNECT_DELAY_MS");
	if (reconnectDelay > 0) {
		options.reconnectInitialDelayMs = reconnectDelay;
		const int reconnectMax = qEnvironmentVariableIntValue("WT_PROBE_RECONNECT_MAX_DELAY_MS");
		options.reconnectMaxDelayMs = reconnectMax > 0 ? reconnectMax : options.reconnectMaxDelayMs;
	}
	const int connectTimeout = qEnvironmentVariableIntValue("WT_PROBE_CONNECT_TIMEOUT_S");
	if (connectTimeout > 0) {
		options.connectTimeoutSeconds = connectTimeout;
	}

	*out << "SSH probe: " << user << '@' << host << ':' << port
		 << (keyPath.isEmpty() ? QStringLiteral(" (password)") : QStringLiteral(" (private key)"))
		 << (expectFail ? QStringLiteral(" [expect failure]") : QString()) << '\n';
	out->flush();

	SshSession session(options);
	TerminalEmulator emulator(24, 80);
	QByteArray raw;
	QObject::connect(&session, &TerminalSession::output, [&emulator, &raw](const QByteArray &data) {
		if (raw.size() < 1024 * 1024)
			raw.append(data);
		emulator.feed(data);
	});
	QObject::connect(&session, &TerminalSession::stateChanged,
					 [out](TerminalSession::State state, const QString &detail) {
						 *out << "[state] " << int(state) << ' ' << detail << '\n';
						 out->flush();
					 });
	QObject::connect(&session, &SshSession::statusMessage, [out](const QString &message) {
		*out << "[status] " << message << '\n';
		out->flush();
	});
	QObject::connect(&session, &SshSession::hostKeyPrompt,
					 [&session](int status, const QString &fingerprint, const QString &keyType,
								const QString &promptHost, quint16 promptPort, bool) {
						 Q_UNUSED(status);
						 Q_UNUSED(fingerprint);
						 Q_UNUSED(keyType);
						 Q_UNUSED(promptHost);
						 Q_UNUSED(promptPort);
						 session.answerHostKey(true, false);
					 });
	bool finished = false;
	QObject::connect(&session, &TerminalSession::finished, [&finished]() {
		finished = true;
	});

	auto dumpScreen = [out, &emulator, &raw]() {
		*out << "---- terminal screen ----\n" << emulator.screenText() << "\n-------------------------\n";
		if (!emulator.fullText().contains(QStringLiteral("WINDAEGIS_SSH_PROBE_OK"))) {
			QString preview = QString::fromUtf8(raw.left(400));
			preview.replace(QLatin1Char('\x1b'), QLatin1String("<ESC>"));
			preview.replace(QLatin1Char('\r'), QLatin1String("<CR>"));
			preview.replace(QLatin1Char('\n'), QLatin1String("<LF>"));
			*out << "raw preview: " << preview << '\n';
		}
		out->flush();
	};

	session.start();

	if (expectFail) {
		const bool ended = waitUntil([&]() { return session.isFinished(); }, 30000);
		const bool failed = ended && session.state() == TerminalSession::Failed;
		*out << (failed ? "SSH PROBE RESULT: OK (failed as expected)"
						: "SSH PROBE RESULT: UNEXPECTED")
			 << " state=" << int(session.state()) << " detail='" << session.stateDetail() << "'\n";
		out->flush();
		return failed ? 0 : 1;
	}

	const bool connected = waitUntil([&]() { return session.isConnected() || session.isFinished(); }, 30000);
	if (!session.isConnected()) {
		*out << "SSH PROBE RESULT: FAILED TO CONNECT state=" << int(session.state())
			 << " detail='" << session.stateDetail() << "'\n";
		dumpScreen();
		if (!finished && session.state() != TerminalSession::Idle) {
			session.stop();
			waitUntil([&]() { return finished; }, 5000);
		}
		return 1;
	}

	session.write(command.toUtf8() + '\n');
	const bool sawMarker = waitUntil([&]() {
		return emulator.fullText().contains(marker) || session.isFinished();
	}, 20000);
	bool ok = sawMarker && emulator.fullText().contains(marker);

	// Optional idle dwell: keeps the session open (without sending input) to
	// exercise keepalives and dead-peer detection/reconnect.
	const int idleMs = qEnvironmentVariableIntValue("WT_PROBE_IDLE_MS");
	const bool expectIdleEnd = qEnvironmentVariableIntValue("WT_PROBE_EXPECT_END_DURING_IDLE") == 1;
	if (expectIdleEnd && !ok && session.isFinished() && session.state() == TerminalSession::Failed) {
		// The dead peer never answered the first command; the session detected
		// the timeout and failed as expected.
		ok = true;
		*out << "session failed as expected: state=" << int(session.state())
			 << " detail='" << session.stateDetail() << "'\n";
	}
	if (idleMs > 0 && !session.isFinished()) {
		*out << "idling for " << idleMs << " ms\n";
		out->flush();
		waitUntil([&]() { return session.isFinished(); }, idleMs, 20);
		if (session.isFinished()) {
			*out << "session ended during idle: state=" << int(session.state())
				 << " detail='" << session.stateDetail() << "'\n";
			if (expectIdleEnd) {
				ok = session.state() == TerminalSession::Failed;
			}
		} else {
			// After the idle interval (keepalives/reconnects), send the command
			// again to confirm the session is still usable. Compare against the
			// count seen before the idle so a reconnect that dropped the first
			// command's reply does not fail the probe.
			const int beforeCount = emulator.fullText().count(marker);
			session.write(command.toUtf8() + '\n');
			const bool sawAgain = waitUntil([&]() {
				return emulator.fullText().count(marker) > beforeCount || session.isFinished();
			}, 20000);
			const int afterCount = emulator.fullText().count(marker);
			ok = sawAgain && afterCount > beforeCount;
			*out << "post-idle marker count=" << afterCount << " (before=" << beforeCount << ")"
				 << " state=" << int(session.state())
				 << " detail='" << session.stateDetail() << "'\n";
		}
	}

	*out << (ok ? "SSH PROBE RESULT: OK\n" : "SSH PROBE RESULT: NO MARKER\n");
	dumpScreen();

	if (!finished) {
		session.stop();
		waitUntil([&]() { return finished; }, 12000);
	}
	*out << "final state=" << int(session.state()) << " detail='" << session.stateDetail() << "'\n";
	out->flush();
	return ok ? 0 : 1;
}

int SelfTest::runSftpProbe(QTextStream *out) {
	const QString host = qEnvironmentVariable("WT_PROBE_HOST", QStringLiteral("127.0.0.1"));
	const int portValue = qEnvironmentVariableIntValue("WT_PROBE_PORT");
	const quint16 port = portValue > 0 ? static_cast<quint16>(portValue) : quint16(22);
	const QString user = qEnvironmentVariable("WT_PROBE_USER");
	const QString password = qEnvironmentVariable("WT_PROBE_PASSWORD");
	const QString keyPath = qEnvironmentVariable("WT_PROBE_KEY");
	const QString passphrase = qEnvironmentVariable("WT_PROBE_PASSPHRASE");
	const QString mode = qEnvironmentVariable("WT_PROBE_SFTP_MODE", QStringLiteral("upload")).trimmed().toLower();
	const bool upload = mode != QLatin1String("download");
	const QString localPath = qEnvironmentVariable("WT_PROBE_SFTP_LOCAL");
	const QString remotePath = qEnvironmentVariable("WT_PROBE_SFTP_REMOTE");
	const QString resumeEnv = qEnvironmentVariable("WT_PROBE_SFTP_RESUME").trimmed().toLower();
	const bool resume = !resumeEnv.isEmpty() && resumeEnv != QLatin1String("0")
	                    && resumeEnv != QLatin1String("false") && resumeEnv != QLatin1String("no");
	const int cancelAfterMs = qEnvironmentVariableIntValue("WT_PROBE_SFTP_CANCEL_AFTER_MS");
	const int connectTimeout = qEnvironmentVariableIntValue("WT_PROBE_CONNECT_TIMEOUT_S");

	QTemporaryDir tempDir;
	QString knownHosts = qEnvironmentVariable("WT_PROBE_KNOWNHOSTS");
	if (knownHosts.isEmpty()) {
		knownHosts = tempDir.isValid() ? tempDir.filePath(QStringLiteral("known_hosts"))
		                               : QDir(QDir::tempPath()).filePath(QStringLiteral("windaegis_sftp_probe_known_hosts"));
		QFile::remove(knownHosts);
	}

	SftpTransfer::Options options;
	options.host = host;
	options.port = port;
	options.user = user;
	if (!keyPath.isEmpty()) {
		options.authMethod = SftpTransfer::Options::PrivateKey;
		options.privateKeyPath = keyPath;
		options.passphrase = passphrase;
	} else {
		options.authMethod = SftpTransfer::Options::Password;
		options.password = password;
	}
	options.knownHostsPath = knownHosts;
	options.hostKeyPolicy = SftpTransfer::Options::AcceptUnknown;
	options.localPath = localPath;
	options.remotePath = remotePath;
	options.upload = upload;
	options.resume = resume;
	if (connectTimeout > 0) {
		options.connectTimeoutSeconds = connectTimeout;
	}

	*out << "SFTP probe: " << (upload ? QStringLiteral("upload") : QStringLiteral("download"))
	     << ' ' << localPath << " <-> " << remotePath << " on " << user << '@' << host << ':' << port
	     << (keyPath.isEmpty() ? QStringLiteral(" (password)") : QStringLiteral(" (private key)"))
	     << (resume ? QStringLiteral(" [resume]") : QString())
	     << (cancelAfterMs > 0 ? QStringLiteral(" [cancel after %1 ms]").arg(cancelAfterMs) : QString())
	     << '\n';
	out->flush();

	SftpTransfer transfer(options);
	bool finished = false;
	bool sawHostKeyPrompt = false;
	qint64 lastDone = 0;
	qint64 lastTotal = 0;
	QObject::connect(&transfer, &SftpTransfer::stateChanged,
	                 [out](SftpTransfer::State state, const QString &detail) {
		                 *out << "[state] " << int(state) << ' ' << detail << '\n';
		                 out->flush();
	                 });
	QObject::connect(&transfer, &SftpTransfer::statusMessage, [out](const QString &message) {
		*out << "[status] " << message << '\n';
		out->flush();
	});
	QObject::connect(&transfer, &SftpTransfer::progress,
	                 [out, &lastDone, &lastTotal](quint64 done, quint64 total, qint64 bytesPerSec) {
		                 lastDone = static_cast<qint64>(done);
		                 lastTotal = static_cast<qint64>(total);
		                 *out << "[progress] " << done << '/' << total << " rate=" << bytesPerSec << " B/s\n";
		                 out->flush();
	                 });
	QObject::connect(&transfer, &SftpTransfer::hostKeyPrompt,
	                 [&transfer, &sawHostKeyPrompt](int, const QString &, const QString &,
	                                                const QString &, quint16, bool) {
		                 sawHostKeyPrompt = true;
		                 transfer.answerHostKey(true, false);
	                 });
	QObject::connect(&transfer, &SftpTransfer::finished,
	                 [out, &finished](const QString &detail, bool success, quint64 transferred) {
		                 *out << "[finished] success=" << (success ? 1 : 0) << " transferred=" << transferred
		                      << " detail='" << detail << "'\n";
		                 out->flush();
		                 finished = true;
	                 });

	transfer.start();

	// Host-key prompts are normally answered by hostKeyPolicy=AcceptUnknown; if a
	// prompt still appears, answer it through the slot while waiting.
	if (cancelAfterMs > 0) {
		QTimer::singleShot(cancelAfterMs, &transfer, [&transfer]() {
			transfer.cancel();
		});
	}

	const int waitMs = cancelAfterMs > 0 ? 30000 : 180000;
	const bool ended = waitUntil([&]() { return finished; }, waitMs);
	if (!ended) {
		*out << "SFTP PROBE RESULT: TIMEOUT (no finished signal)\n";
		out->flush();
		transfer.cancel();
		waitUntil([&]() { return finished; }, 12000);
		*out << "final state=" << int(transfer.state()) << " detail='" << transfer.stateDetail()
		     << "' transferred=" << transfer.transferred() << '\n';
		out->flush();
		return 1;
	}

	const SftpTransfer::State finalState = transfer.state();
	const bool cancelledExpected = cancelAfterMs > 0;
	const bool ok = cancelledExpected ? (finalState == SftpTransfer::Cancelled)
	                                  : (finalState == SftpTransfer::Finished);
	*out << "final state=" << int(finalState) << " detail='" << transfer.stateDetail()
	     << "' transferred=" << transfer.transferred()
	     << (sawHostKeyPrompt ? " (host key prompt)" : "") << '\n';
	*out << (ok ? "SFTP PROBE RESULT: OK\n" : "SFTP PROBE RESULT: FAILED\n");
	out->flush();
	return ok ? 0 : 1;
}

