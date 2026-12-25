#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QTextStream>
#include <QTimer>

#include <cstring>

#include "MainWindow.h"
#include "SelfTest.h"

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
	// The self-test runs headless; QT_QPA_PLATFORM must be set before QApplication
	// is constructed, so inspect the raw arguments first.
	if (hasArgument(argc, argv, "--self-test")) {
		qputenv("QT_QPA_PLATFORM", "offscreen");
	}

	QApplication app(argc, argv);
	QApplication::setApplicationName(QStringLiteral("WindTermComponentsDemo"));
	QApplication::setApplicationVersion(QStringLiteral("1.0.0"));

	QCommandLineParser parser;
	parser.setApplicationDescription(QStringLiteral("WindTerm open-source components demo"));
	parser.addHelpOption();
	parser.addVersionOption();
	const QCommandLineOption selfTestOption(
		QStringLiteral("self-test"),
		QStringLiteral("Run the headless component self-test and exit.")
	);
	const QCommandLineOption screenshotOption(
		QStringLiteral("screenshot"),
		QStringLiteral("Start the GUI, capture the main window to <file> and exit."),
		QStringLiteral("file")
	);
	parser.addOption(selfTestOption);
	parser.addOption(screenshotOption);
	parser.process(app);

	if (parser.isSet(selfTestOption)) {
		QTextStream out(stdout);
		const int failures = SelfTest::runAll(&out);
		out.flush();
		return failures == 0 ? 0 : 1;
	}

	MainWindow window;
	window.show();

	if (parser.isSet(screenshotOption)) {
		const QString path = parser.value(screenshotOption);
		QTimer::singleShot(400, &window, &MainWindow::startConPty);
		QTimer::singleShot(2000, &app, [&window, path]() {
			const bool saved = window.grab().save(path, "PNG");
			QTextStream(stdout) << (saved ? "Screenshot saved to " : "Failed to save screenshot to ")
								<< path << endl;
			QApplication::exit(saved ? 0 : 2);
		});
	}

	return app.exec();
}
