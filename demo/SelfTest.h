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
	static QString checkSessionOptions();
	static QString checkTheme();
	static QString checkLocalization();

	// Connects to an SSH server described by WT_PROBE_* environment variables,
	// runs a probe command through SshSession + TerminalEmulator and prints the
	// screen.  Returns 0 on success.
	static int runSshProbe(QTextStream *out);

	// Uploads or downloads a single file over SFTP using WT_PROBE_SFTP_* and
	// WT_PROBE_* environment variables and prints the result. Returns 0 on success.
	static int runSftpProbe(QTextStream *out);
};

#endif // SELFTEST_H
