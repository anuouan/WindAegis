#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QDir>
#include <QSettings>
#include <QSysInfo>
#include <QTextStream>
#include <QTimer>

#include <cstring>

#include "CrashHandler.h"
#include "Logging.h"
#include "Localization.h"
#include "MainWindow.h"
#include "PerformanceMonitor.h"
#include "SelfTest.h"
#include "SshSession.h"
#include "Theme.h"

namespace {

bool hasArgument(int argc, char *argv[], const char *name) {
	for (int i = 1; i < argc; ++i) {
		if (std::strcmp(argv[i], name) == 0) {
			return true;
		}
	}
	return false;
}

} // namespace

int main(int argc, char *argv[]) {
	Perf::markProcessStart();
	// Headless modes; QT_QPA_PLATFORM must be set before QApplication is
	// constructed, so inspect the raw arguments first.
	if (hasArgument(argc, argv, "--self-test") || hasArgument(argc, argv, "--ssh-probe")
		|| hasArgument(argc, argv, "--sftp-probe") || hasArgument(argc, argv, "--crash-probe")) {
		qputenv("QT_QPA_PLATFORM", "offscreen");
	}

	QApplication app(argc, argv);
	QApplication::setOrganizationName(QStringLiteral("WindAegis"));
	QApplication::setOrganizationDomain(QStringLiteral("windaegis.org"));
	QApplication::setApplicationName(QStringLiteral("WindAegis"));
	QApplication::setApplicationVersion(QStringLiteral("1.0.0"));

	// Copy settings saved under the previous identity (WindTerm /
	// WindTermComponentsDemo) the first time WindAegis starts, before any
	// QSettings read below. The legacy store is left untouched.
	int migratedLegacySettings = 0;
	{
		QSettings settings;
		if (settings.allKeys().isEmpty()) {
			const QSettings legacy(QStringLiteral("WindTerm"), QStringLiteral("WindTermComponentsDemo"));
			const QStringList legacyKeys = legacy.allKeys();
			for (const QString &key : legacyKeys)
				settings.setValue(key, legacy.value(key));
			if (!legacyKeys.isEmpty()) {
				settings.sync();
				migratedLegacySettings = legacyKeys.size();
			}
		}
	}

	QCommandLineParser parser;
	parser.setApplicationDescription(QStringLiteral("WindAegis — terminal application built on the open-source WindTerm components"));
	parser.addHelpOption();
	parser.addVersionOption();
	const QCommandLineOption selfTestOption(
		QStringLiteral("self-test"),
		QStringLiteral("Run the headless component self-test and exit.")
	);
	const QCommandLineOption sshProbeOption(
		QStringLiteral("ssh-probe"),
		QStringLiteral("Connect to an SSH server using WT_PROBE_* environment variables, "
					   "run a probe command and print the terminal screen for verification.")
	);
	const QCommandLineOption sftpProbeOption(
		QStringLiteral("sftp-probe"),
		QStringLiteral("Upload or download a file over SFTP using WT_PROBE_* environment variables and print the result for verification.")
	);
	const QCommandLineOption screenshotOption(
		QStringLiteral("screenshot"),
		QStringLiteral("Start the GUI, open a local shell, capture the main window to <file> and exit."),
		QStringLiteral("file")
	);
	const QCommandLineOption logFileOption(
		QStringLiteral("log-file"),
		QStringLiteral("Write logs to <file> (default: per-user app data directory; "
					   "use \"off\" to disable file logging)."),
		QStringLiteral("file")
	);
	const QCommandLineOption logLevelOption(
		QStringLiteral("log-level"),
		QStringLiteral("Minimum log level: debug, info, warning, critical, fatal or off (default: info)."),
		QStringLiteral("level")
	);
	const QCommandLineOption noConsoleLogOption(
		QStringLiteral("no-console-log"),
		QStringLiteral("Disable mirroring log lines to stderr.")
	);
	const QCommandLineOption perfIntervalOption(
		QStringLiteral("perf-interval"),
		QStringLiteral("Performance heartbeat interval in milliseconds (default: 5000, minimum: 100)."),
		QStringLiteral("ms")
	);
	const QCommandLineOption crashProbeOption(
		QStringLiteral("crash-probe"),
		QStringLiteral("Deliberately raise an access violation after startup to verify the crash "
					   "dump handler (diagnostic; the process terminates).")
	);
	const QCommandLineOption themeOption(
		QStringLiteral("theme"),
		QStringLiteral("Widget colour scheme: light or dark (default: saved preference, otherwise light)."),
		QStringLiteral("name")
	);
	const QCommandLineOption langOption(
		QStringLiteral("lang"),
		QStringLiteral("UI language: zh (Simplified Chinese, default) or en (English)."),
		QStringLiteral("name")
	);
	parser.addOption(selfTestOption);
	parser.addOption(sshProbeOption);
	parser.addOption(sftpProbeOption);
	parser.addOption(screenshotOption);
	parser.addOption(logFileOption);
	parser.addOption(logLevelOption);
	parser.addOption(noConsoleLogOption);
	parser.addOption(perfIntervalOption);
	parser.addOption(crashProbeOption);
	parser.addOption(themeOption);
	parser.addOption(langOption);
	parser.process(app);

	Log::Options logOptions;
	if (parser.isSet(logFileOption)) {
		const QString value = parser.value(logFileOption).trimmed();
		const QString lower = value.toLower();
		if (value.isEmpty() || lower == QLatin1String("off") || lower == QLatin1String("none"))
			logOptions.filePath.clear();
		else
			logOptions.filePath = QDir::cleanPath(value);
	}
	QStringList deferredWarnings;
	if (parser.isSet(logLevelOption)) {
		const QString requested = parser.value(logLevelOption);
		Log::Level parsedLevel = Log::Info;
		if (Log::parseLevel(requested, &parsedLevel)) {
			logOptions.level = parsedLevel;
		} else {
			deferredWarnings.append(QStringLiteral("invalid --log-level '%1'; falling back to 'info'").arg(requested));
			logOptions.level = Log::Info;
		}
	}
	if (parser.isSet(noConsoleLogOption))
		logOptions.console = false;

	int perfInterval = 5000;
	if (parser.isSet(perfIntervalOption)) {
		bool ok = false;
		const int parsedInterval = parser.value(perfIntervalOption).toInt(&ok);
		if (ok && parsedInterval >= 100) {
			perfInterval = parsedInterval;
		} else {
			deferredWarnings.append(QStringLiteral("invalid --perf-interval '%1'; falling back to 5000 ms")
										.arg(parser.value(perfIntervalOption)));
			perfInterval = 5000;
		}
	}

	// Resolve the widget theme: saved preference first, then --theme override.
	Theme theme = Theme::Light;
	{
		QSettings settings;
		ThemeSupport::parse(settings.value(QStringLiteral("appearance/theme")).toString(), &theme);
	}
	if (parser.isSet(themeOption)) {
		Theme requested = theme;
		if (ThemeSupport::parse(parser.value(themeOption), &requested)) {
			theme = requested;
		} else {
			deferredWarnings.append(QStringLiteral("invalid --theme '%1'; keeping '%2'")
										.arg(parser.value(themeOption), ThemeSupport::name(theme)));
		}
	}

	// Resolve the UI language: saved preference first, then --lang override.
	// Simplified Chinese is the default when nothing has been saved yet.
	Language language = LocalizationSupport::defaultLanguage();
	{
		QSettings settings;
		LocalizationSupport::parse(settings.value(QStringLiteral("appearance/language")).toString(), &language);
	}
	if (parser.isSet(langOption)) {
		Language requested = language;
		if (LocalizationSupport::parse(parser.value(langOption), &requested)) {
			language = requested;
		} else {
			deferredWarnings.append(QStringLiteral("invalid --lang '%1'; keeping '%2'")
										.arg(parser.value(langOption), LocalizationSupport::name(language)));
		}
	}

	Log::init(logOptions);
	for (const QString &warning : deferredWarnings)
		qWarning(lcApp()).noquote() << warning;
	CrashHandler::install(QString(), Log::currentFilePath());
	qInfo(lcApp()).noquote()
		<< QStringLiteral("application starting: %1 %2, Qt %3, %4, pid=%5")
			   .arg(QCoreApplication::applicationName(), QCoreApplication::applicationVersion(),
					QString::fromLatin1(qVersion()), QSysInfo::prettyProductName())
			   .arg(QCoreApplication::applicationPid());
	if (migratedLegacySettings > 0)
		qInfo(lcApp()).noquote()
			<< QStringLiteral("migrated %1 legacy setting(s) from WindTerm/WindTermComponentsDemo")
				   .arg(migratedLegacySettings);
	qInfo(lcApp()).noquote()
		<< QStringLiteral("logging initialized: file='%1' level=%2 console=%3")
			   .arg(Log::currentFilePath().isEmpty() ? QStringLiteral("disabled") : Log::currentFilePath(),
					Log::levelName(Log::currentLevel()),
					Log::consoleEnabled() ? QStringLiteral("on") : QStringLiteral("off"));
	qInfo(lcApp()).noquote()
		<< QStringLiteral("crash handler installed: dump directory='%1'")
			   .arg(QDir::toNativeSeparators(CrashHandler::defaultDumpDirectory()));

	// Install the UI translator before any session, dialog or window is built so
	// every tr() lookup (including the self-test) sees the selected language.
	LocalizationSupport::apply(&app, language);
	qInfo(lcUi()).noquote() << QStringLiteral("language applied: %1").arg(LocalizationSupport::name(language));

	// Initialize libssh once for the lifetime of the process. SshSession also
	// calls this lazily, so the explicit call here simply makes startup and any
	// initialization failure visible before the first session is created.
	// There is no matching ssh_finalize(): libssh's own static destructor tears
	// the library down at process exit after all sessions are gone.
	SshSession::ensureLibsshInitialized();

	if (parser.isSet(selfTestOption)) {
		QTextStream out(stdout);
		const int failures = SelfTest::runAll(&out);
		out.flush();
		qInfo(lcApp()).noquote()
			<< QStringLiteral("self-test finished: %1 failure(s)").arg(failures);
		Log::shutdown();
		return failures == 0 ? 0 : 1;
	}

	if (parser.isSet(sshProbeOption)) {
		QTextStream out(stdout);
		const int rc = SelfTest::runSshProbe(&out);
		out.flush();
		qInfo(lcApp()).noquote() << QStringLiteral("ssh-probe finished: rc=%1").arg(rc);
		Log::shutdown();
		return rc;
	}

	if (parser.isSet(sftpProbeOption)) {
		QTextStream out(stdout);
		const int rc = SelfTest::runSftpProbe(&out);
		out.flush();
		qInfo(lcApp()).noquote() << QStringLiteral("sftp-probe finished: rc=%1").arg(rc);
		Log::shutdown();
		return rc;
	}

	if (parser.isSet(crashProbeOption)) {
		// Diagnostic: trigger a genuine access violation so the installed
		// unhandled exception filter writes a minidump and a crash summary.
		qInfo(lcApp()).noquote() << QStringLiteral("crash-probe: raising access violation");
		Log::flush();
		volatile int *invalid = reinterpret_cast<volatile int *>(static_cast<quintptr>(0x1));
		*invalid = 1;
		return 3;
	}

	ThemeSupport::apply(&app, theme);
	qInfo(lcUi()).noquote() << QStringLiteral("theme applied: %1").arg(ThemeSupport::name(theme));

	MainWindow window(nullptr, perfInterval);
	window.show();
	qInfo(lcApp()).noquote()
		<< QStringLiteral("main window shown at +%1 ms (log file: %2)")
			   .arg(Perf::uptimeMs())
			   .arg(Log::currentFilePath().isEmpty() ? QStringLiteral("disabled") : Log::currentFilePath());

	if (parser.isSet(screenshotOption)) {
		const QString path = parser.value(screenshotOption);
		QTimer::singleShot(400, &window, &MainWindow::startConPty);
		QTimer::singleShot(2500, &app, [&window, path]() {
			const bool saved = window.grab().save(path, "PNG");
			QTextStream(stdout) << (saved ? "Screenshot saved to " : "Failed to save screenshot to ")
								<< path << endl;
			if (saved)
				qInfo(lcUi()).noquote() << QStringLiteral("screenshot saved: %1").arg(path);
			else
				qWarning(lcUi()).noquote() << QStringLiteral("failed to save screenshot: %1").arg(path);
			QApplication::exit(saved ? 0 : 2);
		});
	}

	const int rc = app.exec();
	qInfo(lcApp()).noquote()
		<< QStringLiteral("event loop exited: rc=%1 uptime=%2 ms").arg(rc).arg(Perf::uptimeMs());
	Log::shutdown();
	return rc;
}
