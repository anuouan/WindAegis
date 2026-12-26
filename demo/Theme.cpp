#include "Theme.h"

#include <QApplication>
#include <QColor>
#include <QPalette>
#include <QStyle>
#include <QStyleFactory>

namespace ThemeSupport {

bool parse(const QString &text, Theme *theme) {
	const QString lower = text.trimmed().toLower();
	if (lower == QLatin1String("light")) {
		if (theme)
			*theme = Theme::Light;
		return true;
	}
	if (lower == QLatin1String("dark")) {
		if (theme)
			*theme = Theme::Dark;
		return true;
	}
	return false;
}

QString name(Theme theme) {
	return theme == Theme::Dark ? QStringLiteral("dark") : QStringLiteral("light");
}

Theme toggled(Theme theme) {
	return theme == Theme::Dark ? Theme::Light : Theme::Dark;
}

namespace {

QPalette lightPalette() {
	QPalette p;
	p.setColor(QPalette::Window, QColor(0xEF, 0xEF, 0xEF));
	p.setColor(QPalette::WindowText, QColor(0x1E, 0x1E, 0x1E));
	p.setColor(QPalette::Base, QColor(0xFF, 0xFF, 0xFF));
	p.setColor(QPalette::AlternateBase, QColor(0xF5, 0xF5, 0xF5));
	p.setColor(QPalette::Text, QColor(0x1E, 0x1E, 0x1E));
	p.setColor(QPalette::Button, QColor(0xE8, 0xE8, 0xE8));
	p.setColor(QPalette::ButtonText, QColor(0x1E, 0x1E, 0x1E));
	p.setColor(QPalette::Highlight, QColor(0x30, 0x70, 0xC8));
	p.setColor(QPalette::HighlightedText, QColor(0xFF, 0xFF, 0xFF));
	p.setColor(QPalette::ToolTipBase, QColor(0xFF, 0xFF, 0xDC));
	p.setColor(QPalette::ToolTipText, QColor(0x1E, 0x1E, 0x1E));
	p.setColor(QPalette::Mid, QColor(0x80, 0x80, 0x80));
	p.setColor(QPalette::Disabled, QPalette::Text, QColor(0x99, 0x99, 0x99));
	p.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(0x99, 0x99, 0x99));
	return p;
}

QPalette darkPalette() {
	QPalette p;
	p.setColor(QPalette::Window, QColor(0x20, 0x22, 0x25));
	p.setColor(QPalette::WindowText, QColor(0xDC, 0xDC, 0xDC));
	p.setColor(QPalette::Base, QColor(0x18, 0x1A, 0x1D));
	p.setColor(QPalette::AlternateBase, QColor(0x24, 0x26, 0x2A));
	p.setColor(QPalette::Text, QColor(0xDC, 0xDC, 0xDC));
	p.setColor(QPalette::Button, QColor(0x2C, 0x2F, 0x34));
	p.setColor(QPalette::ButtonText, QColor(0xDC, 0xDC, 0xDC));
	p.setColor(QPalette::Highlight, QColor(0x2F, 0x6F, 0xB8));
	p.setColor(QPalette::HighlightedText, QColor(0xFF, 0xFF, 0xFF));
	p.setColor(QPalette::ToolTipBase, QColor(0x2C, 0x2F, 0x34));
	p.setColor(QPalette::ToolTipText, QColor(0xDC, 0xDC, 0xDC));
	p.setColor(QPalette::Mid, QColor(0x8C, 0x92, 0x9A));
	p.setColor(QPalette::Disabled, QPalette::Text, QColor(0x70, 0x74, 0x7A));
	p.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(0x70, 0x74, 0x7A));
	return p;
}

QString darkStyleSheet() {
	return QStringLiteral(
		"QToolBar { background: #26292E; border: none; spacing: 2px; }\n"
		"QToolBar QToolButton { color: #DCDCDC; padding: 3px 8px; border: 1px solid transparent; border-radius: 3px; }\n"
		"QToolBar QToolButton:hover { background: #34383F; border-color: #454B54; }\n"
		"QToolBar QToolButton:disabled { color: #70747A; }\n"
		"QMenuBar { background: #26292E; }\n"
		"QMenuBar::item:selected { background: #34383F; }\n"
		"QMenu { background: #2C2F34; border: 1px solid #454B54; }\n"
		"QMenu::item:selected { background: #2F6FB8; }\n"
		"QMenu::item:disabled { color: #70747A; }\n"
		"QStatusBar { background: #26292E; color: #C8C8C8; }\n"
		"QStatusBar::item { border: none; }\n"
		"QTabBar::tab { background: #26292E; color: #C8C8C8; padding: 5px 12px; border: 1px solid #454B54; border-bottom: none; }\n"
		"QTabBar::tab:selected { background: #2C2F34; color: #FFFFFF; }\n"
		"QTabWidget::pane { border: 1px solid #454B54; }\n"
		"QListWidget#connectionList { background: #181A1D; border: 1px solid #454B54; }\n"
		"QListWidget#connectionList::item:selected { background: #2F6FB8; color: #FFFFFF; }\n"
		"QPushButton { background: #2C2F34; border: 1px solid #454B54; border-radius: 3px; padding: 4px 10px; }\n"
		"QPushButton:hover { background: #34383F; }\n"
		"QPushButton:pressed { background: #23262A; }\n"
		"QPushButton:disabled { color: #70747A; background: #26292E; }\n"
		"QLineEdit, QSpinBox, QComboBox, QPlainTextEdit { background: #181A1D; border: 1px solid #454B54; padding: 2px 4px; }\n"
		"QGroupBox { border: 1px solid #454B54; border-radius: 3px; margin-top: 8px; }\n"
		"QGroupBox::title { subcontrol-origin: margin; left: 8px; padding: 0 4px; }\n"
		"QScrollBar:vertical { background: #1C1E22; width: 12px; }\n"
		"QScrollBar:horizontal { background: #1C1E22; height: 12px; }\n"
		"QScrollBar::handle { background: #4A4F58; border-radius: 4px; min-height: 24px; min-width: 24px; }\n"
		"QScrollBar::add-line, QScrollBar::sub-line { width: 0px; height: 0px; }\n"
		"QScrollBar::add-page, QScrollBar::sub-page { background: none; }\n"
		"QToolTip { background: #2C2F34; color: #DCDCDC; border: 1px solid #454B54; }\n");
}

} // namespace

void apply(QApplication *app, Theme theme) {
	if (!app)
		return;
	// Fusion honours custom palettes consistently on every platform; the
	// default Windows style ignores several palette roles (menus, toolbars).
	app->setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
	if (theme == Theme::Dark) {
		app->setPalette(darkPalette());
		app->setStyleSheet(darkStyleSheet());
	} else {
		app->setPalette(lightPalette());
		app->setStyleSheet(QString());
	}
	app->setProperty("windaegisTheme", name(theme));
}

Theme current(const QApplication *app) {
	if (!app)
		return Theme::Light;
	Theme theme = Theme::Light;
	parse(app->property("windaegisTheme").toString(), &theme);
	return theme;
}

} // namespace ThemeSupport
