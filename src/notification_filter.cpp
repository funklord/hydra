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

#include <sys/stat.h>

// --- the record -------------------------------------------------------------

bool notification_record::from_person() const {
	static const QStringList kinds{ QStringLiteral("msg"), QStringLiteral("email"), QStringLiteral("call"),
		                            QStringLiteral("social") };
	return !messages.isEmpty() || !conversation.isEmpty() || kinds.contains(category) ||
	       style == QLatin1String("MessagingStyle");
}

bool notification_record::is_status() const {
	static const QStringList kinds{ QStringLiteral("transport"),  QStringLiteral("progress"),
		                            QStringLiteral("service"),    QStringLiteral("status"),
		                            QStringLiteral("sys"),        QStringLiteral("navigation"),
		                            QStringLiteral("stopwatch"),  QStringLiteral("workout"),
		                            QStringLiteral("location_sharing") };
	if (from_person())
		return false;
	return style.contains(QLatin1String("Media")) || style == QLatin1String("ProgressStyle") ||
	       kinds.contains(category);
}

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
	if (!app.isEmpty())
		o.insert("app", app);
	if (!style.isEmpty())
		o.insert("style", style);
	return o;
}

// No length is cut here: what bounds a notification is the platform's, a
// transaction between processes of about 1 MB, and the history is to keep
// what was sent (holder, 2026-12-10: "no arbitrary limits").
notification_record notification_record::from_json(const QJsonObject &o) {
	const auto str = [&o](const char *k) { return o.value(QLatin1String(k)).toString(); };
	notification_record n;
	n.key          = str("key");
	n.package      = str("package");
	n.app          = str("app");
	n.style        = str("style");
	n.channel      = str("channel");
	n.category     = str("category");
	n.title        = str("title");
	n.text         = str("text");
	n.big_text     = str("big_text");
	n.sub_text     = str("sub_text");
	n.conversation = str("conversation");
	for (const QJsonValue &v : o.value("messages").toArray()) {
		const QJsonObject m = v.toObject();
		n.messages << message{ m.value("from").toString(), m.value("text").toString() };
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
				else if (key == QLatin1String("android.template"))
					n.style = v.value.mid(qMax(v.value.lastIndexOf(QLatin1Char('$')),
					                           v.value.lastIndexOf(QLatin1Char('.'))) + 1);
				else if (key == QLatin1String("android.mediaSession") && n.style.isEmpty())
					n.style = QStringLiteral("MediaStyle");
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

// `forget 30d app:shop`: an age or a size, then a search.
bool forget_of(const QString &line, notification_forget *out, QString *problem) {
	const QString rest = line.simplified().section(QLatin1Char(' '), 1);
	const QString amount = rest.section(QLatin1Char(' '), 0, 0);
	out->query = rest.section(QLatin1Char(' '), 1).trimmed();
	static const QRegularExpression age(QStringLiteral("^(\\d+)(h|d|w|y)$"),
	                                    QRegularExpression::CaseInsensitiveOption);
	static const QRegularExpression size(QStringLiteral("^(\\d+)(KB|MB|GB|TB)$"),
	                                     QRegularExpression::CaseInsensitiveOption);
	const QRegularExpressionMatch a = age.match(amount), z = size.match(amount);
	if (a.hasMatch()) {
		static const QHash<QString, qint64> unit{ { "h", 3600000LL }, { "d", 86400000LL },
			                                      { "w", 7 * 86400000LL }, { "y", 365 * 86400000LL } };
		out->age_ms = a.captured(1).toLongLong() * unit.value(a.captured(2).toLower());
	} else if (z.hasMatch()) {
		static const QHash<QString, qint64> unit{ { "kb", 1LL << 10 }, { "mb", 1LL << 20 },
			                                      { "gb", 1LL << 30 }, { "tb", 1LL << 40 } };
		out->bytes = z.captured(1).toLongLong() * unit.value(z.captured(2).toLower());
	} else {
		*problem = QStringLiteral("forget wants an age like 90d or a size like 2GB, then a search");
		return false;
	}
	const notification_query q = notification_query::parse(out->query);
	if (!q.problems.isEmpty()) {
		*problem = q.problems.join(QStringLiteral("; "));
		return false;
	}
	return true;
}

}  // namespace

QString notification_alert_words(int alert) {
	if (alert == k_notification_alert_highlight)
		return QStringLiteral("highlight");
	if (alert == k_notification_alert_audible)
		return QStringLiteral("audible");
	QStringList w;
	if (alert & notification_alert_tone)
		w << QStringLiteral("tone");
	if (alert & notification_alert_chime)
		w << QStringLiteral("chime");
	if (alert & notification_alert_vibrate)
		w << QStringLiteral("vibrate");
	if (alert & notification_alert_torch)
		w << QStringLiteral("torch");
	if (alert & notification_alert_screen)
		w << QStringLiteral("screen");
	return w.isEmpty() ? QStringLiteral("quiet") : w.join(QLatin1Char(' '));
}

bool notification_alert_word(const QString &word, int *flag) {
	const QString w = word.toLower();
	if (w == QLatin1String("highlight"))
		*flag = k_notification_alert_highlight;
	else if (w == QLatin1String("audible"))
		*flag = k_notification_alert_audible;
	else if (w == QLatin1String("torch"))
		*flag = notification_alert_torch;
	else if (w == QLatin1String("tone") || w == QLatin1String("alarm"))
		*flag = notification_alert_tone;
	else if (w == QLatin1String("chime"))
		*flag = notification_alert_chime;
	else if (w == QLatin1String("vibrate"))
		*flag = notification_alert_vibrate;
	else if (w == QLatin1String("screen"))
		*flag = notification_alert_screen;
	else if (w == QLatin1String("quiet"))
		*flag = 0;
	else
		return false;
	return true;
}

notification_rules notification_rules::parse(const QString &text) {
	notification_rules out;
	const QStringList lines = text.split(QLatin1Char('\n'));
	for (int i = 0; i < lines.size(); ++i) {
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
		const QString first = tokens.value(0).toLower();
		if (first == QLatin1String("alert")) {
			int alert = 0;
			bool good = tokens.size() > 1;
			for (int k = 1; k < tokens.size() && good; ++k) {
				if (!regex.at(k) && tokens.at(k).startsWith(QLatin1Char('#')))
					break;
				int flag = 0;
				if (regex.at(k) || !notification_alert_word(tokens.at(k), &flag)) {
					out.problems << QStringLiteral("line %1: \"%2\" is not highlight, audible, tone, chime, vibrate, torch, "
					                                 "screen or quiet")
					                  .arg(i + 1).arg(tokens.at(k));
					good = false;
				}
				alert |= flag;
			}
			if (tokens.size() == 1)
				out.problems << QStringLiteral("line %1: wants highlight, audible or the effects (tone, chime, vibrate, "
				                                 "torch, screen) after \"alert\"")
				                  .arg(i + 1);
			if (good) {
				out.alert = alert;
				out.alert_line = i + 1;
			}
			continue;
		}
		// What a loud one does, right after the word: `loud alarm app ...`.
		// No field is called by any of the alert's words, so the words
		// cannot be taken for one.
		int alert = -1;
		if (first == QLatin1String("loud"))
			while (tokens.size() > 1 && !regex.at(1)) {
				int flag = 0;
				if (!notification_alert_word(tokens.at(1), &flag))
					break;
				alert = (alert < 0 ? 0 : alert) | flag;
				tokens.removeAt(1);
				regex.removeAt(1);
			}
		// A comment may follow a rule: a "#" where a field would be. In a
		// pattern's place it is the pattern, so `text #1` keeps its "#".
		for (int k = 1; k < tokens.size(); k += 2)
			if (!regex.at(k) && tokens.at(k).startsWith(QLatin1Char('#'))) {
				tokens = tokens.mid(0, k);
				regex = regex.mid(0, k);
				break;
			}
		if (tokens.value(0).toLower() == QLatin1String("forget")) {
			QString problem;
			notification_forget fg;
			fg.line = i + 1;
			fg.source = trimmed;
			if (!forget_of(trimmed, &fg, &problem))
				out.problems << QStringLiteral("line %1: %2").arg(i + 1).arg(problem);
			else
				out.forgets << fg;
			continue;
		}
		notification_rule r;
		r.line = i + 1;
		r.source = trimmed;
		r.alert = alert;
		const QString act = tokens.value(0).toLower();
		if (act == QLatin1String("group")) {
			// `group NAME tests...`: the name, then a rule's tests.
			if (tokens.size() < 2 || regex.value(1) || tokens.at(1).trimmed().isEmpty()) {
				out.problems << QStringLiteral("line %1: wants a name after \"group\"").arg(i + 1);
				continue;
			}
			r.group = tokens.at(1).trimmed();
			tokens.removeAt(1);
			regex.removeAt(1);
		} else if (act == QLatin1String("loud"))
			r.act = notification_rule::action::loud;
		else if (act == QLatin1String("leave"))
			r.act = notification_rule::action::leave;
		else if (act == QLatin1String("hide"))
			r.act = notification_rule::action::hide;
		else {
			out.problems << QStringLiteral("line %1: begins with \"%2\", not loud, leave, hide, group, alert or forget")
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
			(r.group.isEmpty() ? out.rules : out.groups) << r;
	}
	return out;
}

QString notification_rules::group_of(const notification_record &n) const {
	for (const notification_rule &g : groups)
		if (g.matches(n))
			return g.group;
	return QString();
}

QStringList notification_rules::group_names() const {
	QStringList out;
	for (const notification_rule &g : groups)
		if (!out.contains(g.group))
			out << g.group;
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
	auto it = word.globalMatch(n.all_text());
	while (it.hasNext()) {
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
	const double swiped = m_swiped.belief(f, m_background, m_background_total);
	const double learned = (up < 0 ? 0 : up) - (down < 0 ? 0 : down) - (swiped < 0 ? 0 : swiped) / 2;

	if (decides) {
		v.act = decides->act;
		if (v.act == action::loud)
			v.alert = decides->alert >= 0 ? decides->alert : rules.alert;
		v.reason = by_mark ? QStringLiteral("%1: %2")
		                       .arg(decides->act == action::loud  ? QStringLiteral("highlighted")
		                            : decides->act == action::leave ? QStringLiteral("shown")
		                                                            : QStringLiteral("banned"),
		                            decides->source)
		                   : QStringLiteral("rule on line %1: %2").arg(decides->line).arg(decides->source);
	} else {
		v.reason = QStringLiteral("nothing says otherwise");
	}
	// **What was learned moves it a tier, once sure** (holder, 2026-12-15:
	// "build strengthen and weaken stepping through the tiers"). The tiers,
	// lowest first: hidden, left (shown silently, on a phone whose own
	// notification sound is off), audible, highlight (#notification-tiers).
	// Strengthen steps one up and Weaken one down, from what a rule
	// decides, or from left where nothing does; **positive wins**, so a
	// kind both learners are sure of steps up. A mark of the person's own is
	// their explicit word, and is not moved.
	if (!by_mark && (up >= k_sure || down >= k_sure)) {
		const bool raise = up >= k_sure;
		// A loud one with any of the highlight's effects is a highlight; a
		// chime and a buzz, or nothing at all on the phone, is audible.
		const int highlight_effects = notification_alert_tone | notification_alert_torch | notification_alert_screen;
		const int was = v.act == action::hide ? 0
		              : v.act == action::leave ? 1
		              : (v.alert & highlight_effects) ? 3 : 2;
		const int now = qBound(0, was + (raise ? 1 : -1), 3);
		if (now != was) {
			static const char *const names[] = { "hidden", "left silent", "audible", "highlighted" };
			const QString over = decides ? QStringLiteral(" (over ") + v.reason + QLatin1Char(')') : QString();
			v.act = now == 0 ? action::hide : now == 1 ? action::leave : action::loud;
			v.alert = now == 3 ? (decides && was == 3 ? v.alert : rules.alert)
			        : now == 2 ? k_notification_alert_audible : 0;
			v.reason = QStringLiteral("%1, so %2: %3%4")
			             .arg(raise ? QStringLiteral("strengthened") : QStringLiteral("weakened"),
			                  QLatin1String(names[now]),
			                  (raise ? why_up : why_down).join(QStringLiteral(", ")), over);
		}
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
		return from.isEmpty() ? by_channel : app + QStringLiteral(" from ") + quoted(from.first());
	case reach::narrowest:
		break;
	}
	if (!from.isEmpty())
		return app + QStringLiteral(" from ") + quoted(from.first());
	// **Like this one, where nobody sent it: its channel and its title**
	// (holder, 2026-12-15: "highlight only certain restaurants on Too Good
	// To Go"). The channel alone was every restaurant. A title with a
	// number in it is a count or a time that will not come again, so such a
	// one stays the channel's.
	static const QRegularExpression digit(QStringLiteral("\\d"));
	const QString title = n.title.simplified();
	if (title.isEmpty() || title.contains(digit))
		return by_channel;
	return by_channel + QStringLiteral(" text ") + quoted(title);
}

void notification_filter::set_marks(const QStringList &lines) {
	m_marks = lines;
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
	unmark_noise(n);
	unmark_varies(n);
	const QStringList f = features(n);
	for (feed_learner *l : { &m_up, &m_down, &m_swiped }) {
		// Bounded by the examples it holds: each pass takes one away.
		for (int left = l->examples(true); left > 0; --left) {
			if (l->belief(f, m_background, m_background_total) < k_sure)
				break;
			l->untrain(f, true);
		}
	}
}

void notification_filter::set_noise(const QStringList &lines) {
	m_noise = lines;
	QStringList as_rules;
	for (const QString &l : lines)
		as_rules << QStringLiteral("leave ") + l;
	m_noise_rules = notification_rules::parse(as_rules.join(QLatin1Char('\n')));
}

bool notification_filter::is_noise(const notification_record &n) const {
	if (n.ongoing)
		return true;
	for (const notification_rule &r : m_noise_rules.rules)
		if (r.matches(n))
			return true;
	return false;
}

void notification_filter::mark_noise(const notification_record &n, const QString &scope) {
	const QString reach_text = scope.isEmpty() ? scope_of(n) : scope;
	QStringList lines = m_noise;
	lines.removeAll(reach_text);
	lines << reach_text;
	set_noise(lines);
}

void notification_filter::mark_varies(const notification_record &n, const QString &scope) {
	// Not "like this one": what varies is what differs between copies, so
	// the narrowest that can hold several is the channel.
	const QString reach_text = scope.isEmpty() ? scope_of(n, reach::channel) : scope;
	m_varies.removeAll(reach_text);
	m_varies << reach_text;
}

void notification_filter::unmark_varies(const notification_record &n) {
	QStringList kept;
	for (const QString &l : std::as_const(m_varies)) {
		const notification_rules one = notification_rules::parse(QStringLiteral("leave ") + l);
		if (one.rules.isEmpty() || !one.rules.first().matches(n))
			kept << l;
	}
	m_varies = kept;
}

void notification_filter::unmark_noise(const notification_record &n) {
	QStringList kept;
	for (const QString &l : std::as_const(m_noise)) {
		const notification_rules one = notification_rules::parse(QStringLiteral("leave ") + l);
		if (one.rules.isEmpty() || !one.rules.first().matches(n))
			kept << l;
	}
	set_noise(kept);
}

namespace {

// The mark lines left once those with exactly this reach are taken out: a
// new mark replaces one of the same reach, and leaves wider and narrower
// ones alone -- a ban on the app and a highlight on one type of it are
// meant to stand together.
// A mark's reach: what follows its action and the alert's words, so a
// highlight and an audible mark at the same reach replace each other.
QString reach_of_mark(const QString &line) {
	QStringList w = line.split(QLatin1Char(' '));
	if (!w.isEmpty())
		w.removeFirst();
	int flag = 0;
	while (!w.isEmpty() && notification_alert_word(w.first(), &flag))
		w.removeFirst();
	return w.join(QLatin1Char(' '));
}

QStringList without_reach(const QStringList &marks, const QString &scope) {
	QStringList kept;
	for (const QString &l : marks)
		if (reach_of_mark(l) != scope)
			kept << l;
	return kept;
}

}  // namespace

void notification_filter::mark(const notification_record &n, notification_mark what, const QString &scope) {
	const QStringList f = features(n);
	switch (what) {
	case notification_mark::highlight:
	case notification_mark::audible:
	case notification_mark::show:
	case notification_mark::ban: {
		const QString reach_text = scope.isEmpty() ? scope_of(n) : scope;
		QStringList lines = without_reach(m_marks, reach_text);
		const bool up = what != notification_mark::ban;
		// A highlight follows the file's `alert` line; an audible one says so.
		// Shown: a `leave` of the person's own, which wins over a hide rule
		// and is not moved by what was learned (holder, 2026-12-15: the
		// window's tiers as its buttons).
		lines << (what == notification_mark::highlight ? QStringLiteral("loud ")
		          : what == notification_mark::audible ? QStringLiteral("loud audible ")
		          : what == notification_mark::show    ? QStringLiteral("leave ")
		                                               : QStringLiteral("hide ")) +
		           reach_text;
		set_marks(lines);
		// **A decision teaches nothing** (2026-12-15). It once counted as
		// evidence for the kinds it does not reach; since what was learned
		// moves a kind a tier (#notification-tiers), highlighting one
		// restaurant made the learner sure of the app, and the others went
		// up to audible -- the opposite of the holder's "highlight only
		// certain restaurants". Only More and Less like this teach.
		(void)up;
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
	if (what == notification_seen::opened) {
		m_down.teach(f, false);
		m_swiped.teach(f, false);
	} else {
		m_swiped.teach(f, true);
	}
}

QJsonObject notification_filter::to_json() const {
	QJsonObject bg;
	for (auto it = m_background.cbegin(); it != m_background.cend(); ++it)
		bg.insert(it.key(), it.value());
	return QJsonObject{ { "marks", QJsonArray::fromStringList(m_marks) },
		                { "noise", QJsonArray::fromStringList(m_noise) },
		                { "varies", QJsonArray::fromStringList(m_varies) },
		                { "down", m_down.to_json() }, { "up", m_up.to_json() },
		                { "swiped", m_swiped.to_json() }, { "seen", bg } };
}

void notification_filter::from_json(const QJsonObject &o) {
	QStringList lines;
	for (const QJsonValue &v : o.value("marks").toArray())
		lines << v.toString();
	set_marks(lines);
	QStringList noise;
	for (const QJsonValue &v : o.value("noise").toArray())
		noise << v.toString();
	set_noise(noise);
	m_varies.clear();
	for (const QJsonValue &v : o.value("varies").toArray())
		m_varies << v.toString();
	m_down = feed_learner::from_json(o.value("down").toObject());
	m_up = feed_learner::from_json(o.value("up").toObject());
	m_swiped = feed_learner::from_json(o.value("swiped").toObject());
	m_background.clear();
	m_background_total = 0;
	const QJsonObject bg = o.value("seen").toObject();
	for (auto it = bg.begin(); it != bg.end(); ++it) {
		const int c = qMax(0, it.value().toInt());
		if (c > 0) {
			m_background.insert(it.key(), c);
			m_background_total += c;
		}
	}
}

// --- the history ------------------------------------------------------------

namespace {

qint64 posted(const notification_record &n, qint64 now_ms) {
	return n.when_ms ? n.when_ms : now_ms;
}

QByteArray line_of(const QJsonObject &o) {
	return QJsonDocument(o).toJson(QJsonDocument::Compact) + '\n';
}

QJsonArray times_of(const QList<qint64> &t) {
	QJsonArray a;
	for (const qint64 v : t)
		a.append(double(v));
	return a;
}

}  // namespace

// **An ongoing notification is one entry, whatever its text does.** A
// download, a recording or navigation rewrites its text with every step
// ("45%", "1.2 km"), and by content each step was an entry of its own and
// a save of the state: a hundred for one download. It cannot be hidden or
// marked, so what the history needs is that it happened -- its app,
// channel and title, the text it first had -- and it adds no time while it
// stays posted.
namespace {

// A run of digits, with the separators a time, a size or a price puts in
// it: "12:05", "1.5", "1,299".
const QRegularExpression &number_pattern() {
	static const QRegularExpression re(QStringLiteral("\\d+(?:[.,:]\\d+)*"));
	return re;
}

QString masked(QString s) {
	return s.replace(number_pattern(), QStringLiteral("#"));
}

// The fields a variable is read from and put back into, in their order.
QList<QString notification_record::*> variable_fields() {
	return { &notification_record::title, &notification_record::text, &notification_record::big_text,
		     &notification_record::sub_text, &notification_record::conversation };
}

QJsonArray values_of(const QList<QStringList> &v) {
	QJsonArray a;
	for (const QStringList &one : v)
		a.append(QJsonArray::fromStringList(one));
	return a;
}

// **Where a copy's variables are in the file**: "v" for numbers, "w" for
// a status's whole fields. Kept apart, because a history written before
// a player's notifications were statuses holds their numbers under "v",
// and read as whole fields they would put a number where a title was.
QLatin1String values_key(bool status) {
	return status ? QLatin1String("w") : QLatin1String("v");
}

QStringList strings_of(const QJsonValue &v) {
	QStringList out;
	for (const QJsonValue &x : v.toArray())
		out << x.toString();
	return out;
}

}  // namespace

QStringList notification_history::variables_of(const notification_record &n, bool status) {
	QStringList out;
	if (status) {
		for (QString notification_record::*f : variable_fields())
			out << n.*f;
		return out;
	}
	for (QString notification_record::*f : variable_fields()) {
		auto it = number_pattern().globalMatch(n.*f);
		while (it.hasNext())
			out << it.next().captured();
	}
	return out;
}

notification_record notification_entry::record_at(int i) const {
	if (i < 0 || i >= values.size())
		return record;
	const QStringList &v = values.at(i);
	notification_record r = record;
	if (status) {
		const QList<QString notification_record::*> fields = variable_fields();
		for (int f = 0; f < fields.size() && f < v.size(); ++f)
			r.*fields.at(f) = v.at(f);
		return r;
	}
	int k = 0;
	for (QString notification_record::*f : variable_fields()) {
		QString out;
		const QString &in = record.*f;
		int from = 0;
		auto it = number_pattern().globalMatch(in);
		while (it.hasNext()) {
			const QRegularExpressionMatch m = it.next();
			out += in.mid(from, m.capturedStart() - from);
			out += k < v.size() ? v.at(k) : m.captured();
			++k;
			from = m.capturedEnd();
		}
		out += in.mid(from);
		r.*f = out;
	}
	return r;
}

bool notification_entry::varies() const {
	for (const QStringList &v : values)
		if (v != values.first())
			return true;
	return false;
}

// A time, and the numbers it had, into an entry: a time it has already
// takes the numbers, as the same post rewritten does. `values` is kept
// either empty or as long as `times`.
void notification_history::put_time(notification_entry &e, qint64 t, const QStringList &numbers) {
	const qsizetype same = e.times.indexOf(t);
	if (same >= 0) {
		if (!numbers.isEmpty() && same < e.values.size())
			e.values[same] = numbers;
		return;
	}
	const qsizetype i = std::lower_bound(e.times.begin(), e.times.end(), t) - e.times.begin();
	if (!e.values.isEmpty() || !numbers.isEmpty()) {
		const QStringList own = variables_of(e.record, e.status);
		while (e.values.size() < e.times.size())
			e.values << own;
		e.values.insert(i, numbers);
	}
	e.times.insert(i, t);
}

void notification_history::set_varies(const QStringList &scopes) {
	QStringList as_rules;
	for (const QString &l : scopes)
		as_rules << QStringLiteral("leave ") + l;
	m_varies = notification_rules::parse(as_rules.join(QLatin1Char('\n')));
}

bool notification_history::is_status(const notification_record &n) const {
	if (n.is_status())
		return true;
	if (n.from_person())
		return false;
	for (const notification_rule &r : m_varies.rules)
		if (r.matches(n))
			return true;
	return false;
}

notification_entry &notification_history::entry_for(const notification_record &r, const QString &id, bool status) {
	auto at = m_index.constFind(id);
	if (at == m_index.cend()) {
		at = m_index.insert(id, int(m_entries.size()));
		notification_entry e{ r, id, {}, {}, 0 };
		e.status = status;
		m_entries << e;
	}
	return m_entries[*at];
}

QString notification_history::content_id(const notification_record &n, bool status) {
	if (status) {
		const QByteArray h = QCryptographicHash::hash(
		  QStringList{ n.package, n.channel, n.ongoing ? QStringLiteral("ongoing status") : QStringLiteral("status") }
		    .join(QChar(0x1f))
		    .toUtf8(),
		  QCryptographicHash::Sha256);
		return QString::fromLatin1(h.toHex().left(12));
	}
	QStringList parts{ n.package, n.channel, masked(n.title) };
	if (n.ongoing)
		parts << QStringLiteral("ongoing");
	else
		parts << masked(n.text) << masked(n.big_text) << masked(n.sub_text) << masked(n.conversation);
	for (const notification_record::message &m : n.messages)
		if (!n.ongoing)
			parts << m.from << m.text;
	const QByteArray h = QCryptographicHash::hash(parts.join(QChar(0x1f)).toUtf8(), QCryptographicHash::Sha256);
	return QString::fromLatin1(h.toHex().left(12));
}

notification_history::added notification_history::add(const notification_record &n, qint64 now_ms) {
	const bool status = is_status(n);
	const QString id = content_id(n, status);
	const qint64 t = posted(n, now_ms);
	const QStringList numbers = n.ongoing ? QStringList() : variables_of(n, status);
	const auto at = m_index.constFind(id);
	if (at != m_index.cend()) {
		notification_entry &e = m_entries[*at];
		if (n.ongoing)
			return added::same;
		QJsonObject line{ { "again", id }, { "t", double(t) } };
		if (!numbers.isEmpty())
			line.insert(values_key(status), QJsonArray::fromStringList(numbers));
		const qsizetype same_time = e.times.indexOf(t);
		if (same_time >= 0) {
			// The same post rewritten -- a charger's minutes, a count going
			// up -- keeps its time and takes the newest numbers; it is not
			// a new notification, and alerts nothing.
			if (numbers.isEmpty() || same_time >= e.values.size() || e.values.at(same_time) == numbers)
				return added::same;
			put_time(e, t, numbers);
			const QByteArray l = line_of(line);
			e.bytes += l.size();
			m_bytes += l.size();
			m_pending << QString::fromUtf8(l);
			return added::same;
		}
		put_time(e, t, numbers);
		const QByteArray l = line_of(line);
		e.bytes += l.size();
		m_bytes += l.size();
		m_pending << QString::fromUtf8(l);
		return added::again;
	}
	notification_entry e{ n, id, { t }, {}, 0 };
	e.status = status;
	if (!numbers.isEmpty())
		e.values << numbers;
	QJsonObject add_line{ { "add", n.to_json() }, { "id", id }, { "t", times_of(e.times) } };
	if (!e.values.isEmpty())
		add_line.insert(values_key(status), values_of(e.values));
	const QByteArray l = line_of(add_line);
	e.bytes = l.size();
	m_bytes += l.size();
	m_index.insert(id, int(m_entries.size()));
	m_entries << e;
	m_pending << QString::fromUtf8(l);
	return added::added;
}

const notification_entry *notification_history::find(const QString &id) const {
	const auto at = m_index.constFind(id);
	return at == m_index.cend() ? nullptr : &m_entries.at(*at);
}

bool notification_history::load(const QString &path, QString *why) {
	m_entries.clear();
	m_index.clear();
	m_pending.clear();
	m_bytes = 0;
	QFile in(path);
	if (!in.exists())
		return true;
	if (!in.open(QIODevice::ReadOnly)) {
		if (why)
			*why = in.errorString();
		return false;
	}
	// **Ids are taken again as the file is read**, so a history kept before
	// numbers were variables folds its near-copies together as it loads:
	// an entry whose id is now another's joins it, its times bringing the
	// numbers its own text had. The file keeps the old ids until it is next
	// written whole; `alias` reads them meanwhile.
	QHash<QString, QString> alias;              // the id in the file -> the id now
	QHash<QString, QStringList> alias_numbers;  // the numbers its own text had
	// **A status no longer one comes apart**: kept whole while it was
	// one, its copies go each to the entry its own text names, once the
	// Varies mark that made it one is taken back.
	QHash<QString, notification_record> split;  // the id in the file -> its record
	const auto apart = [this](const notification_record &r, const QJsonValue &fields, qint64 t) {
		notification_record one = r;
		const QStringList w = strings_of(fields);
		const QList<QString notification_record::*> f = variable_fields();
		for (int i = 0; i < f.size() && i < w.size(); ++i)
			one.*f.at(i) = w.at(i);
		const bool status = is_status(one);
		notification_entry &e = entry_for(one, content_id(one, status), status);
		put_time(e, t, one.ongoing ? QStringList() : variables_of(one, status));
		return &e;
	};
	// A line at a time: the file is meant to grow without bound.
	while (!in.atEnd()) {
		const QByteArray raw = in.readLine();
		const QJsonObject o = QJsonDocument::fromJson(raw).object();
		if (o.contains("add")) {
			const QString file_id = o.value("id").toString();
			if (file_id.isEmpty() || m_index.contains(file_id) || alias.contains(file_id))
				continue;
			const notification_record r = notification_record::from_json(o.value("add").toObject());
			const bool status = is_status(r);
			QList<qint64> ts;
			for (const QJsonValue &x : o.value("t").toArray())
				ts << qint64(x.toDouble());
			if (!status && o.contains("w")) {
				split.insert(file_id, r);
				const QJsonArray w = o.value("w").toArray();
				for (int i = 0; i < ts.size(); ++i) {
					notification_entry *e = apart(r, i < w.size() ? w.at(i) : QJsonValue(), ts.at(i));
					e->bytes += raw.size() / ts.size();
					m_bytes += raw.size() / ts.size();
				}
				continue;
			}
			const QString id = content_id(r, status);
			const QStringList own = r.ongoing ? QStringList() : variables_of(r, status);
			const QJsonArray v = o.value(values_key(status)).toArray();
			if (id != file_id) {
				alias.insert(file_id, id);
				alias_numbers.insert(file_id, own);
			}
			notification_entry &e = entry_for(r, id, status);
			for (int i = 0; i < ts.size(); ++i)
				put_time(e, ts.at(i), i < v.size() ? strings_of(v.at(i)) : own);
			e.bytes += raw.size();
			m_bytes += raw.size();
		} else if (o.contains("again")) {
			const QString file_id = o.value("again").toString();
			if (split.contains(file_id)) {
				notification_entry *e = apart(split.value(file_id), o.value("w"), qint64(o.value("t").toDouble()));
				e->bytes += raw.size();
				m_bytes += raw.size();
				continue;
			}
			const auto at = m_index.constFind(alias.value(file_id, file_id));
			if (at == m_index.cend())
				continue;   // an entry forgotten since; compaction drops the line
			notification_entry &e = m_entries[*at];
			const QString key = values_key(e.status);
			const QStringList numbers = o.contains(key) ? strings_of(o.value(key))
			                          : alias.contains(file_id) ? alias_numbers.value(file_id)
			                          : e.record.ongoing ? QStringList() : variables_of(e.record, e.status);
			put_time(e, qint64(o.value("t").toDouble()), numbers);
			e.bytes += raw.size();
			m_bytes += raw.size();
		}
		// Anything else -- a line cut short by a crash -- is passed over, and
		// the next save leaves it out.
	}
	return true;
}

namespace {

bool open_private(QFileDevice &f, QIODevice::OpenMode mode, QString *why) {
	QDir().mkpath(QFileInfo(f.fileName()).absolutePath());
	if (!f.open(mode)) {
		if (why)
			*why = f.errorString();
		return false;
	}
	f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
	return true;
}

}  // namespace

bool notification_history::append(const QString &path, QString *why) {
	if (m_pending.isEmpty())
		return true;
	QFile out(path);
	if (!open_private(out, QIODevice::WriteOnly | QIODevice::Append, why))
		return false;
	for (const QString &l : std::as_const(m_pending))
		if (out.write(l.toUtf8()) < 0) {
			if (why)
				*why = out.errorString();
			return false;
		}
	m_pending.clear();
	return true;
}

bool notification_history::save(const QString &path, QString *why) {
	QSaveFile out(path);
	if (!open_private(out, QIODevice::WriteOnly, why))
		return false;
	m_bytes = 0;
	for (notification_entry &e : m_entries) {
		QJsonObject o{ { "add", e.record.to_json() }, { "id", e.id }, { "t", times_of(e.times) } };
		if (!e.values.isEmpty())
			o.insert(values_key(e.status), values_of(e.values));
		const QByteArray l = line_of(o);
		e.bytes = l.size();
		m_bytes += l.size();
		out.write(l);
	}
	if (!out.commit()) {
		if (why)
			*why = out.errorString();
		return false;
	}
	m_pending.clear();
	return true;
}

QStringList notification_history::to_forget(const QList<notification_forget> &rules, const notification_filter &f,
                                            qint64 now_ms) const {
	QSet<QString> gone;
	for (const notification_forget &r : rules) {
		const notification_query q = notification_query::parse(r.query);
		QList<const notification_entry *> hits;
		for (const notification_entry &e : m_entries)
			if (!gone.contains(e.id) && q.matches(e, f))
				hits << &e;
		if (r.age_ms > 0) {
			for (const notification_entry *e : std::as_const(hits))
				if (now_ms - e->last() > r.age_ms)
					gone.insert(e->id);
		}
		if (r.bytes > 0) {
			// The oldest first, by when each was last posted, until what the
			// search finds fits.
			std::sort(hits.begin(), hits.end(),
			          [](const notification_entry *a, const notification_entry *b) { return a->last() < b->last(); });
			qint64 total = 0;
			for (const notification_entry *e : std::as_const(hits))
				total += e->bytes;
			for (const notification_entry *e : std::as_const(hits)) {
				if (total <= r.bytes)
					break;
				gone.insert(e->id);
				total -= e->bytes;
			}
		}
	}
	QStringList out;
	for (const notification_entry &e : m_entries)
		if (gone.contains(e.id))
			out << e.id;
	return out;
}

void notification_history::forget_ids(const QStringList &ids) {
	const QSet<QString> gone(ids.cbegin(), ids.cend());
	QList<notification_entry> kept;
	m_index.clear();
	m_bytes = 0;
	for (const notification_entry &e : std::as_const(m_entries))
		if (!gone.contains(e.id)) {
			m_index.insert(e.id, int(kept.size()));
			m_bytes += e.bytes;
			kept << e;
		}
	m_entries = kept;
}

// --- the search -------------------------------------------------------------

notification_query notification_query::parse(const QString &text) {
	notification_query q;
	static const QStringList fields{ "app", "channel", "category", "from", "is", "after", "before", "group" };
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
		static const QStringList states{ "loud", "hidden", "left", "ongoing", "marked", "noise" };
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
			ok = has(n.all_text()) || has(n.package) || has(n.app);
			// What each copy said, its own numbers in it: "at 6" finds the
			// copy that said 6.
			for (int i = 0; !ok && e.varies() && i < e.values.size(); ++i)
				ok = has(e.record_at(i).all_text());
		} else if (t.field == QLatin1String("app")) {
			ok = has(n.package) || has(n.app);
		} else if (t.field == QLatin1String("channel")) {
			ok = has(n.channel);
		} else if (t.field == QLatin1String("category")) {
			ok = has(n.category);
		} else if (t.field == QLatin1String("from")) {
			for (const QString &s : n.senders())
				ok = ok || has(s);
		} else if (t.field == QLatin1String("group")) {
			// group:Deliveries, the name whole; group:none, in no group.
			const QString g = f.rules.group_of(n);
			ok = t.value.compare(QLatin1String("none"), Qt::CaseInsensitive) == 0
			       ? g.isEmpty()
			       : g.compare(t.value, Qt::CaseInsensitive) == 0;
		} else if (t.field == QLatin1String("after") || t.field == QLatin1String("before")) {
			// Posted on or after the day, at any of its times; or before it.
			ok = t.field == QLatin1String("after")
			       ? QDateTime::fromMSecsSinceEpoch(e.last()).date() >= t.date
			       : QDateTime::fromMSecsSinceEpoch(e.first()).date() < t.date;
		} else if (t.field == QLatin1String("is")) {
			const QString s = t.value.toLower();
			if (s == QLatin1String("ongoing")) {
				ok = n.ongoing;
			} else if (s == QLatin1String("noise")) {
				ok = f.is_noise(n);
			} else if (s == QLatin1String("marked")) {
				const QString why = f.judge(n).reason;
				ok = why.startsWith(QLatin1String("highlighted")) || why.startsWith(QLatin1String("banned")) ||
				     why.startsWith(QLatin1String("shown:"));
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

// --- the store --------------------------------------------------------------

QString notification_store::default_dir() {
	if (QCoreApplication::applicationName().isEmpty() ||
	    QCoreApplication::applicationName() == QLatin1String("hydra"))
		QCoreApplication::setApplicationName(QStringLiteral("Hydra"));
	return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
}

notification_store::notification_store(const QString &dir) {
	const QDir d(dir.isEmpty() ? default_dir() : dir);
	rules_path   = d.filePath(QStringLiteral("notification-rules.txt"));
	state_path   = d.filePath(QStringLiteral("notifications.json"));
	history_path = d.filePath(QStringLiteral("notification-history.jsonl"));
}

bool notification_store::load(QString *why, const QString &rules_file) {
	if (!rules_file.isEmpty())
		rules_path = rules_file;
	QFile r(rules_path);
	if (r.open(QIODevice::ReadOnly)) {
		rules_text = QString::fromUtf8(r.readAll());
	} else if (!rules_file.isEmpty()) {
		*why = QStringLiteral("cannot read the rules in %1").arg(rules_path);
		return false;
	}
	filter.rules = notification_rules::parse(rules_text);
	// The state first: its Varies marks say what the history's ids are.
	QFile in(state_path);
	QJsonObject o;
	if (in.exists()) {
		if (!in.open(QIODevice::ReadOnly)) {
			*why = QStringLiteral("cannot read %1").arg(state_path);
			return false;
		}
		o = QJsonDocument::fromJson(in.readAll()).object();
		filter.from_json(o.value("filter").toObject());
	}
	history.set_varies(filter.varies());
	QString w;
	if (!history.load(history_path, &w)) {
		*why = QStringLiteral("cannot read %1: %2").arg(history_path, w);
		return false;
	}
	// A history kept inside this file by the first build of 2026-12-10 is
	// moved into the history's own file, once.
	bool moved = false;
	for (const QJsonValue &v : o.value("history").toArray()) {
		const QJsonObject e = v.toObject();
		history.add(notification_record::from_json(e), qint64(e.value("seen").toDouble()));
		moved = true;
	}
	if (moved) {
		bool ok = false;
		settle(true, why, &ok);
		return ok && save_state(why);
	}
	note_files();
	return true;
}

bool notification_store::save_rules(const QString &text, QString *why) {
	QDir().mkpath(QFileInfo(rules_path).absolutePath());
	QSaveFile out(rules_path);
	if (!out.open(QIODevice::WriteOnly)) {
		*why = out.errorString();
		return false;
	}
	out.write(text.toUtf8());
	if (!out.commit()) {
		*why = out.errorString();
		return false;
	}
	rules_text = text;
	filter.rules = notification_rules::parse(text);
	note_files();
	return true;
}

bool notification_store::save_state(QString *why) const {
	QDir().mkpath(QFileInfo(state_path).absolutePath());
	QSaveFile out(state_path);
	if (!out.open(QIODevice::WriteOnly)) {
		*why = QStringLiteral("cannot write %1").arg(state_path);
		return false;
	}
	out.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
	const QJsonObject o{ { "version", 2 }, { "filter", filter.to_json() } };
	out.write(QJsonDocument(o).toJson(QJsonDocument::Compact));
	if (!out.commit()) {
		*why = QStringLiteral("cannot write %1").arg(state_path);
		return false;
	}
	note_files();
	return true;
}

int notification_store::settle(bool rewrite, QString *why, bool *ok) {
	const QStringList gone = history.to_forget(filter.rules.forgets, filter, QDateTime::currentMSecsSinceEpoch());
	history.forget_ids(gone);
	QString w;
	*ok = (rewrite || !gone.isEmpty()) ? history.save(history_path, &w) : history.append(history_path, &w);
	if (!*ok)
		*why = QStringLiteral("cannot write %1: %2").arg(history_path, w);
	else
		note_files();
	return int(gone.size());
}

QList<qint64> notification_store::stamps() const {
	QList<qint64> out;
	for (const QString &p : { rules_path, state_path, history_path }) {
		struct stat st;
		if (::stat(QFile::encodeName(p).constData(), &st) != 0) {
			out << -1 << -1 << -1 << -1 << -1;
			continue;
		}
		out << qint64(st.st_dev) << qint64(st.st_ino) << qint64(st.st_size) << qint64(st.st_mtim.tv_sec)
		    << qint64(st.st_mtim.tv_nsec);
	}
	return out;
}

std::unique_ptr<QLockFile> notification_store::lock(QString *why) const {
	const QString dir = QFileInfo(history_path).absolutePath();
	QDir().mkpath(dir);
	auto held = std::make_unique<QLockFile>(QDir(dir).filePath(QStringLiteral("notifications.lock")));
	// A holder that died leaves the file; QLockFile takes it over once its
	// process is gone, or after this long whatever it says.
	held->setStaleLockTime(30000);
	if (!held->tryLock(5000)) {
		*why = QStringLiteral("another process holds %1").arg(held->fileName());
		return nullptr;
	}
	return held;
}

bool notification_store::retake_ids(QString *why) {
	// What is not in the file yet goes there first, or reading it again
	// would lose it.
	QString w;
	if (!history.append(history_path, &w)) {
		*why = QStringLiteral("cannot write %1: %2").arg(history_path, w);
		return false;
	}
	history.set_varies(filter.varies());
	if (!history.load(history_path, &w)) {
		*why = QStringLiteral("cannot read %1: %2").arg(history_path, w);
		return false;
	}
	bool ok = false;
	settle(true, why, &ok);
	return ok;
}

bool notification_store::refresh(QString *why, bool *reloaded) {
	if (reloaded)
		*reloaded = false;
	if (stamps() == m_stamps)
		return true;
	// Named from the paths, never the default: that asks QStandardPaths,
	// which on the phone's listener has no Qt context to ask.
	notification_store again(QFileInfo(history_path).absolutePath());
	again.rules_path = rules_path;
	again.state_path = state_path;
	again.history_path = history_path;
	if (!again.load(why))
		return false;
	*this = std::move(again);
	if (reloaded)
		*reloaded = true;
	return true;
}

bool notification_apply_mark(notification_filter &f, const notification_record &n, const QString &what,
                             const QString &reach) {
	using r = notification_filter::reach;
	const QString how = reach.trimmed();
	const QString scope = how.isEmpty() ? QString()
	  : how == QLatin1String("app")     ? notification_filter::scope_of(n, r::app)
	  : how == QLatin1String("channel") ? notification_filter::scope_of(n, r::channel)
	  : how == QLatin1String("from")    ? notification_filter::scope_of(n, r::from)
	                                    : notification_filter::scope_of(n, r::words, how);
	const QString w = what.toLower();
	if (w == QLatin1String("unmark"))
		f.unmark(n);
	else if (w == QLatin1String("varies"))
		f.mark_varies(n, scope);
	else if (w == QLatin1String("not-varies"))
		f.unmark_varies(n);
	else if (w == QLatin1String("noise"))
		f.mark_noise(n, scope);
	else if (w == QLatin1String("not-noise"))
		f.unmark_noise(n);
	else if (w == QLatin1String("highlight"))
		f.mark(n, notification_mark::highlight, scope);
	else if (w == QLatin1String("strengthen"))
		f.mark(n, notification_mark::strengthen, scope);
	else if (w == QLatin1String("weaken"))
		f.mark(n, notification_mark::weaken, scope);
	else if (w == QLatin1String("ban"))
		f.mark(n, notification_mark::ban, scope);
	else if (w == QLatin1String("audible"))
		f.mark(n, notification_mark::audible, scope);
	else if (w == QLatin1String("show"))
		f.mark(n, notification_mark::show, scope);
	else
		return false;
	return true;
}

notification_verdict notification_sort(notification_store &s, const notification_record &n, qint64 now_ms,
                                       notification_history::added *how) {
	const notification_verdict v = s.filter.judge(n);
	const notification_history::added a = s.history.add(n, now_ms);
	if (a != notification_history::added::same)
		s.filter.observe(n);
	if (how)
		*how = a;
	return v;
}

const char *notification_action_word(notification_rule::action a) {
	return a == notification_rule::action::loud ? "loud" : a == notification_rule::action::hide ? "hide" : "leave";
}

// --- the commands -----------------------------------------------------------

namespace {

const char *word_of(notification_rule::action a) {
	return notification_action_word(a);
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
	QString rules_file;
	bool keep = false;
	QStringList rest;
	for (int i = 1; i < args.size(); ++i) {
		if (args.at(i) == QLatin1String("--rules") && i + 1 < args.size())
			rules_file = args.at(++i);
		else if (args.at(i) == QLatin1String("--keep"))
			keep = true;
		else
			rest << args.at(i);
	}
	notification_store store;
	QString why;
	const auto fail = [&why]() {
		std::fprintf(stderr, "hydra: %s\n", qPrintable(why));
		return 2;
	};
	// Held to the end: a command reads, changes and writes in one go.
	const std::unique_ptr<QLockFile> held = store.lock(&why);
	if (!held || !store.load(&why, rules_file))
		return fail();
	for (const QString &p : std::as_const(store.filter.rules.problems))
		std::fprintf(stderr, "%s: %s\n", qPrintable(store.rules_path), qPrintable(p));
	notification_filter &f = store.filter;
	notification_history &h = store.history;

	if (command == QLatin1String("--sort-notifications")) {
		QFile in;
		if (!in.open(stdin, QIODevice::ReadOnly))
			return 1;
		const QList<notification_record> got = notification_dump::parse(QString::fromUtf8(in.readAll()));
		const qint64 now = QDateTime::currentMSecsSinceEpoch();
		int withheld = 0, added = 0, again = 0;
		for (const notification_record &n : got) {
			withheld += n.redacted ? 1 : 0;
			notification_history::added a = notification_history::added::same;
			const notification_verdict v = keep ? notification_sort(store, n, now, &a) : f.judge(n);
			std::printf("%-5s  %-32s  %-50s  %s\n", word_of(v.act), qPrintable(n.package),
			            qPrintable(summary_of(n).left(50)), qPrintable(v.reason));
			added += a == notification_history::added::added ? 1 : 0;
			again += a == notification_history::added::again ? 1 : 0;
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
			bool ok = false;
			const int forgotten = store.settle(false, &why, &ok);
			if (!ok || !store.save_state(&why))
				return fail();
			std::fprintf(stderr, "hydra: %d new, %d posted again, %d forgotten by the rules; %d kept, %lld bytes\n",
			             added, again, forgotten, int(h.entries().size()), (long long)h.bytes());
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
		for (auto it = all.crbegin(); it != all.crend(); ++it) {   // newest kept first
			if (!q.matches(*it, f))
				continue;
			const notification_verdict v = f.judge(it->record);
			const QString times = it->times.size() > 1 ? QStringLiteral(" x%1").arg(it->times.size()) : QString();
			std::printf("%s  %s%-5s  %-5s  %-28s  %-44s  %s\n", qPrintable(it->id),
			            qPrintable(QDateTime::fromMSecsSinceEpoch(it->last()).toString(QStringLiteral("yyyy-MM-dd HH:mm"))),
			            qPrintable(times), word_of(v.act), qPrintable(it->record.package.left(28)),
			            qPrintable(summary_of(it->record).left(44)), qPrintable(v.reason));
			++shown;
		}
		return shown > 0 ? 0 : 1;
	}

	if (command == QLatin1String("--mark-notification")) {
		const notification_entry *e = h.find(rest.value(0));
		const QString what = rest.value(1).toLower();
		static const QStringList words{ "highlight", "audible", "show", "strengthen", "weaken", "ban", "unmark", "noise", "not-noise", "varies", "not-varies" };
		if (!e || !words.contains(what)) {
			std::fprintf(stderr, "usage: hydra --mark-notification ID highlight|audible|show|strengthen|weaken|ban|unmark|noise|not-noise|varies|not-varies "
			                     "[app|channel|from|WORDS] (the ID from hydra --notifications)\n");
			return 2;
		}
		const QStringList varied = f.varies();
		const QString id = e->id;
		const notification_record record = e->record;
		notification_apply_mark(f, record, what, rest.mid(2).join(QLatin1Char(' ')));
		if (!store.save_state(&why) || (f.varies() != varied && !store.retake_ids(&why)))
			return fail();
		e = h.find(store.history.id_of(record));
		if (!e)
			e = h.find(id);
		if (!e) {
			std::printf("%s marked\n", qPrintable(id));
			return 0;
		}
		const notification_verdict v = f.judge(e->record);
		std::printf("%s now %s: %s\n", qPrintable(e->id), word_of(v.act), qPrintable(v.reason));
		return 0;
	}

	if (command == QLatin1String("--forget-notifications")) {
		// What the `forget` rules would take, said first; taken only
		// without --dry-run.
		const bool dry = rest.contains(QStringLiteral("--dry-run"));
		const QStringList gone = h.to_forget(f.rules.forgets, f, QDateTime::currentMSecsSinceEpoch());
		qint64 bytes = 0;
		for (const QString &id : gone)
			bytes += h.find(id)->bytes;
		std::printf("%s %d of %d, %lld bytes\n", dry ? "would forget" : "forgot", int(gone.size()),
		            int(h.entries().size()), (long long)bytes);
		if (dry)
			return 0;
		h.forget_ids(gone);
		QString w;
		if (!h.save(store.history_path, &w)) {
			why = QStringLiteral("cannot write %1: %2").arg(store.history_path, w);
			return fail();
		}
		return 0;
	}
	return 2;
}
