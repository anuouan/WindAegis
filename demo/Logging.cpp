#include "Logging.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QMutexLocker>
#include <QStandardPaths>
#include <QThread>

#include <cstdio>

Q_LOGGING_CATEGORY(lcApp, "windaegis.app")
Q_LOGGING_CATEGORY(lcSession, "windaegis.session")
Q_LOGGING_CATEGORY(lcUi, "windaegis.ui")
Q_LOGGING_CATEGORY(lcTerm, "windaegis.term")
Q_LOGGING_CATEGORY(lcPerf, "windaegis.perf")

namespace {

struct ProcessClock {
	QElapsedTimer timer;
	ProcessClock() { timer.start(); }
};

ProcessClock &processClock()
{
	static ProcessClock clock;
	return clock;
}

struct State {
	QMutex mutex;
	bool initialized = false;
	Log::Options options;
	QFile file;
	qint64 written = 0;
	bool fileOpen = false;
	QString fileError;
};

State &state()
{
	static State s;
	return s;
}

Log::Level levelForType(QtMsgType type)
{
	switch (type) {
	case QtDebugMsg:
		return Log::Debug;
	case QtInfoMsg:
		return Log::Info;
	case QtWarningMsg:
		return Log::Warning;
	case QtCriticalMsg:
		return Log::Critical;
	case QtFatalMsg:
		return Log::Fatal;
	}
	return Log::Info;
}

QString formatUptime(qint64 ms)
{
	if (ms < 0)
		ms = 0;
	return QStringLiteral("+%1.%2s")
		.arg(ms / 1000)
		.arg(ms % 1000, 3, 10, QLatin1Char('0'));
}

// Caller holds State::mutex. Renames base -> .1, .1 -> .2, ... and drops the
// oldest backup beyond maxBackups, then reopens an empty active file.
void rotateLocked(State &s)
{
	if (s.file.isOpen())
		s.file.close();
	s.fileOpen = false;
	s.written = 0;
	const QString base = s.options.filePath;
	if (s.options.maxBackups <= 0) {
		s.file.setFileName(base);
		if (!s.file.open(QIODevice::WriteOnly | QIODevice::Truncate))
			s.fileError = s.file.errorString();
		else
			s.fileOpen = true;
		return;
	}
	const QString oldest = base + QStringLiteral(".%1").arg(s.options.maxBackups);
	QFile::remove(oldest);
	for (int i = s.options.maxBackups - 1; i >= 1; --i) {
		const QString from = base + QStringLiteral(".%1").arg(i);
		const QString to = base + QStringLiteral(".%1").arg(i + 1);
		if (QFile::exists(from)) {
			QFile::remove(to);
			QFile::rename(from, to);
		}
	}
	if (QFile::exists(base)) {
		const QString first = base + QStringLiteral(".1");
		QFile::remove(first);
		QFile::rename(base, first);
	}
	s.file.setFileName(base);
	if (!s.file.open(QIODevice::WriteOnly | QIODevice::Truncate))
		s.fileError = s.file.errorString();
	else
		s.fileOpen = true;
}

void messageHandler(QtMsgType type, const QMessageLogContext &context, const QString &message)
{
	thread_local bool inHandler = false;
	if (inHandler)
		return;
	inHandler = true;

	const Log::Level level = levelForType(type);
	State &s = state();
	QMutexLocker locker(&s.mutex);
	if (!s.initialized || s.options.level == Log::Off || level < s.options.level) {
		inHandler = false;
		return;
	}

	const QString category = (context.category && *context.category)
		? QString::fromLatin1(context.category)
		: QStringLiteral("default");
	const QString line = QStringLiteral("%1 %2 [%3] [tid %4] %5: %6\n")
		.arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz")))
		.arg(formatUptime(Log::uptimeMs()))
		.arg(Log::levelTag(level))
		.arg(reinterpret_cast<quintptr>(QThread::currentThreadId()))
		.arg(category, message);
	const QByteArray utf8 = line.toUtf8();

	if (s.options.console) {
		std::fwrite(utf8.constData(), 1, static_cast<size_t>(utf8.size()), stderr);
		std::fflush(stderr);
	}
	if (s.fileOpen) {
		const qint64 maxSize = s.options.maxFileSizeBytes;
		if (maxSize > 0 && s.written > 0 && s.written + utf8.size() > maxSize)
			rotateLocked(s);
		if (s.fileOpen) {
			const qint64 written = s.file.write(utf8);
			if (written < 0) {
				s.fileError = s.file.errorString();
				s.fileOpen = false;
				s.file.close();
			} else {
				s.written += written;
				s.file.flush();
			}
		}
	}
	locker.unlock();
	inHandler = false;
}

} // namespace

Log::Options::Options()
	: filePath(defaultLogFilePath())
{
}

