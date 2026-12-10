#include "notification_filter.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStandardPaths>
#include <QJsonArray>
#include <QSet>

#include <cstdio>

// --- the record -------------------------------------------------------------

QString notification_record::all_text() const {
	QStringList parts{ title, text, big_text, sub_text, conversation };
	for (const message &m : messages)
		parts << m.text;
	parts.removeAll(QString());
	return parts.join(QLatin1Char('\n'));
}

QStringList notification_record::senders() const {
	QStringList out;
	for (const message &m : messages)
		if (!m.from.isEmpty() && !out.contains(m.from))
			out << m.from;
	if (out.isEmpty() && category == QLatin1String("msg") && !title.isEmpty())
		out << title;
	return out;
}

QJsonObject notification_record::to_json() const {
	QJsonArray ms;
	for (const message &m : messages)
		ms.append(QJsonObject{ { "from", m.from }, { "text", m.text } });
	QJsonObject o{ { "key", key }, { "package", package }, { "channel", channel },
		           { "category", category }, { "title", title }, { "text", text },
		           { "big_text", big_text }, { "sub_text", sub_text },
		           { "conversation", conversation }, { "messages", ms },
		           { "when", double(when_ms) }, { "importance", importance },
		           { "ongoing", ongoing }, { "summary", summary } };
	if (redacted)
		o.insert("redacted", true);
	return o;
}

// **What the listener sends is untrusted in size**: another app wrote every
// string in it. Bounded here, at the one door.
notification_record notification_record::from_json(const QJsonObject &o) {
	const auto str = [&o](const char *k, int max) { return o.value(QLatin1String(k)).toString().left(max); };
	notification_record n;
	n.key          = str("key", 400);
	n.package      = str("package", 200);
	n.channel      = str("channel", 200);
	n.category     = str("category", 40);
	n.title        = str("title", 500);
	n.text         = str("text", 4000);
	n.big_text     = str("big_text", 8000);
	n.sub_text     = str("sub_text", 500);
	n.conversation = str("conversation", 500);
	for (const QJsonValue &v : o.value("messages").toArray()) {
		if (n.messages.size() >= 50)
			break;
		const QJsonObject m = v.toObject();
		n.messages << message{ m.value("from").toString().left(200), m.value("text").toString().left(4000) };
	}
	n.when_ms    = qint64(o.value("when").toDouble());
	n.importance = o.value("importance").toInt();
	n.ongoing    = o.value("ongoing").toBool();
	n.summary    = o.value("summary").toBool();
	n.redacted   = o.value("redacted").toBool();
	return n;
}

// --- dumpsys ------------------------------------------------------------------

namespace {

int indent_of(const QString &line) {
	int i = 0;
	while (i < line.size() && line.at(i) == QLatin1Char(' '))
		++i;
	return i;
}

// `String (value)`, `Integer (3)`, `Boolean (true)`, `null`, `String
// [length=5]`. The value runs to the last ")" -- a value may hold brackets of
// its own -- and the caller has already joined a value's continuation lines.
struct typed_value { QString value; bool redacted = false; bool present = false; };

typed_value value_of(const QString &raw) {
	typed_value v;
	if (raw == QLatin1String("null"))
		return v;
	static const QRegularExpression withheld(QStringLiteral("^\\w+ \\[length=\\d+\\]$"));
	if (withheld.match(raw).hasMatch()) {
		v.redacted = true;
		return v;
	}
	const int open = raw.indexOf(QLatin1String(" ("));
	if (open > 0 && raw.endsWith(QLatin1Char(')'))) {
		v.value = raw.mid(open + 2, raw.size() - open - 3);
		v.present = true;
	}
	return v;
}

// One message line: `[0] Bundle[{... sender=Alice, text=Hi, time=1796}]`.
// A text holding ", " cannot be told from the next field by commas, so the
// text is taken to the last ", time=" -- the field after it, measured.
bool message_of(const QString &line, notification_record::message *out) {
	const int s = line.indexOf(QLatin1String("sender="));
	const int t = line.indexOf(QLatin1String(", text="), s < 0 ? 0 : s);
	if (s < 0 || t < 0)
		return false;
	int end = line.lastIndexOf(QLatin1String(", time="));
	if (end < t)
		end = line.lastIndexOf(QLatin1String("}]"));
	if (end < t)
		end = line.size();
	out->from = line.mid(s + 7, t - s - 7);
	out->text = line.mid(t + 7, end - t - 7);
	return true;
}

QString field_in(const QString &header, const QString &name) {
	const QRegularExpression re(QStringLiteral("(?:^|[ (])%1=(\\S+?)(?=[ )]|$)")
	                              .arg(QRegularExpression::escape(name)));
	const QRegularExpressionMatch m = re.match(header);
	return m.hasMatch() ? m.captured(1) : QString();
}

}  // namespace

