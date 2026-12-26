#pragma once

#include <QString>

class QApplication;

/// Application colour schemes.  The terminal view is always dark; the theme only
/// controls the Qt widgets around it (menus, sidebar, dialogs, status bar).
enum class Theme {
	Light,
	Dark
};

namespace ThemeSupport {

/// Parses "light"/"dark" (case-insensitive). Returns false and leaves *theme
/// untouched when the text is not recognised.
bool parse(const QString &text, Theme *theme);

/// Canonical name: "light" or "dark".
QString name(Theme theme);

/// Returns the other theme.
Theme toggled(Theme theme);

/// Applies the theme to the whole application: a Fusion style, a palette and
/// a small style sheet.  Safe to call repeatedly to switch themes at runtime.
void apply(QApplication *app, Theme theme);

/// Theme most recently applied to the application (Light if none).
Theme current(const QApplication *app);

} // namespace ThemeSupport
