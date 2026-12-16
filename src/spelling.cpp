#include "spelling.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QLibraryInfo>
#include <QLocale>

namespace spelling {

namespace {

// "en" of "en-Latn-US", "en_US" and "en".
QString language_of(const QString &tag) {
	return QString(tag).replace(QLatin1Char('-'), QLatin1Char('_')).section(QLatin1Char('_'), 0, 0).toLower();
}

// "US" of the same: the part of two letters or three digits, not the script.
QString region_of(const QString &tag) {
	const QStringList parts = QString(tag).replace(QLatin1Char('-'), QLatin1Char('_')).split(QLatin1Char('_'));
	for (qsizetype i = 1; i < parts.size(); ++i)
		if (parts.at(i).size() == 2 || (parts.at(i).size() == 3 && parts.at(i).at(0).isDigit()))
			return parts.at(i).toUpper();
	return QString();
}

QString for_tag(const QString &tag, const QStringList &installed) {
	const QString language = language_of(tag);
	const QString region = region_of(tag);
	// The region a bare language is usually meant in: American for English,
	// Brazilian for Portuguese, as CLDR's likely subtags have it.
	const QString usual = region_of(QLocale(language).name());
	QString plain, likely, any;
	for (const QString &d : installed) {
		if (language_of(d) != language)
			continue;
		const QString r = region_of(d);
		if (!region.isEmpty() && r == region)
			return d;
		if (r.isEmpty() && plain.isEmpty())
			plain = d;
		else if (r == usual && likely.isEmpty())
			likely = d;
		else if (any.isEmpty())
			any = d;
	}
	return !plain.isEmpty() ? plain : !likely.isEmpty() ? likely : any;
}

}  // namespace

QStringList dictionary_dirs() {
	const QString set = qEnvironmentVariable("QTWEBENGINE_DICTIONARIES_PATH");
	if (!set.isEmpty())
		return { set };
	return { QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("qtwebengine_dictionaries")),
	         QDir(QLibraryInfo::path(QLibraryInfo::DataPath)).filePath(QStringLiteral("qtwebengine_dictionaries")),
	         // Where Debian's hunspell packages put them, and its engine looks.
	         QStringLiteral("/usr/share/hunspell-bdic") };
}

QStringList installed() {
	for (const QString &dir : dictionary_dirs()) {
		if (!QFileInfo(dir).isDir())
			continue;
		QStringList out;
		for (const QFileInfo &f : QDir(dir).entryInfoList({ QStringLiteral("*.bdic") }, QDir::Files, QDir::Name))
			out << f.completeBaseName();
		return out;
	}
	return {};
}

QStringList following(const QStringList &system, const QStringList &installed) {
	QStringList out, seen;
	for (const QString &tag : system) {
		// `en-US` and then `en`: the first says which English.
		const QString language = language_of(tag);
		if (language.isEmpty() || seen.contains(language))
			continue;
		seen << language;
		const QString d = for_tag(tag, installed);
		if (!d.isEmpty())
			out << d;
	}
	return out;
}

QStringList unchecked(const QStringList &system, const QStringList &installed) {
	QStringList out, seen;
	for (const QString &tag : system) {
		const QString language = language_of(tag);
		if (language.isEmpty() || language == QLatin1String("c") || seen.contains(language))
			continue;
		seen << language;
		if (for_tag(tag, installed).isEmpty())
			out << QLocale::languageToString(QLocale(language).language());
	}
	return out;
}

QString name_of(const QString &dictionary) {
	const QLocale l(dictionary);
	if (l.language() == QLocale::C)
		return dictionary;
	const QString language = QLocale::languageToString(l.language()), region = region_of(dictionary);
	return region.isEmpty() ? language
	                        : QStringLiteral("%1 (%2)").arg(language, QLocale::territoryToString(l.territory()));
}

QString names_of(const QStringList &dictionaries) {
	QStringList names;
	for (const QString &d : dictionaries)
		names << name_of(d);
	return names.join(QStringLiteral(", "));
}

}  // namespace spelling