QList<notification_record> notification_dump::parse(const QString &dump) {
	// The tag and the key may hold a line break -- WhatsApp's tags end in
	// one, measured on a Fold3 with Android 15 (2026-12-10) -- so a header
	// is matched over the line it starts on and up to two after it.
	static const QRegularExpression start(QStringLiteral("^\\s*NotificationRecord\\(0x[0-9a-fA-F]+: pkg="));
	static const QRegularExpression head(
	  QStringLiteral("^\\s*NotificationRecord\\(0x[0-9a-fA-F]+: pkg=(\\S+) [\\s\\S]*?importance=(-?\\d+) "
	                 "key=([\\s\\S]+?): Notification\\((.*)\\)\\)\\s*$"));
	const QStringList lines = dump.split(QLatin1Char('\n'));
	QList<notification_record> out;
	QSet<QString> keys;
	for (int i = 0; i < lines.size(); ++i) {
		if (!start.match(lines.at(i)).hasMatch())
			continue;
		QRegularExpressionMatch m;
		QString joined = lines.at(i);
		int extra = 0;
		for (;;) {
			m = head.match(joined);
			if (m.hasMatch() || extra == 2 || i + extra + 1 >= lines.size())
				break;
			++extra;
			joined += QLatin1Char('\n') + lines.at(i + extra);
		}
		if (!m.hasMatch())
			continue;
		notification_record n;
		n.package    = m.captured(1);
		n.importance = m.captured(2).toInt();
		n.key        = m.captured(3);
		const QString header = m.captured(4);
		n.channel  = field_in(header, QStringLiteral("channel"));
		n.category = field_in(header, QStringLiteral("category"));
		if (n.channel == QLatin1String("null"))
			n.channel.clear();
		// Hex on Android 13 (`flags=0x40`), names from Android 15 on
		// (`flags=ONGOING_EVENT|ONLY_ALERT_ONCE`), both measured. NO_CLEAR is
		// undismissable as ONGOING_EVENT is: a listener cannot cancel either.
		const QString flags_text = field_in(header, QStringLiteral("flags"));
		bool hex = false;
		const uint flags = flags_text.toUInt(&hex, 16);
		if (hex) {
			n.ongoing = flags & (0x2u | 0x20u | 0x40u);   // ONGOING_EVENT, NO_CLEAR, FOREGROUND_SERVICE
			n.summary = flags & 0x200u;                   // GROUP_SUMMARY
		} else {
			const QStringList names = flags_text.split(QLatin1Char('|'));
			n.ongoing = names.contains(QLatin1String("ONGOING_EVENT")) ||
			            names.contains(QLatin1String("NO_CLEAR")) ||
			            names.contains(QLatin1String("FOREGROUND_SERVICE"));
			n.summary = names.contains(QLatin1String("GROUP_SUMMARY"));
		}

		const int record_indent = indent_of(lines.at(i));
		int j = i + 1 + extra;
		for (; j < lines.size(); ++j) {
			const QString &l = lines.at(j);
			if (start.match(l).hasMatch())
				break;
			// A key whose tag ended in a line break goes on, unindented, as
			// `|UID`: part of the record, not its end.
			if (l.startsWith(QLatin1Char('|')))
				continue;
			if (!l.trimmed().isEmpty() && indent_of(l) <= record_indent)
				break;   // the record's block has ended
			const QString t = l.trimmed();
			if (t.startsWith(QLatin1String("when=")))
				n.when_ms = t.mid(5).toLongLong();
			if (t != QLatin1String("extras={"))
				continue;
			// The extras block: keys at one indentation, to the "}" one less.
			const int block = indent_of(l);
			int key_indent = -1;
			QString key, value;
			const auto take = [&]() {
				if (key.isEmpty())
					return;
				const typed_value v = value_of(value);
				n.redacted = n.redacted || v.redacted;
				if (key == QLatin1String("android.title"))
					n.title = v.value;
				else if (key == QLatin1String("android.text"))
					n.text = v.value;
				else if (key == QLatin1String("android.bigText"))
					n.big_text = v.value;
				else if (key == QLatin1String("android.subText"))
					n.sub_text = v.value;
				else if (key == QLatin1String("android.conversationTitle"))
					n.conversation = v.value;
				key.clear();
				value.clear();
			};
			for (++j; j < lines.size(); ++j) {
				const QString &e = lines.at(j);
				const int in = indent_of(e);
				if (e.trimmed() == QLatin1String("}") && in == block) {
					take();
					break;
				}
				if (key_indent < 0 && in > block)
					key_indent = in;
				const int eq = e.indexOf(QLatin1Char('='));
				if (in == key_indent && eq > in) {
					take();
					key = e.mid(in, eq - in);
					value = e.mid(eq + 1);
					continue;
				}
				notification_record::message msg;
				if (in > key_indent && key == QLatin1String("android.messages") && message_of(e, &msg)) {
					if (n.messages.size() < 50)
						n.messages << msg;
					continue;
				}
				if (key.isEmpty() || key == QLatin1String("android.messages"))
					continue;
				// A value with a line break carries on, unindented.
				value += QLatin1Char('\n') + e;
			}
		}
		i = j - 1;
		if (!n.key.isEmpty() && !keys.contains(n.key)) {
			keys.insert(n.key);
			out << n;
		}
	}
	return out;
}

