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
};

#endif // SELFTEST_H
