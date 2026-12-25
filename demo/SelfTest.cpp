#include "SelfTest.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QLabel>
#include <QRegularExpression>
#include <QScrollBar>
#include <QTextStream>
#include <QThread>
#include <QVBoxLayout>
#include <QWidget>

#include <climits>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <utility>

#include <libssh/libssh.h>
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

	const QByteArray derived = Cryptographic::pbkdf2(QByteArrayLiteral("windterm-password"), salt);
	if (derived.size() != 48) {
		return QStringLiteral("pbkdf2() returned %1 bytes, expected 48").arg(derived.size());
	}

	const QByteArray plain = QString::fromUtf8("WindTerm self-test \xE4\xBD\xA0\xE5\xA5\xBD").toUtf8();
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
	if (ssh_init() != SSH_OK) {
		return QStringLiteral("ssh_init() failed");
	}

	QString failure;
	const char *version = ssh_version(0);
	if (version == nullptr || std::strlen(version) == 0) {
		failure = QStringLiteral("ssh_version() returned an empty string");
	} else if (QRegularExpression(QStringLiteral("^[0-9]+\\.[0-9]+\\.[0-9]+"))
				   .match(QString::fromLatin1(version))
				   .hasMatch() == false) {
		// libssh 0.9.x returns "0.9.5/<crypto>/<zlib>", e.g. "0.9.5/mbedtls/zlib".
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
		const char *user = "windterm";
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
	ssh_finalize();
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

	const QByteArray commands = QByteArrayLiteral("@echo off\r\necho WINDTERM_CONPTY_OK\r\n");
	const qint64 written = pty.write(commands);
	const bool resized = pty.resizeWindow(30, 100);

	QByteArray output;
	QElapsedTimer timer;
	timer.start();
	while (timer.elapsed() < 10000) {
		QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
		output.append(pty.readAll());
		if (output.contains("WINDTERM_CONPTY_OK")) {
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
	if (!output.contains("WINDTERM_CONPTY_OK")) {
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