// --- rules --------------------------------------------------------------------

namespace {

const QStringList k_fields{ QStringLiteral("app"), QStringLiteral("channel"), QStringLiteral("category"),
	                        QStringLiteral("from"), QStringLiteral("text") };

// Splits a rule into words, a "quoted phrase" or a /regex/ each one token.
// A regex runs to the last "/" before whitespace or the end, so a "/" inside
// one needs no escape when it is not followed by a space.
bool tokens_of(const QString &line, QStringList *out, QList<bool> *regex, QString *problem) {
	int i = 0;
	const int n = int(line.size());
	while (i < n) {
		while (i < n && line.at(i).isSpace())
			++i;
		if (i >= n)
			break;
		const QChar c = line.at(i);
		if (c == QLatin1Char('"')) {
			const int end = line.indexOf(QLatin1Char('"'), i + 1);
			if (end < 0) {
				*problem = QStringLiteral("a quote is not closed");
				return false;
			}
			*out << line.mid(i + 1, end - i - 1);
			*regex << false;
			i = end + 1;
		} else if (c == QLatin1Char('/')) {
			int end = -1;
			for (int k = i + 1; k < n; ++k)
				if (line.at(k) == QLatin1Char('/') && (k + 1 == n || line.at(k + 1).isSpace()))
					end = k;
			if (end < 0) {
				*problem = QStringLiteral("a /pattern/ is not closed");
				return false;
			}
			*out << line.mid(i + 1, end - i - 1);
			*regex << true;
			i = end + 1;
		} else {
			int end = i;
			while (end < n && !line.at(end).isSpace())
				++end;
			*out << line.mid(i, end - i);
			*regex << false;
			i = end;
		}
	}
	return true;
}

QRegularExpression glob_of(const QString &glob) {
	QString re = QRegularExpression::escape(glob);
	re.replace(QLatin1String("\\*"), QLatin1String(".*"));
	return QRegularExpression(QStringLiteral("^%1$").arg(re), QRegularExpression::CaseInsensitiveOption);
}

}  // namespace

notification_rules notification_rules::parse(const QString &text) {
	notification_rules out;
	const QStringList lines = text.split(QLatin1Char('\n'));
	for (int i = 0; i < lines.size() && out.rules.size() < 1000; ++i) {
		const QString &line = lines.at(i);
		const QString trimmed = line.trimmed();
		if (trimmed.isEmpty() || trimmed.startsWith(QLatin1Char('#')))
			continue;
		QStringList tokens;
		QList<bool> regex;
		QString problem;
		if (!tokens_of(line, &tokens, &regex, &problem)) {
			out.problems << QStringLiteral("line %1: %2").arg(i + 1).arg(problem);
			continue;
		}
		// A comment may follow a rule: a "#" where a field would be. In a
		// pattern's place it is the pattern, so `text #1` keeps its "#".
		for (int k = 1; k < tokens.size(); k += 2)
			if (!regex.at(k) && tokens.at(k).startsWith(QLatin1Char('#'))) {
				tokens = tokens.mid(0, k);
				regex = regex.mid(0, k);
				break;
			}
		notification_rule r;
		r.line = i + 1;
		r.source = trimmed;
		const QString act = tokens.value(0).toLower();
		if (act == QLatin1String("loud"))
			r.act = notification_rule::action::loud;
		else if (act == QLatin1String("leave"))
			r.act = notification_rule::action::leave;
		else if (act == QLatin1String("hide"))
			r.act = notification_rule::action::hide;
		else {
			out.problems << QStringLiteral("line %1: begins with \"%2\", not loud, leave or hide")
			                  .arg(i + 1).arg(tokens.value(0));
			continue;
		}
		if (tokens.size() < 3) {
			out.problems << QStringLiteral("line %1: wants a field and a pattern after \"%2\"")
			                  .arg(i + 1).arg(act);
			continue;
		}
		if (tokens.size() % 2 == 0) {
			out.problems << QStringLiteral("line %1: \"%2\" has no pattern after it")
			                  .arg(i + 1).arg(tokens.last());
			continue;
		}
		bool good = true;
		for (int k = 1; k + 1 < tokens.size() && good; k += 2) {
			notification_rule::test t;
			t.field = tokens.at(k).toLower();
			t.text = tokens.at(k + 1);
			t.regex = regex.at(k + 1);
			if (!k_fields.contains(t.field) || regex.at(k)) {
				out.problems << QStringLiteral("line %1: \"%2\" is not a field (app, channel, category, from, text)")
				                  .arg(i + 1).arg(tokens.at(k));
				good = false;
				break;
			}
			if (t.regex) {
				t.pattern = QRegularExpression(t.text, QRegularExpression::CaseInsensitiveOption);
				if (!t.pattern.isValid()) {
					out.problems << QStringLiteral("line %1: /%2/ is not a pattern: %3")
					                  .arg(i + 1).arg(t.text, t.pattern.errorString());
					good = false;
					break;
				}
			} else if (t.text.isEmpty()) {
				out.problems << QStringLiteral("line %1: an empty pattern").arg(i + 1);
				good = false;
				break;
			} else if (t.field == QLatin1String("app") || t.field == QLatin1String("channel")) {
				t.pattern = glob_of(t.text);
			}
			r.tests << t;
		}
		if (good)
			out.rules << r;
	}
	return out;
}

