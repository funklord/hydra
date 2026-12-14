#include "site_time.h"

#include <QLocale>

#include <QRegularExpression>
#include <QTimeZone>
#include <QStringList>

namespace site_time {

namespace {

// Lower case, one ordinary space between words: Facebook puts U+202F before
// AM/PM and U+00A0 in places, and a pattern written with a space must match
// either.
QString normalised(const QString &text) {
	QString s = text;
	for (QChar &c : s)
		if (c == QChar(0x202F) || c == QChar(0x00A0) || c == QChar(0x2009))
			c = QLatin1Char(' ');
	return s.simplified().toLower();
}

// "7:02 am", "19:02", "7 pm": the time, or an invalid QTime.
QTime clock_of(const QString &s) {
	static const QRegularExpression re(
	  QStringLiteral("^(\\d{1,2})(?::(\\d{2}))?\\s*(am|pm)?$"));
	const auto m = re.match(s.trimmed());
	if (!m.hasMatch())
		return QTime();
	int h = m.captured(1).toInt();
	const int min = m.captured(2).isEmpty() ? 0 : m.captured(2).toInt();
	const QString half = m.captured(3);
	// A bare number with neither minutes nor AM/PM is a count, not a time.
	if (m.captured(2).isEmpty() && half.isEmpty())
		return QTime();
	if (!half.isEmpty()) {
		if (h < 1 || h > 12)
			return QTime();
		if (half == QLatin1String("am") && h == 12)
			h = 0;
		else if (half == QLatin1String("pm") && h != 12)
			h += 12;
	}
	return QTime(h, min);
}

int month_of(const QString &word) {
	static const char *names[] = { "jan", "feb", "mar", "apr", "may", "jun",
	                               "jul", "aug", "sep", "oct", "nov", "dec" };
	if (word.size() < 3)
		return 0;
	for (int i = 0; i < 12; ++i)
		if (word.startsWith(QLatin1String(names[i])))
			return i + 1;
	return 0;
}

int weekday_of(const QString &word) {
	static const char *names[] = { "mon", "tue", "wed", "thu", "fri", "sat", "sun" };
	if (word.size() < 3)
		return 0;
	for (int i = 0; i < 7; ++i)
		if (word.startsWith(QLatin1String(names[i])))
			return i + 1;   // Qt's numbering: Monday is 1
	return 0;
}

// A day, then an optional "at" and a clock: the shape every dated form
// shares. `rest` is what follows the day; empty is a day with no time.
stamp on_day(const QDate &day, const QString &rest, const QDateTime &read_at) {
	QString r = rest.trimmed();
	if (r.startsWith(QLatin1String("at ")))
		r = r.mid(3);
	if (r.startsWith(QLatin1Char(',')))
		r = r.mid(1).trimmed();
	stamp out;
	if (!day.isValid())
		return out;
	if (r.isEmpty()) {
		out.when = QDateTime(day, QTime(0, 0), read_at.timeZone());
		out.how  = precision::day;
		return out;
	}
	const QTime t = clock_of(r);
	if (!t.isValid())
		return out;
	out.when = QDateTime(day, t, read_at.timeZone());
	out.how  = precision::minute;
	return out;
}

stamp counted_back(const QString &s, const QDateTime &read_at) {
	stamp out;
	if (s == QLatin1String("just now") || s == QLatin1String("now")) {
		out.when = read_at;
		out.how  = precision::rough;
		return out;
	}
	static const QRegularExpression re(QStringLiteral(
	  "^(\\d{1,4})\\s*(s|sec|secs|seconds?|m|min|mins|minutes?|h|hr|hrs|hours?|"
	  "d|days?|w|wk|wks|weeks?|y|yr|yrs|years?)(\\s+ago)?$"));
	const auto m = re.match(s);
	if (!m.hasMatch())
		return out;
	const qint64 n = m.captured(1).toLongLong();
	const QChar unit = m.captured(2).at(0);
	qint64 seconds = 0;
	switch (unit.toLatin1()) {
		case 's': seconds = n; break;
		case 'm': seconds = n * 60; break;
		case 'h': seconds = n * 3600; break;
		case 'd': seconds = n * 86400; break;
		case 'w': seconds = n * 7 * 86400; break;
		case 'y': seconds = n * 365 * 86400; break;
		default: return out;
	}
	out.when = read_at.addSecs(-seconds);
	out.how  = precision::rough;
	return out;
}

}  // namespace

stamp resolve(const QString &text, const QDateTime &read_at) {
	const QString s = normalised(text);
	const QDate today = read_at.date();
	stamp none;
	if (s.isEmpty() || !read_at.isValid())
		return none;

	// A clock alone is today.
	if (const QTime t = clock_of(s); t.isValid())
		return on_day(today, s, read_at);

	if (s.startsWith(QLatin1String("today")))
		return on_day(today, s.mid(5), read_at);
	if (s.startsWith(QLatin1String("yesterday")))
		return on_day(today.addDays(-1), s.mid(9), read_at);

	if (const stamp back = counted_back(s, read_at); back.valid())
		return back;

	// Words, with the commas that separate parts of a date set apart.
	QString spaced = s;
	spaced.replace(QLatin1Char(','), QLatin1String(" , "));
	QStringList w = spaced.split(QLatin1Char(' '), Qt::SkipEmptyParts);
	if (w.isEmpty())
		return none;

	// "Wednesday, September 1, ...": a weekday in front of a date says
	// nothing the date does not, so it is dropped.
	if (weekday_of(w.first()) && w.size() > 1 &&
	    (w.at(1) == QLatin1String(",") || month_of(w.at(1)))) {
		w.removeFirst();
		if (!w.isEmpty() && w.first() == QLatin1String(","))
			w.removeFirst();
	}
	if (w.isEmpty())
		return none;

	// "Mon 2:01 PM", "Monday at 2:01 PM": the latest such day before today.
	if (const int wd = weekday_of(w.first()); wd) {
		int back = (today.dayOfWeek() - wd + 7) % 7;
		if (back == 0)
			back = 7;
		return on_day(today.addDays(-back), w.mid(1).join(QLatin1Char(' ')), read_at);
	}

	// "September 1", "Sep 1, 2010", "1 September 2010", each with an optional
	// time after it.
	int month = 0, day = 0, year = 0, used = 0;
	static const QRegularExpression number(QStringLiteral("^\\d{1,4}$"));
	if ((month = month_of(w.first())) && w.size() > 1 &&
	    number.match(w.at(1)).hasMatch()) {
		day  = w.at(1).toInt();
		used = 2;
	} else if (number.match(w.first()).hasMatch() && w.size() > 1 &&
	           (month = month_of(w.at(1)))) {
		day  = w.first().toInt();
		used = 2;
	} else {
		return none;
	}
	if (used < w.size() && w.at(used) == QLatin1String(","))
		++used;
	if (used < w.size() && w.at(used).size() == 4 &&
	    number.match(w.at(used)).hasMatch()) {
		year = w.at(used).toInt();
		++used;
	}
	if (used < w.size() && w.at(used) == QLatin1String(","))
		++used;
	const QString rest = w.mid(used).join(QLatin1Char(' '));
	if (year) {
		return on_day(QDate(year, month, day), rest, read_at);
	}
	// No year: the latest such date not after the reading.
	stamp got = on_day(QDate(today.year(), month, day), rest, read_at);
	if (got.valid() && got.when > read_at)
		got = on_day(QDate(today.year() - 1, month, day), rest, read_at);
	return got;
}

stamp better(const stamp &stored, const stamp &fresh) {
	if (!fresh.valid())
		return stored;
	if (!stored.valid())
		return fresh;
	const auto rank = [](precision p) {
		switch (p) {
			case precision::minute: return 3;
			case precision::day:    return 2;
			case precision::rough:  return 1;
			case precision::none:   break;
		}
		return 0;
	};
	return rank(fresh.how) > rank(stored.how) ? fresh : stored;
}

}  // namespace site_time

QString site_time::shown(const stamp &s) {
	if (!s.valid())
		return QString();
	const QDateTime local = s.when.toLocalTime();
	const QString day = local.date().toString(Qt::ISODate);
	if (s.how == precision::day)
		return day;
	const QString clock = QLocale().toString(QTime(local.time().hour(), local.time().minute()),
	                                         QLocale::ShortFormat);
	return (s.how == precision::rough ? QStringLiteral("~") : QString()) + day + QLatin1Char(' ') + clock;
}
