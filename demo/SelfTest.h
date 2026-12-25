#ifndef SELFTEST_H
#define SELFTEST_H

#include <QString>

class QTextStream;

// Each check returns an empty string on success, or a human readable
// description of the failure.
class SelfTest {
public:
	static int runAll(QTextStream *out);

	static QString checkCryptographic();
	static QString checkCircularBuffer();
	static QString checkMemoryPointer();
	static QString checkScopeGuard();
	static QString checkThreadLocal();
	static QString checkTelnet();
	static QString checkRegex();
	static QString checkLibssh();
	static QString checkConPty();
	static QString checkWidgets();
	static QString checkTerminalEmulator();
	static QString checkTerminalView();
	static QString checkLocalSession();
	static QString checkTelnetSession();
	static QString checkConnectionStore();
	static QString checkLogging();
	static QString checkPerformanceMonitor();

	// Connects to an SSH server described by WT_PROBE_* environment variables,
	// runs a probe command through SshSession + TerminalEmulator and prints the
	// screen.  Returns 0 on success.
	static int runSshProbe(QTextStream *out);
};

#endif // SELFTEST_H