bool notification_rule::matches(const notification_record &n) const {
	for (const test &t : tests) {
		const auto has = [&t](const QString &s) {
			return t.regex ? t.pattern.match(s).hasMatch() : s.contains(t.text, Qt::CaseInsensitive);
		};
		bool ok = false;
		if (t.field == QLatin1String("app")) {
			ok = t.pattern.match(n.package).hasMatch();   // a glob or a regex, made at parse
		} else if (t.field == QLatin1String("channel")) {
			const QString full = n.package + QLatin1Char('/') + n.channel;
			ok = t.pattern.match(t.text.contains(QLatin1Char('/')) || t.regex ? full : n.channel).hasMatch();
		} else if (t.field == QLatin1String("category")) {
			ok = t.regex ? t.pattern.match(n.category).hasMatch()
			             : n.category.compare(t.text, Qt::CaseInsensitive) == 0;
		} else if (t.field == QLatin1String("from")) {
			for (const QString &s : n.senders())
				ok = ok || has(s);
		} else if (t.field == QLatin1String("text")) {
			ok = has(n.all_text());
		}
		if (!ok)
			return false;
	}
	return !tests.isEmpty();
}

// --- the filter ---------------------------------------------------------------

QStringList notification_filter::features(const notification_record &n) {
	QStringList f;
	if (!n.package.isEmpty())
		f << QStringLiteral("p:") + n.package;
	if (!n.channel.isEmpty())
		f << QStringLiteral("c:%1/%2").arg(n.package, n.channel);
	if (!n.category.isEmpty())
		f << QStringLiteral("k:") + n.category;
	for (const QString &s : n.senders())
		f << QStringLiteral("a:") + s.toLower();
	static const QRegularExpression word(QStringLiteral("[\\p{L}\\p{N}]+"));
	QSet<QString> seen;
	auto it = word.globalMatch(n.all_text().left(4000));
	while (it.hasNext() && seen.size() < 60) {
		const QString w = it.next().captured(0).toLower();
		bool digits = true;
		for (const QChar c : w)
			digits = digits && c.isDigit();
		const QString feature = digits ? QStringLiteral("w:#%1").arg(w.size())
		                               : (w.size() >= 3 ? QStringLiteral("w:") + w : QString());
		if (!feature.isEmpty() && !seen.contains(feature)) {
			seen.insert(feature);
			f << feature;
		}
	}
	return f;
}

namespace {

// The strongest of the rules that match, and the first written of those.
const notification_rule *strongest(const notification_rules &rules, const notification_record &n) {
	const notification_rule *best = nullptr;
	for (const notification_rule &r : rules.rules)
		if (r.matches(n) && (!best || r.act > best->act))
			best = &r;
	return best;
}

double tier(notification_rule::action a) {
	return a == notification_rule::action::loud ? 2 : a == notification_rule::action::leave ? 1 : 0;
}

QString quoted(const QString &s) {
	QString q = s;
	q.remove(QLatin1Char('"'));
	return QLatin1Char('"') + q + QLatin1Char('"');
}

}  // namespace

