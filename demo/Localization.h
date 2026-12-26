#pragma once

#include <QString>

class QApplication;

enum class Language {
	Zh,
	En,
};

namespace LocalizationSupport {

bool parse(const QString &text, Language *language);
QString name(Language language);
Language defaultLanguage();
void apply(QApplication *app, Language language);
Language current(const QApplication *app);

} // namespace LocalizationSupport