void Log::markProcessStart()
{
	uptimeMs();
}

qint64 Log::uptimeMs()
{
	return processClock().timer.elapsed();
}

QString Log::defaultLogFilePath()
{
	QString base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
	if (base.isEmpty())
		base = QDir::homePath() + QStringLiteral("/.windaegis");
	return QDir(base).filePath(QStringLiteral("logs/windaegis.log"));
}

QString Log::levelName(Level level)
{
	switch (level) {
	case Debug:
		return QStringLiteral("debug");
	case Info:
		return QStringLiteral("info");
	case Warning:
		return QStringLiteral("warning");
	case Critical:
		return QStringLiteral("critical");
	case Fatal:
		return QStringLiteral("fatal");
	case Off:
		return QStringLiteral("off");
	}
	return QStringLiteral("info");
}

QString Log::levelTag(Level level)
{
	switch (level) {
	case Debug:
		return QStringLiteral("DEBUG");
	case Info:
		return QStringLiteral("INFO");
	case Warning:
		return QStringLiteral("WARN");
	case Critical:
		return QStringLiteral("CRIT");
	case Fatal:
		return QStringLiteral("FATAL");
	case Off:
		return QStringLiteral("OFF");
	}
	return QStringLiteral("INFO");
}

bool Log::parseLevel(const QString &name, Level *level)
{
	const QString text = name.trimmed().toLower();
	Level parsed = Info;
	if (text == QLatin1String("debug"))
		parsed = Debug;
	else if (text == QLatin1String("info"))
		parsed = Info;
	else if (text == QLatin1String("warning") || text == QLatin1String("warn"))
		parsed = Warning;
	else if (text == QLatin1String("critical") || text == QLatin1String("crit") || text == QLatin1String("error"))
		parsed = Critical;
	else if (text == QLatin1String("fatal"))
		parsed = Fatal;
	else if (text == QLatin1String("off") || text == QLatin1String("none") || text == QLatin1String("silent"))
		parsed = Off;
	else
		return false;
	if (level)
		*level = parsed;
	return true;
}

bool Log::init(const Options &options)
{
	// Keep our own debug categories enabled; the handler applies the level.
	QLoggingCategory::setFilterRules(QStringLiteral("*.debug=false\nwindaegis.*.debug=true\n"));

	bool ok = true;
	QString warning;
	{
		State &s = state();
		QMutexLocker locker(&s.mutex);
		if (s.file.isOpen())
			s.file.close();
		s.fileOpen = false;
		s.fileError.clear();
		s.written = 0;
		s.options = options;
		s.initialized = true;
		if (!options.filePath.isEmpty()) {
			const QFileInfo info(options.filePath);
			const QDir dir = info.absoluteDir();
			if (!dir.exists() && !dir.mkpath(QStringLiteral("."))) {
				s.fileError = QStringLiteral("cannot create log directory '%1'")
					.arg(QDir::toNativeSeparators(dir.absolutePath()));
			} else {
				s.file.setFileName(info.absoluteFilePath());
				if (!s.file.open(QIODevice::WriteOnly | QIODevice::Append)) {
					s.fileError = s.file.errorString();
				} else {
					s.fileOpen = true;
					s.written = s.file.size();
					if (s.written < 0)
						s.written = 0;
				}
			}
		}
		ok = s.fileError.isEmpty();
		warning = s.fileError;
		locker.unlock();
	}

	qInstallMessageHandler(&messageHandler);
	if (!warning.isEmpty()) {
		qWarning(lcApp()).noquote()
			<< QStringLiteral("failed to open log file '%1': %2")
				.arg(QDir::toNativeSeparators(options.filePath), warning);
	}
	return ok;
}

void Log::shutdown()
{
	{
		State &s = state();
		QMutexLocker locker(&s.mutex);
		if (s.file.isOpen()) {
			s.file.flush();
			s.file.close();
		}
		s.fileOpen = false;
		s.initialized = false;
	}
	qInstallMessageHandler(nullptr);
}

void Log::flush()
{
	State &s = state();
	QMutexLocker locker(&s.mutex);
	if (s.file.isOpen())
		s.file.flush();
	std::fflush(stderr);
}

Log::Level Log::currentLevel()
{
	State &s = state();
	QMutexLocker locker(&s.mutex);
	return s.options.level;
}

bool Log::consoleEnabled()
{
	State &s = state();
	QMutexLocker locker(&s.mutex);
	return s.options.console;
}

QString Log::currentFilePath()
{
	State &s = state();
	QMutexLocker locker(&s.mutex);
	return s.fileOpen ? s.options.filePath : QString();
}

Log::Options Log::currentOptions()
{
	State &s = state();
	QMutexLocker locker(&s.mutex);
	return s.options;
}