notification_verdict notification_filter::judge(const notification_record &n) const {
	using action = notification_rule::action;
	notification_verdict v;
	const notification_rule *rule = strongest(rules, n);
	const notification_rule *marked = strongest(m_mark_rules, n);
	// The person's file and their marks are one list for "positive wins":
	// the stronger decides, and of equals the file, which they wrote.
	const notification_rule *decides = rule;
	bool by_mark = false;
	if (marked && (!rule || marked->act > rule->act)) {
		decides = marked;
		by_mark = true;
	}

	const QStringList f = features(n);
	QStringList why_up, why_down;
	const double up = m_up.belief(f, m_background, m_background_total, &why_up);
	const double down = m_down.belief(f, m_background, m_background_total, &why_down);
	const double learned = (up < 0 ? 0 : up) - (down < 0 ? 0 : down);

	if (decides) {
		v.act = decides->act;
		v.reason = by_mark ? QStringLiteral("%1: %2")
		                       .arg(decides->act == action::loud ? QStringLiteral("highlighted")
		                                                        : QStringLiteral("banned"),
		                            decides->source)
		                   : QStringLiteral("rule on line %1: %2").arg(decides->line).arg(decides->source);
	} else if (up >= k_sure) {
		// **Positive wins**: a kind the person strengthened is never hidden,
		// whatever else was learned about it.
		v.reason = QStringLiteral("strengthened: ") + why_up.join(QStringLiteral(", "));
	} else if (down >= k_sure) {
		v.act = action::hide;
		v.reason = QStringLiteral("weakened: ") + why_down.join(QStringLiteral(", "));
	} else {
		v.reason = QStringLiteral("nothing says otherwise");
	}
	// A rule's hide still loses to a strengthening the learner is sure of.
	if (v.act == action::hide && decides && !by_mark && up >= k_sure) {
		v.act = action::leave;
		v.reason = QStringLiteral("strengthened, over ") + v.reason;
	}
	// **What cannot be dismissed cannot be hidden**: an ongoing notification
	// or a foreground service's stays in the shade whatever is decided, so
	// it is not claimed to be hidden.
	if (v.act == action::hide && n.ongoing) {
		v.act = action::leave;
		v.reason += QStringLiteral("; it is ongoing, which cannot be hidden");
	}
	v.rank = tier(v.act) + learned / 2;
	return v;
}

void notification_filter::observe(const notification_record &n) {
	for (const QString &f : features(n)) {
		if (!m_background.contains(f) && m_background.size() >= k_background_max)
			continue;
		++m_background[f];
		++m_background_total;
	}
}

QString notification_filter::scope_of(const notification_record &n, reach r, const QString &words) {
	const QString app = QStringLiteral("app ") + quoted(n.package);
	const QStringList from = n.senders();
	const QString by_channel = n.channel.isEmpty()
	  ? app : app + QStringLiteral(" channel ") + quoted(n.package + QLatin1Char('/') + n.channel);
	switch (r) {
	case reach::app:
		return app;
	case reach::channel:
		return by_channel;
	case reach::words:
		return words.trimmed().isEmpty() ? app : app + QStringLiteral(" text ") + quoted(words.trimmed());
	case reach::from:
	case reach::narrowest:
		break;
	}
	return from.isEmpty() ? by_channel : app + QStringLiteral(" from ") + quoted(from.first());
}

void notification_filter::set_marks(const QStringList &lines) {
	m_marks = lines.mid(qMax(0, int(lines.size()) - k_marks_max));
	m_mark_rules = notification_rules::parse(m_marks.join(QLatin1Char('\n')));
}

void notification_filter::unmark(const notification_record &n) {
	QStringList kept;
	for (const QString &l : std::as_const(m_marks)) {
		const notification_rules one = notification_rules::parse(l);
		if (one.rules.isEmpty() || !one.rules.first().matches(n))
			kept << l;
	}
	set_marks(kept);
}

namespace {

// The mark lines left once those with exactly this reach are taken out: a
// new mark replaces one of the same reach, and leaves wider and narrower
// ones alone -- a ban on the app and a highlight on one type of it are
// meant to stand together.
QStringList without_reach(const QStringList &marks, const QString &scope) {
	QStringList kept;
	for (const QString &l : marks)
		if (l.section(QLatin1Char(' '), 1) != scope)
			kept << l;
	return kept;
}

}  // namespace

void notification_filter::mark(const notification_record &n, notification_mark what, const QString &scope) {
	const QStringList f = features(n);
	switch (what) {
	case notification_mark::highlight:
	case notification_mark::ban: {
		const QString reach_text = scope.isEmpty() ? scope_of(n) : scope;
		QStringList lines = without_reach(m_marks, reach_text);
		lines << (what == notification_mark::highlight ? QStringLiteral("loud ") : QStringLiteral("hide ")) +
		           reach_text;
		set_marks(lines);
		// A decision is evidence as well, for notifications it does not reach.
		(what == notification_mark::highlight ? m_up : m_down).teach(f, true);
		(what == notification_mark::highlight ? m_down : m_up).teach(f, false);
		break;
	}
	case notification_mark::strengthen:
		m_up.teach(f, true);
		m_down.teach(f, false);
		break;
	case notification_mark::weaken:
		m_down.teach(f, true);
		m_up.teach(f, false);
		break;
	}
}

void notification_filter::seen(const notification_record &n, notification_seen what) {
	const QStringList f = features(n);
	if (what == notification_seen::opened)
		m_down.teach(f, false);
	else
		m_down.teach(f, true);
}

