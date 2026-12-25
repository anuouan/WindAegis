#pragma once

#include <QString>

namespace CrashHandler {

// Installs a process-wide unhandled exception filter that writes a minidump
// into dumpDirectory and appends a crash summary to logPath (when non-empty).
// No-op on platforms other than Windows.
void install(const QString &dumpDirectory, const QString &logPath);

// Default directory for crash dumps (per-user application data).
QString defaultDumpDirectory();

} // namespace CrashHandler
