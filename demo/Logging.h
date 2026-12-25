#pragma once

#include <QLoggingCategory>
#include <QString>

namespace Log {

enum Level {
	Debug = 0,
	Info = 1,
	Warning = 2,
	Critical = 3,
	Fatal = 4,
	Off = 5
};

struct Options {
	QString filePath;          // Empty disables file output.
	Level level = Info;
	bool console = true;
	qint64 maxFileSizeBytes = 5 * 1024 * 1024;
	int maxBackups = 3;

	Options();
};

// Starts the shared process clock if it has not started yet.
void markProcessStart();
// Milliseconds since the process clock started (monotonic).
qint64 uptimeMs();

QString defaultLogFilePath();
QString levelName(Level level);
QString levelTag(Level level);
bool parseLevel(const QString &name, Level *level);

// Installs the Qt message handler. Returns false when a requested log file
// could not be opened; console output (if enabled) remains available.
bool init(const Options &options);
void shutdown();
void flush();

Level currentLevel();
bool consoleEnabled();
QString currentFilePath();
Options currentOptions();

} // namespace Log

Q_DECLARE_LOGGING_CATEGORY(lcApp)
Q_DECLARE_LOGGING_CATEGORY(lcSession)
Q_DECLARE_LOGGING_CATEGORY(lcUi)
Q_DECLARE_LOGGING_CATEGORY(lcTerm)
Q_DECLARE_LOGGING_CATEGORY(lcPerf)