QJsonObject notification_filter::to_json() const {
	QJsonObject bg;
	for (auto it = m_background.cbegin(); it != m_background.cend(); ++it)
		bg.insert(it.key(), it.value());
	return QJsonObject{ { "marks", QJsonArray::fromStringList(m_marks) },
		                { "down", m_down.to_json() }, { "up", m_up.to_json() }, { "seen", bg } };
}

void notification_filter::from_json(const QJsonObject &o) {
	QStringList lines;
	for (const QJsonValue &v : o.value("marks").toArray())
		lines << v.toString().left(2000);
	set_marks(lines);
	m_down = feed_learner::from_json(o.value("down").toObject());
	m_up = feed_learner::from_json(o.value("up").toObject());
	m_background.clear();
	m_background_total = 0;
	const QJsonObject bg = o.value("seen").toObject();
	for (auto it = bg.begin(); it != bg.end() && m_background.size() < k_background_max; ++it) {
		const int c = qMax(0, it.value().toInt());
		if (c > 0) {
			m_background.insert(it.key(), c);
			m_background_total += c;
		}
	}
}

// --- the history ------------------------------------------------------------

namespace {

QString id_of(const notification_record &n) {
	const QByteArray h = QCryptographicHash::hash((n.key + QLatin1Char('@') + QString::number(n.when_ms)).toUtf8(),
	                                              QCryptographicHash::Sha256);
	return QString::fromLatin1(h.toHex().left(8));
}

}  // namespace

bool notification_history::add(const notification_record &n, qint64 seen_ms) {
	const QString id = id_of(n);
	if (m_ids.contains(id))
		return false;
	m_entries << notification_entry{ n, seen_ms, id };
	m_ids.insert(id);
	while (m_entries.size() > k_max)
		m_ids.remove(m_entries.takeFirst().id);
	return true;
}

const notification_entry *notification_history::find(const QString &id) const {
	for (const notification_entry &e : m_entries)
		if (e.id == id)
			return &e;
	return nullptr;
}

QJsonArray notification_history::to_json() const {
	QJsonArray a;
	for (const notification_entry &e : m_entries) {
		QJsonObject o = e.record.to_json();
		o.insert("seen", double(e.seen_ms));
		a.append(o);
	}
	return a;
}

void notification_history::from_json(const QJsonArray &a) {
	m_entries.clear();
	m_ids.clear();
	for (const QJsonValue &v : a) {
		const QJsonObject o = v.toObject();
		add(notification_record::from_json(o), qint64(o.value("seen").toDouble()));
	}
}

// --- the search -------------------------------------------------------------

notification_query notification_query::parse(const QString &text) {
	notification_query q;
	static const QStringList fields{ "app", "channel", "category", "from", "is", "after", "before" };
	int i = 0;
	const int n = int(text.size());
	while (i < n) {
		while (i < n && text.at(i).isSpace())
			++i;
		if (i >= n)
			break;
		term t;
		if (text.at(i) == QLatin1Char('-')) {
			t.negate = true;
			++i;
		}
		// field:value, field:"a phrase", "a phrase", or a word
		int colon = -1;
		for (int k = i; k < n && !text.at(k).isSpace() && text.at(k) != QLatin1Char('"'); ++k)
			if (text.at(k) == QLatin1Char(':')) {
				colon = k;
				break;
			}
		if (colon > i && fields.contains(text.mid(i, colon - i).toLower())) {
			t.field = text.mid(i, colon - i).toLower();
			i = colon + 1;
		}
		if (i < n && text.at(i) == QLatin1Char('"')) {
			const int end = text.indexOf(QLatin1Char('"'), i + 1);
			t.value = text.mid(i + 1, (end < 0 ? n : end) - i - 1);
			i = end < 0 ? n : end + 1;
		} else {
			int end = i;
			while (end < n && !text.at(end).isSpace())
				++end;
			t.value = text.mid(i, end - i);
			i = end;
		}
		if (t.value.isEmpty()) {
			q.problems << QStringLiteral("\"%1:\" has nothing after it").arg(t.field);
			continue;
		}
		if (t.field == QLatin1String("after") || t.field == QLatin1String("before")) {
			t.date = QDate::fromString(t.value, Qt::ISODate);
			if (!t.date.isValid()) {
				q.problems << QStringLiteral("%1:%2 is not a date like 2026-12-01").arg(t.field, t.value);
				continue;
			}
		}
		static const QStringList states{ "loud", "hidden", "left", "ongoing", "marked" };
		if (t.field == QLatin1String("is") && !states.contains(t.value.toLower())) {
			q.problems << QStringLiteral("is:%1 is not one of %2").arg(t.value, states.join(QStringLiteral(", ")));
			continue;
		}
		q.terms << t;
	}
	return q;
}

