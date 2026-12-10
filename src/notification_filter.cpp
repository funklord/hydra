#include "notification_filter.h"

#include <QFile>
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

notification_verdict notification_filter::judge(const notification_record &n) const {
	notification_verdict v;
	for (const notification_rule &r : rules.rules) {
		if (!r.matches(n))
			continue;
		v.act = r.act;
		v.reason = QStringLiteral("rule on line %1: %2").arg(r.line).arg(r.source);
		break;
	}
	if (v.reason.isEmpty()) {
		const QStringList f = features(n);
		QStringList why_loud, why_gone;
		const double loud = m_loud.belief(f, m_background, m_background_total, &why_loud);
		const double gone = m_gone.belief(f, m_background, m_background_total, &why_gone);
		// Loud wins a tie of certainties: a vital one missed costs more than
		// a dull one heard.
		if (loud >= k_sure) {
			v.act = notification_rule::action::loud;
			v.reason = QStringLiteral("learned: ") + why_loud.join(QStringLiteral(", "));
		} else if (gone >= k_sure && loud < 0.5) {
			v.act = notification_rule::action::hide;
			v.reason = QStringLiteral("learned: ") + why_gone.join(QStringLiteral(", "));
		} else {
			v.reason = QStringLiteral("nothing says otherwise");
		}
	}
	// **What cannot be dismissed cannot be hidden**: an ongoing notification
	// or a foreground service's stays in the shade whatever is decided, so
	// it is not claimed to be hidden.
	if (v.act == notification_rule::action::hide && n.ongoing) {
		v.act = notification_rule::action::leave;
		v.reason += QStringLiteral("; it is ongoing, which cannot be hidden");
	}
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

void notification_filter::teach(const notification_record &n, notification_feedback what) {
	const QStringList f = features(n);
	switch (what) {
	case notification_feedback::wanted_loud:
		m_loud.teach(f, true);
		m_gone.teach(f, false);
		break;
	case notification_feedback::wanted_gone:
		m_gone.teach(f, true);
		m_loud.teach(f, false);
		break;
	case notification_feedback::opened:
		m_gone.teach(f, false);
		break;
	case notification_feedback::dismissed:
		m_gone.teach(f, true);
		break;
	}
}

QJsonObject notification_filter::to_json() const {
	QJsonObject bg;
	for (auto it = m_background.cbegin(); it != m_background.cend(); ++it)
		bg.insert(it.key(), it.value());
	return QJsonObject{ { "gone", m_gone.to_json() }, { "loud", m_loud.to_json() }, { "seen", bg } };
}

void notification_filter::from_json(const QJsonObject &o) {
	m_gone = feed_learner::from_json(o.value("gone").toObject());
	m_loud = feed_learner::from_json(o.value("loud").toObject());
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

// --- the command ------------------------------------------------------------

int notification_sort_command(const QString &rules_path) {
	notification_filter f;
	if (!rules_path.isEmpty()) {
		QFile r(rules_path);
		if (!r.open(QIODevice::ReadOnly)) {
			std::fprintf(stderr, "hydra: cannot read the rules in %s\n", qPrintable(rules_path));
			return 2;
		}
		f.rules = notification_rules::parse(QString::fromUtf8(r.read(1 << 20)));
		for (const QString &p : std::as_const(f.rules.problems))
			std::fprintf(stderr, "%s: %s\n", qPrintable(rules_path), qPrintable(p));
	}
	QFile in;
	if (!in.open(stdin, QIODevice::ReadOnly))
		return 1;
	// A phone's whole dump is a few MB; 64 MB is past any real one.
	const QList<notification_record> got =
	  notification_dump::parse(QString::fromUtf8(in.read(64 << 20)));
	int withheld = 0;
	for (const notification_record &n : got) {
		withheld += n.redacted ? 1 : 0;
		const notification_verdict v = f.judge(n);
		const char *word = v.act == notification_rule::action::loud ? "loud"
		                 : v.act == notification_rule::action::hide ? "hide" : "leave";
		QString what = n.title;
		const QString body = (n.messages.isEmpty() ? n.text : n.messages.last().text).simplified();
		if (!body.isEmpty())
			what += (what.isEmpty() ? QString() : QStringLiteral(": ")) + body;
		std::printf("%-5s  %-32s  %-50s  %s\n", word, qPrintable(n.package),
		            qPrintable(what.simplified().left(50)), qPrintable(v.reason));
	}
	if (withheld > 0)
		std::fprintf(stderr, "hydra: %d notification(s) had their text withheld: "
		                     "run dumpsys with --noredact\n", withheld);
	if (got.isEmpty()) {
		std::fprintf(stderr, "hydra: no notification in the input -- "
		                     "adb shell dumpsys notification --noredact | hydra --sort-notifications\n");
		return 1;
	}
	return 0;
}