bool notification_query::matches(const notification_entry &e, const notification_filter &f) const {
	const notification_record &n = e.record;
	for (const term &t : terms) {
		bool ok = false;
		const auto has = [&t](const QString &s) { return s.contains(t.value, Qt::CaseInsensitive); };
		if (t.field.isEmpty()) {
			ok = has(n.all_text()) || has(n.package);
		} else if (t.field == QLatin1String("app")) {
			ok = has(n.package);
		} else if (t.field == QLatin1String("channel")) {
			ok = has(n.channel);
		} else if (t.field == QLatin1String("category")) {
			ok = has(n.category);
		} else if (t.field == QLatin1String("from")) {
			for (const QString &s : n.senders())
				ok = ok || has(s);
		} else if (t.field == QLatin1String("after") || t.field == QLatin1String("before")) {
			const QDate d = QDateTime::fromMSecsSinceEpoch(n.when_ms ? n.when_ms : e.seen_ms).date();
			ok = t.field == QLatin1String("after") ? d >= t.date : d < t.date;
		} else if (t.field == QLatin1String("is")) {
			const QString s = t.value.toLower();
			if (s == QLatin1String("ongoing")) {
				ok = n.ongoing;
			} else if (s == QLatin1String("marked")) {
				ok = f.judge(n).reason.startsWith(QLatin1String("highlighted")) ||
				     f.judge(n).reason.startsWith(QLatin1String("banned"));
			} else {
				const notification_rule::action a = f.judge(n).act;
				ok = (s == QLatin1String("loud") && a == notification_rule::action::loud) ||
				     (s == QLatin1String("hidden") && a == notification_rule::action::hide) ||
				     (s == QLatin1String("left") && a == notification_rule::action::leave);
			}
		}
		if (ok == t.negate)
			return false;
	}
	return true;
}

// --- the commands -----------------------------------------------------------

namespace {

QString data_path(const QString &name) {
	if (QCoreApplication::applicationName().isEmpty() ||
	    QCoreApplication::applicationName() == QLatin1String("hydra"))
		QCoreApplication::setApplicationName(QStringLiteral("Hydra"));
	return QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)).filePath(name);
}

bool load_rules(const QString &path, bool named, notification_filter *f) {
	QFile r(path);
	if (!r.open(QIODevice::ReadOnly)) {
		if (named) {
			std::fprintf(stderr, "hydra: cannot read the rules in %s\n", qPrintable(path));
			return false;
		}
		return true;   // no rules of the person's yet
	}
	f->rules = notification_rules::parse(QString::fromUtf8(r.read(1 << 20)));
	for (const QString &p : std::as_const(f->rules.problems))
		std::fprintf(stderr, "%s: %s\n", qPrintable(path), qPrintable(p));
	return true;
}

bool load_state(const QString &path, notification_filter *f, notification_history *h) {
	QFile in(path);
	if (!in.exists())
		return true;
	if (!in.open(QIODevice::ReadOnly)) {
		std::fprintf(stderr, "hydra: cannot read %s\n", qPrintable(path));
		return false;
	}
	const QJsonObject o = QJsonDocument::fromJson(in.readAll()).object();
	f->from_json(o.value("filter").toObject());
	h->from_json(o.value("history").toArray());
	return true;
}

bool save_state(const QString &path, const notification_filter &f, const notification_history &h) {
	QDir().mkpath(QFileInfo(path).absolutePath());
	QSaveFile out(path);
	if (!out.open(QIODevice::WriteOnly)) {
		std::fprintf(stderr, "hydra: cannot write %s\n", qPrintable(path));
		return false;
	}
	out.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
	const QJsonObject o{ { "version", 1 }, { "filter", f.to_json() }, { "history", h.to_json() } };
	out.write(QJsonDocument(o).toJson(QJsonDocument::Compact));
	return out.commit();
}

const char *word_of(notification_rule::action a) {
	return a == notification_rule::action::loud ? "loud" : a == notification_rule::action::hide ? "hide" : "leave";
}

QString summary_of(const notification_record &n) {
	QString what = n.title;
	const QString body = (n.messages.isEmpty() ? n.text : n.messages.last().text).simplified();
	if (!body.isEmpty())
		what += (what.isEmpty() ? QString() : QStringLiteral(": ")) + body;
	return what.simplified();
}

}  // namespace

int notification_command(const QStringList &args) {
	const QString command = args.value(0);
	QString rules_path = data_path(QStringLiteral("notification-rules.txt"));
	bool rules_named = false, keep = false;
	QStringList rest;
	for (int i = 1; i < args.size(); ++i) {
		if (args.at(i) == QLatin1String("--rules") && i + 1 < args.size()) {
			rules_path = args.at(++i);
			rules_named = true;
		} else if (args.at(i) == QLatin1String("--keep")) {
			keep = true;
		} else {
			rest << args.at(i);
		}
	}
	const QString state_path = data_path(QStringLiteral("notifications.json"));
	notification_filter f;
	notification_history h;
	if (!load_rules(rules_path, rules_named, &f) || !load_state(state_path, &f, &h))
		return 2;

	if (command == QLatin1String("--sort-notifications")) {
		QFile in;
		if (!in.open(stdin, QIODevice::ReadOnly))
			return 1;
		// A phone's whole dump is a few MB; 64 MB is past any real one.
		const QList<notification_record> got =
		  notification_dump::parse(QString::fromUtf8(in.read(64 << 20)));
		const qint64 now = QDateTime::currentMSecsSinceEpoch();
		int withheld = 0, added = 0;
		for (const notification_record &n : got) {
			withheld += n.redacted ? 1 : 0;
			const notification_verdict v = f.judge(n);
			std::printf("%-5s  %-32s  %-50s  %s\n", word_of(v.act), qPrintable(n.package),
			            qPrintable(summary_of(n).left(50)), qPrintable(v.reason));
			if (keep && h.add(n, now)) {
				f.observe(n);
				++added;
			}
		}
		if (withheld > 0)
			std::fprintf(stderr, "hydra: %d notification(s) had their text withheld: "
			                     "run dumpsys with --noredact\n", withheld);
		if (got.isEmpty()) {
			std::fprintf(stderr, "hydra: no notification in the input -- "
			                     "adb shell dumpsys notification --noredact | hydra --sort-notifications\n");
			return 1;
		}
		if (keep) {
			if (!save_state(state_path, f, h))
				return 2;
			std::fprintf(stderr, "hydra: %d new, %d kept in all\n", added, int(h.entries().size()));
		}
		return 0;
	}

	if (command == QLatin1String("--notifications")) {
		const notification_query q = notification_query::parse(rest.join(QLatin1Char(' ')));
		for (const QString &p : q.problems)
			std::fprintf(stderr, "hydra: %s\n", qPrintable(p));
		if (!q.problems.isEmpty())
			return 2;
		int shown = 0;
		const QList<notification_entry> &all = h.entries();
		for (auto it = all.crbegin(); it != all.crend(); ++it) {   // newest first
			if (!q.matches(*it, f))
				continue;
			const notification_verdict v = f.judge(it->record);
			const qint64 when = it->record.when_ms ? it->record.when_ms : it->seen_ms;
			std::printf("%s  %s  %-5s  %-28s  %-44s  %s\n", qPrintable(it->id),
			            qPrintable(QDateTime::fromMSecsSinceEpoch(when).toString(QStringLiteral("yyyy-MM-dd HH:mm"))),
			            word_of(v.act), qPrintable(it->record.package.left(28)),
			            qPrintable(summary_of(it->record).left(44)), qPrintable(v.reason));
			++shown;
		}
		return shown > 0 ? 0 : 1;
	}

	if (command == QLatin1String("--mark-notification")) {
		const notification_entry *e = h.find(rest.value(0));
		const QString what = rest.value(1).toLower();
		static const QStringList words{ "highlight", "strengthen", "weaken", "ban", "unmark" };
		if (!e || !words.contains(what)) {
			std::fprintf(stderr, "usage: hydra --mark-notification ID highlight|strengthen|weaken|ban|unmark "
			                     "[app|channel|from|WORDS] (the ID from hydra --notifications)\n");
			return 2;
		}
		// How far: `app`, `channel`, `from`, or the words that make it the
		// type; none for the narrowest.
		const QString how = rest.value(2);
		const QString scope =
		  how.isEmpty() ? QString()
		  : how == QLatin1String("app") ? notification_filter::scope_of(e->record, notification_filter::reach::app)
		  : how == QLatin1String("channel")
		    ? notification_filter::scope_of(e->record, notification_filter::reach::channel)
		  : how == QLatin1String("from") ? notification_filter::scope_of(e->record, notification_filter::reach::from)
		    : notification_filter::scope_of(e->record, notification_filter::reach::words,
		                                    rest.mid(2).join(QLatin1Char(' ')));
		if (what == QLatin1String("unmark"))
			f.unmark(e->record);
		else
			f.mark(e->record,
			       what == QLatin1String("highlight") ? notification_mark::highlight
			       : what == QLatin1String("strengthen") ? notification_mark::strengthen
			       : what == QLatin1String("weaken") ? notification_mark::weaken
			                                         : notification_mark::ban,
			       scope);
		if (!save_state(state_path, f, h))
			return 2;
		const notification_verdict v = f.judge(e->record);
		std::printf("%s now %s: %s\n", qPrintable(e->id), word_of(v.act), qPrintable(v.reason));
		return 0;
	}
	return 2;
}
