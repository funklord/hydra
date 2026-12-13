#include "feed_filter.h"

#include "feed_ties.h"

#include <QJsonArray>
#include <QRegularExpression>
#include <QUrl>
#include <QUrlQuery>

#include <algorithm>
#include <cmath>

namespace {

QJsonArray array_of(const QStringList &l) { return QJsonArray::fromStringList(l); }

QStringList list_of(const QJsonValue &v) {
	QStringList out;
	for (const QJsonValue &x : v.toArray())
		if (x.isString() && !x.toString().trimmed().isEmpty())
			out << x.toString().trimmed();
	return out;
}

QSet<QString> set_of(const QJsonValue &v) {
	const QStringList l = list_of(v);
	return QSet<QString>(l.cbegin(), l.cend());
}

// Words too common to say anything about a story, in the two languages the
// feed is read in. A word of fewer than three letters is not counted at all.
const QSet<QString> &stop_words() {
	static const QSet<QString> words = [] {
		QSet<QString> s;
		for (const char *w : { "the", "and", "for", "you", "your", "are", "was", "with", "this",
		                       "that", "have", "has", "had", "but", "not", "all", "can", "from",
		                       "they", "their", "them", "what", "when", "who", "will", "just",
		                       "our", "out", "about", "into", "more", "one", "som", "och", "att",
		                       "det", "den", "har", "for", "med", "inte", "jag", "pa", "till",
		                       "ett", "en", "var", "kan", "vi", "nar", "sa", "nu", "man", "hon",
		                       "han", "de", "av", "om", "eller", "men", "mig", "dig", "sig",
		                       "fran", "ska", "bara", "ocksa", "efter", "under", "detta" })
			s.insert(QString::fromLatin1(w));
		return s;
	}();
	return words;
}

QStringList words_of(const QString &folded) {
	static const QRegularExpression split(QStringLiteral("[^\\p{L}\\p{N}]+"),
	                                      QRegularExpression::UseUnicodePropertiesOption);
	return folded.split(split, Qt::SkipEmptyParts);
}

// The words of a shared post, as feed_app::line_text writes them.
QString shared_part(const QString &text) {
	const int at = text.indexOf(QStringLiteral("Shared — "));
	return at < 0 ? QString() : text.mid(at + 9);
}

QString own_words(const QString &text) {
	const int at = text.indexOf(QStringLiteral("Shared — "));
	return at < 0 ? text : text.left(at).trimmed();
}

QRegularExpression pattern_of(const QString &pattern) {
	QString p = feed_filter::fold(pattern);
	const bool stem = p.endsWith(QLatin1Char('*'));
	if (stem)
		p.chop(1);
	QStringList parts;
	for (const QString &w : p.split(QLatin1Char(' '), Qt::SkipEmptyParts))
		parts << QRegularExpression::escape(w);
	if (parts.isEmpty())
		return QRegularExpression();
	const QString body = parts.join(QStringLiteral("\\s+"));
	return QRegularExpression(QStringLiteral("(?<![\\p{L}\\p{N}])") + body +
	                            (stem ? QStringLiteral("[\\p{L}\\p{N}]*") : QString()) +
	                            QStringLiteral("(?![\\p{L}\\p{N}])"),
	                          QRegularExpression::UseUnicodePropertiesOption);
}

QString said(const QString &feature) {
	const QString what = feature.mid(2);
	switch (feature.at(0).toLatin1()) {
		case 'w': return QStringLiteral("“%1”").arg(what);
		case 'a': return QStringLiteral("from %1").arg(what);
		case 'g': return QStringLiteral("in %1").arg(what);
		case 'd': return QStringLiteral("links to %1").arg(what);
		case 'k': return QStringLiteral("a %1").arg(what);
		case 'h': return QStringLiteral("with a %1").arg(what);
		// The notification filter's (notification_filter.cpp).
		case 'p': return QStringLiteral("from the app %1").arg(what);
		case 'c': return QStringLiteral("on its channel %1").arg(what);
	}
	return what;
}

}  // namespace

// --- rules -----------------------------------------------------------------

QJsonObject feed_rules::to_json() const {
	QJsonObject o{ { "people", array_of(people) }, { "places", array_of(places) },
		           { "sites", array_of(sites) }, { "words", array_of(words) },
		           { "reels", hide_reels }, { "events", hide_events }, { "shares", hide_shares },
		           { "links", hide_links }, { "wordless", hide_wordless }, { "bait", hide_bait },
		           { "pressure", hide_pressure }, { "judge_all", judge_all },
		           { "echoes", fold_echoes }, { "learn", learn }, { "threshold", learn_threshold },
		           { "criteria", criteria }, { "per_day", per_day },
		           { "push", push_posters }, { "push_hours", push_hours } };
	QJsonObject on;
	for (auto l = lists.cbegin(); l != lists.cend(); ++l)
		on.insert(l.key(), l.value());
	o.insert("lists", on);
	QStringList off(ties_off.cbegin(), ties_off.cend());
	off.sort();
	o.insert("ties_off", array_of(off));
	o.insert("lists_teach", lists_teach);
	QStringList taught(taught_ids.cbegin(), taught_ids.cend());
	taught.sort();
	o.insert("taught", array_of(taught));
	QStringList hidden(hidden_ids.cbegin(), hidden_ids.cend()), shown(shown_ids.cbegin(), shown_ids.cend());
	hidden.sort();
	shown.sort();
	o.insert("hidden", array_of(hidden));
	o.insert("shown", array_of(shown));
	return o;
}

feed_rules feed_rules::from_json(const QJsonObject &o) {
	feed_rules r;
	r.people = list_of(o.value("people"));
	r.places = list_of(o.value("places"));
	r.sites  = list_of(o.value("sites"));
	r.words  = list_of(o.value("words"));
	r.hide_reels    = o.value("reels").toBool();
	r.hide_events   = o.value("events").toBool();
	r.hide_shares   = o.value("shares").toBool();
	r.hide_links    = o.value("links").toBool();
	r.hide_wordless = o.value("wordless").toBool();
	r.hide_bait     = o.value("bait").toBool();
	r.hide_pressure = o.value("pressure").toBool();
	r.judge_all     = o.value("judge_all").toBool();
	r.fold_echoes   = o.value("echoes").toBool(true);
	r.learn         = o.value("learn").toBool(true);
	r.learn_threshold = qBound(0.5, o.value("threshold").toDouble(0.9), 0.999);
	r.criteria = o.value("criteria").toString().left(2000);
	r.per_day = qBound(0, o.value("per_day").toInt(), 100);
	r.push_posters = qBound(0, o.value("push").toInt(), 100);
	r.push_hours = qBound(6, o.value("push_hours").toInt(72), 24 * 30);
	const QJsonObject on = o.value("lists").toObject();
	for (auto l = on.begin(); l != on.end(); ++l)
		r.lists.insert(l.key(), l.value().toString() == QLatin1String("mark") ? QStringLiteral("mark")
		                                                                     : QStringLiteral("hide"));
	r.ties_off = set_of(o.value("ties_off"));
	r.lists_teach = o.value("lists_teach").toBool(true);
	r.taught_ids = set_of(o.value("taught"));
	r.hidden_ids = set_of(o.value("hidden"));
	r.shown_ids  = set_of(o.value("shown"));
	return r;
}

// --- the learner ------------------------------------------------------------

void feed_learner::teach(const feed_item &item, bool less) {
	teach(feed_filter::features(item), less);
}

void feed_learner::teach(const QStringList &features, bool less) {
	QHash<QString, int> &counts = less ? m_less : m_more;
	for (const QString &f : features) {
		if (!counts.contains(f) && counts.size() >= k_features_max)
			continue;
		++counts[f];
		++(less ? m_total_less : m_total_more);
	}
	++(less ? m_docs_less : m_docs_more);
}

void feed_learner::untrain(const QStringList &features, bool less) {
	QHash<QString, int> &counts = less ? m_less : m_more;
	int &total = less ? m_total_less : m_total_more;
	for (const QString &f : features) {
		auto it = counts.find(f);
		if (it == counts.end())
			continue;
		--total;
		if (--it.value() <= 0)
			counts.erase(it);
	}
	int &docs = less ? m_docs_less : m_docs_more;
	docs = qMax(0, docs - 1);
}

void feed_learner::forget() { *this = feed_learner(); }

double feed_learner::belief(const feed_item &item, const QHash<QString, int> &background,
                            int background_total, QStringList *why) const {
	return belief(feed_filter::features(item), background, background_total, why);
}

double feed_learner::belief(const QStringList &features, const QHash<QString, int> &background,
                            int background_total, QStringList *why) const {
	if (m_docs_less < k_examples_min)
		return -1;
	// The other class: what was asked for more, weighted, over the feed.
	const double other_total = double(m_total_more) * k_more_weight + background_total;
	const double vocabulary = double(m_less.size() + background.size() + m_more.size()) + 1;
	double sum = 0;   // log P(features | less) - log P(features | other), equal priors
	QList<QPair<double, QString>> pushes;
	for (const QString &f : features) {
		const double l = (m_less.value(f) + 1.0) / (m_total_less + vocabulary);
		const double o = (m_more.value(f) * double(k_more_weight) + background.value(f) + 1.0) /
		                 (other_total + vocabulary);
		const double d = std::log(l) - std::log(o);
		sum += d;
		if (m_less.contains(f))
			pushes << qMakePair(d, f);
	}
	if (why) {
		std::sort(pushes.begin(), pushes.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
		for (int i = 0; i < pushes.size() && why->size() < 3; ++i)
			if (pushes.at(i).first > 0)
				*why << said(pushes.at(i).second);
	}
	return 1.0 / (1.0 + std::exp(-qBound(-50.0, sum, 50.0)));
}

QJsonObject feed_learner::to_json() const {
	auto counts = [](const QHash<QString, int> &h) {
		QJsonObject o;
		for (auto it = h.cbegin(); it != h.cend(); ++it)
			o.insert(it.key(), it.value());
		return o;
	};
	return QJsonObject{ { "less", counts(m_less) }, { "more", counts(m_more) },
		                { "docs_less", m_docs_less }, { "docs_more", m_docs_more } };
}

feed_learner feed_learner::from_json(const QJsonObject &o) {
	feed_learner l;
	auto read = [](const QJsonObject &from, QHash<QString, int> &into, int &total) {
		for (auto it = from.begin(); it != from.end() && into.size() < k_features_max; ++it) {
			const int n = qMax(0, it.value().toInt());
			if (n > 0) {
				into.insert(it.key(), n);
				total += n;
			}
		}
	};
	read(o.value("less").toObject(), l.m_less, l.m_total_less);
	read(o.value("more").toObject(), l.m_more, l.m_total_more);
	l.m_docs_less = qMax(0, o.value("docs_less").toInt());
	l.m_docs_more = qMax(0, o.value("docs_more").toInt());
	return l;
}

// --- the pieces -------------------------------------------------------------

QString feed_filter::fold(const QString &s) {
	const QString d = s.normalized(QString::NormalizationForm_KD);
	QString out;
	out.reserve(d.size());
	bool space = false;
	for (const QChar c : d) {
		if (c.category() == QChar::Mark_NonSpacing)
			continue;
		if (c.isSpace()) {
			space = !out.isEmpty();
			continue;
		}
		if (space) {
			out += QLatin1Char(' ');
			space = false;
		}
		out += c;
	}
	return out.toCaseFolded();
}

bool feed_filter::word_match(const QString &folded_text, const QString &pattern) {
	const QRegularExpression re = pattern_of(pattern);
	return re.isValid() && !re.pattern().isEmpty() && re.match(folded_text).hasMatch();
}

QString feed_filter::canonical_link(const QString &url) {
	QUrl u(url);
	if (!u.isValid() || u.host().isEmpty())
		return QString();
	QString host = u.host().toLower();
	if (host.startsWith(QLatin1String("www.")))
		host = host.mid(4);
	if (host.startsWith(QLatin1String("m.")))
		host = host.mid(2);
	static const QSet<QString> tracking = { "fbclid", "gclid", "dclid", "mc_cid", "mc_eid", "ref",
		                                    "ref_src", "igshid", "si", "mibextid", "__cft__",
		                                    "__tn__", "_ga", "yclid", "msclkid" };
	QUrlQuery q(u);
	QList<QPair<QString, QString>> kept;
	for (const auto &item : q.queryItems(QUrl::FullyDecoded))
		if (!item.first.startsWith(QLatin1String("utm_")) && !tracking.contains(item.first))
			kept << item;
	std::sort(kept.begin(), kept.end());
	QUrlQuery clean;
	clean.setQueryItems(kept);
	QString path = u.path();
	while (path.endsWith(QLatin1Char('/')))
		path.chop(1);
	return host + path + (kept.isEmpty() ? QString() : QLatin1Char('?') + clean.toString(QUrl::FullyEncoded));
}

QString feed_filter::domain_of(const feed_item &item) {
	const QJsonObject link = item.extra.value(QLatin1String("link")).toObject();
	QString host = QUrl(link.value(QLatin1String("url")).toString()).host().toLower();
	if (host.isEmpty())
		host = fold(link.value(QLatin1String("domain")).toString());
	if (host.startsWith(QLatin1String("www.")))
		host = host.mid(4);
	return host;
}

QString feed_filter::kind_of(const feed_item &item) {
	const QString kind = item.extra.value(QLatin1String("kind")).toString();
	if (kind == QLatin1String("reel") || kind == QLatin1String("event"))
		return kind;
	if (!shared_part(item.text).isEmpty())
		return QStringLiteral("share");
	if (item.extra.contains(QLatin1String("link")))
		return QStringLiteral("link");
	if (item.text.trimmed().isEmpty())
		return QStringLiteral("wordless");
	return QString();
}

QStringList feed_filter::features(const feed_item &item) {
	QSet<QString> seen;
	QStringList out;
	auto add = [&](const QString &f) {
		if (!seen.contains(f)) {
			seen.insert(f);
			out << f;
		}
	};
	const QString title = item.extra.value(QLatin1String("link")).toObject()
	                          .value(QLatin1String("title")).toString();
	int words = 0;
	for (const QString &w : words_of(fold(item.text + QLatin1Char(' ') + title))) {
		if (w.size() < 3 || stop_words().contains(w))
			continue;
		add(QStringLiteral("w:") + w);
		if (++words >= 200)
			break;
	}
	if (!item.author.isEmpty())
		add(QStringLiteral("a:") + item.author);
	const QString to = item.extra.value(QLatin1String("to")).toString();
	if (!to.isEmpty())
		add(QStringLiteral("g:") + to);
	const QString domain = domain_of(item);
	if (!domain.isEmpty())
		add(QStringLiteral("d:") + domain);
	const QString kind = kind_of(item);
	if (!kind.isEmpty() && kind != QLatin1String("wordless"))
		add(QStringLiteral("k:") + kind);
	if (item.extra.contains(QLatin1String("video")))
		add(QStringLiteral("h:video"));
	if (item.extra.contains(QLatin1String("pics")))
		add(QStringLiteral("h:photo"));
	return out;
}

// What a story presses its reader to do, and the stock frames that carry
// it (holder, 2026-12-05: "exactly what is being said ... without judging
// its source"). Calls to act count in either direction -- more weapons or a
// ceasefire, sanctions or an end to them -- because the measure is pressure,
// not the side it is for. One frame alone is a word; it takes two signs.
bait_report feed_filter::pressure(const QString &text) {
	bait_report r;
	const QString f = fold(text);
	struct sign { const char *re; const char *said; bool ask; };
	static const sign signs[] = {
		{ "\\b(we|you|they|europe|the west|nato|the eu)\\s+(must|need to|have to|should)\\s+(send|arm|support|stand|act|stop|defeat|"
		  "sanction|ban|boycott|fund|give|do more|step up|intervene|cut off)\\b", "tells you what must be done", true },
		{ "\\bvi\\s+(maste|behover)\\s+(skicka|stodja|sta|agera|stoppa|bojkotta|sanktionera|ge)\\b", "tells you what must be done", true },
		{ "\\b(send|arm|give|deliver)\\s+(them\\s+)?(more\\s+)?(weapons|arms|tanks|jets|missiles|ammunition|aid|money|troops)\\b|"
		  "\\bskicka\\s+(fler\\s+)?(vapen|stridsvagnar|bistand|pengar)\\b", "asks for weapons or aid to be sent", true },
		{ "\\bsign\\s+(the|our|this)\\s+(petition|letter)\\b|\\bskriv\\s+under\\b", "asks you to sign", true },
		{ "\\b(call|write to|email|contact)\\s+your\\s+(mp|representative|senator|congressman|riksdagsledamot)\\b",
		  "asks you to press a politician", true },
		{ "\\b(donate|give)\\s+(now|today|what you can)\\b|\\bskank\\s+(nu|idag)\\b|\\bswisha\\b", "asks for money", true },
		{ "\\bboycott\\b|\\bbojkotta\\b", "calls for a boycott", true },
		{ "\\b(impose|more|tougher|new)\\s+sanctions\\b|\\bsanctions\\s+now\\b|\\blift\\s+(the\\s+)?sanctions\\b|\\bsanktioner\\b",
		  "calls for sanctions or their end", true },
		{ "\\bstand\\s+with\\b|\\bsolidarity\\s+with\\b|\\bsta\\s+upp\\s+for\\b|\\bsta\\s+med\\b", "asks you to stand with a side", true },
		{ "\\bceasefire\\s+now\\b|\\bstop\\s+(the\\s+)?(war|genocide|bombing|killing)\\b|\\bvapenvila\\s+nu\\b",
		  "calls for the fighting to stop", true },
		{ "\\bunprovoked\\b|\\boprovocerad", "the “unprovoked” frame", false },
		{ "\\brules[- ]based\\s+(international\\s+)?order\\b|\\bregelbaserad", "the “rules-based order” frame", false },
		{ "\\bright\\s+side\\s+of\\s+history\\b|\\bhistoriens\\s+ratta\\s+sida\\b", "the “right side of history” frame", false },
		{ "\\bexistential\\s+threat\\b|\\bexistentiellt\\s+hot\\b", "the “existential threat” frame", false },
		{ "\\b(as\\s+long\\s+as|whatever)\\s+it\\s+takes\\b|\\bsa\\s+lange\\s+det\\s+(tar|behovs)\\b", "the “as long as it takes” frame", false },
		{ "\\bthere\\s+is\\s+no\\s+alternative\\b|\\binget\\s+alternativ\\b", "the “no alternative” frame", false },
		{ "\\bdefen[cd]e?\\s+(our|of)\\s+(democracy|freedom|values|way of life)\\b|\\bforsvara\\s+(var\\s+)?(demokrati|frihet)",
		  "the “defend our democracy” frame", false },
		{ "\\bnow\\s+is\\s+not\\s+the\\s+time\\s+to\\b", "the “now is not the time” frame", false },
		{ "\\bif\\s+you\\s+(are\\s+not|aren'?t)\\s+with\\s+us\\b|\\bwhich\\s+side\\s+are\\s+you\\s+on\\b", "the “with us or against us” frame", false },
		{ "\\bhistory\\s+will\\s+judge\\b", "the “history will judge” frame", false },
	};
	int asks = 0, frames = 0;
	for (const sign &s : signs) {
		static QHash<const char *, QRegularExpression> compiled;
		auto it = compiled.find(s.re);
		if (it == compiled.end())
			it = compiled.insert(s.re, QRegularExpression(QString::fromUtf8(s.re),
			                                              QRegularExpression::UseUnicodePropertiesOption));
		if (it->match(f).hasMatch() && !r.triggers.contains(QString::fromUtf8(s.said))) {
			r.triggers << QString::fromUtf8(s.said);
			(s.ask ? asks : frames)++;
		}
	}
	r.bait = asks >= 2 || (asks >= 1 && frames >= 1) || frames >= 3;
	return r;
}

bool feed_filter::unsure(const feed_item &item, const feed_verdict &v, const feed_rules &rules) {
	if (v.hidden)
		return false;
	if (v.less >= 0.5 && v.less < rules.learn_threshold)
		return true;
	if (!v.marked.isEmpty())
		return true;
	const QString title = item.extra.value(QLatin1String("link")).toObject().value(QLatin1String("title")).toString();
	const QString text = item.text + QLatin1Char('\n') + title;
	return !pressure(text).triggers.isEmpty() || !bait(text).triggers.isEmpty();
}

bait_report feed_filter::bait(const QString &text) {
	bait_report r;
	const QString f = fold(text);
	struct sign { const char *re; const char *said; bool strong; };
	static const sign signs[] = {
		// Not "say no": a quoted word, or yes / amen / a number, after a verb
		// that asks for a comment.
		{ "\\b(comment|type|write)\\s+([\"'“][\\p{L}\\p{N}]{1,12}[\"'”]|(yes|amen|ja)\\b|\\d{1,3}\\b)", "asks for a one-word comment", true },
		{ "\\b(kommentera|skriv|svara)\\s+[\"'“]?(ja|amen|nej|\\d{1,3})\\b", "asks for a one-word comment", true },
		{ "\\b(share|repost)\\s+(this\\s+)?(if|because|before|to)\\b|\\bplease share\\b|\\bshare this\\b", "asks to be shared", true },
		{ "\\bdela\\s+(om|detta|garna|vidare)\\b", "asks to be shared", true },
		{ "\\btag\\s+(a|your|someone|a\\s+friend)\\b|\\btagga\\s+(en|nagon|din|dina)\\b", "asks you to tag someone", true },
		{ "\\b(like|react)\\s+(if|for)\\b|\\bgilla\\s+om\\b", "asks for likes", true },
		{ "\\bonly\\s+\\d+\\s?%|\\bbara\\s+\\d+\\s?%|\\b\\d+\\s?%\\s+(of people\\s+)?(can|will|fail)", "an “only a few can” challenge", true },
		{ "\\blink\\s+in\\s+(the\\s+)?(first\\s+)?comment|\\blank(en)?\\s+i\\s+(forsta\\s+)?kommentar", "sends you to the comments", true },
		{ "\\bwho else\\b|\\bvem mer\\b", "a “who else” post", false },
		{ "\\bi bet\\b.*\\b(can'?t|cannot|won'?t)\\b|\\bjag slar vad\\b", "a dare", true },
		{ "\\b(1|one)\\s+like\\s*=", "a like-for-something post", true },
		{ "\\byou won'?t believe\\b|\\bwhat happened next\\b|\\bthis is why\\b|\\bdu kommer inte (att )?tro\\b|\\bnumber \\d+ will\\b", "a clickbait headline", false },
	};
	int strong = 0, weak = 0;
	for (const sign &s : signs) {
		static QHash<const char *, QRegularExpression> compiled;
		auto it = compiled.find(s.re);
		if (it == compiled.end())
			it = compiled.insert(s.re, QRegularExpression(QString::fromUtf8(s.re),
			                                              QRegularExpression::UseUnicodePropertiesOption));
		if (it->match(f).hasMatch() && !r.triggers.contains(QString::fromUtf8(s.said))) {
			r.triggers << QString::fromUtf8(s.said);
			(s.strong ? strong : weak)++;
		}
	}
	int letters = 0, upper = 0, emoji = 0;
	for (int i = 0; i < text.size(); ++i) {
		const QChar c = text.at(i);
		if (c.isLetter()) {
			++letters;
			upper += c.isUpper();
		}
		if (c.isHighSurrogate() && i + 1 < text.size()) {
			const char32_t u = QChar::surrogateToUcs4(c, text.at(i + 1));
			emoji += u >= 0x1F300 && u <= 0x1FAFF;
			++i;
		}
	}
	if (letters >= 20 && upper * 10 >= letters * 7) {
		r.triggers << QStringLiteral("written in capitals");
		++weak;
	}
	if (emoji >= 10) {
		r.triggers << QStringLiteral("strung with emoji");
		++weak;
	}
	static const QRegularExpression shouting(QStringLiteral("[!?]{3,}"));
	if (shouting.match(text).hasMatch()) {
		r.triggers << QStringLiteral("!!!");
		++weak;
	}
	r.bait = strong >= 1 || weak >= 2;
	return r;
}

double feed_filter::resemblance(const QString &a, const QString &b) {
	auto shingles = [](const QString &s) {
		const QStringList w = words_of(fold(s));
		QSet<QString> out;
		for (int i = 0; i + 2 < w.size(); ++i)
			out.insert(w.at(i) + QLatin1Char(' ') + w.at(i + 1) + QLatin1Char(' ') + w.at(i + 2));
		return out;
	};
	const QSet<QString> x = shingles(a), y = shingles(b);
	if (x.isEmpty() || y.isEmpty())
		return 0;
	int shared = 0;
	for (const QString &s : x)
		shared += y.contains(s);
	return double(shared) / double(x.size() + y.size() - shared);
}

// --- judging ----------------------------------------------------------------

// A story's talking points: every run of three words of its own and its
// link's headline, folded, with at most one of the three a common word or
// shorter than three letters -- "stand with ukraine" is one, "it is a" is
// not -- and none of them all digits.
QStringList feed_filter::talking_points(const feed_item &item) {
	const QString title = item.extra.value(QLatin1String("link")).toObject()
	                          .value(QLatin1String("title")).toString();
	QSet<QString> out;
	for (const QString &part : { own_words(item.text), title }) {
		const QStringList w = words_of(fold(part));
		for (int i = 0; i + 2 < w.size(); ++i) {
			int weak = 0;
			bool number = false;
			for (int k = i; k < i + 3; ++k) {
				weak += w.at(k).size() < 3 || stop_words().contains(w.at(k));
				bool digits = true;
				for (const QChar c : w.at(k))
					digits = digits && c.isDigit();
				number = number || digits;
			}
			if (weak <= 1 && !number)
				out.insert(w.at(i) + QLatin1Char(' ') + w.at(i + 1) + QLatin1Char(' ') + w.at(i + 2));
		}
	}
	QStringList l(out.cbegin(), out.cend());
	l.sort();
	return l;
}

QHash<QString, feed_verdict> feed_filter::judge(const QList<feed_item> &items,
                                                const QList<feed_item> &context) const {
	QHash<QString, feed_verdict> out;
	QList<QRegularExpression> words;
	for (const QString &w : rules.words) {
		const QRegularExpression re = pattern_of(w);
		if (re.isValid() && !re.pattern().isEmpty())
			words << re;
	}
	QSet<QString> people, places, sites;
	for (const QString &p : rules.people)
		people.insert(fold(p));
	for (const QString &p : rules.places)
		places.insert(fold(p));
	for (const QString &s : rules.sites) {
		QString d = fold(s);
		if (d.startsWith(QLatin1String("www.")))
			d = d.mid(4);
		sites.insert(d);
	}
	// The feed at large, as the learner's "everything else".
	QHash<QString, int> background;
	int background_total = 0;
	const bool learning = rules.learn && learner.examples(true) >= feed_learner::k_examples_min;
	if (learning)
		for (const feed_item &it : items)
			for (const QString &f : features(it)) {
				++background[f];
				++background_total;
			}

	// Oldest first, so the first to say a thing is the one shown.
	QList<const feed_item *> order;
	for (const feed_item &it : items)
		order << &it;
	std::stable_sort(order.begin(), order.end(),
	                 [](const feed_item *a, const feed_item *b) { return a->when < b->when; });

	auto rule_reason = [&](const feed_item &it, double *less) -> QString {
		*less = -1;
		if (rules.hidden_ids.contains(it.id))
			return QStringLiteral("You hid this story.");
		if (people.contains(fold(it.author)))
			return QStringLiteral("From %1, whom you muted.").arg(it.author);
		const QString to = it.extra.value(QLatin1String("to")).toString();
		if (!to.isEmpty() && places.contains(fold(to)))
			return QStringLiteral("In %1, which you muted.").arg(to);
		const QString domain = domain_of(it);
		for (const QString &s : sites)
			if (!domain.isEmpty() && (domain == s || domain.endsWith(QLatin1Char('.') + s)))
				return QStringLiteral("A link to %1, which you muted.").arg(domain);
		const QString title = it.extra.value(QLatin1String("link")).toObject()
		                          .value(QLatin1String("title")).toString();
		const QString folded = fold(it.text + QLatin1Char(' ') + title);
		for (int i = 0; i < words.size(); ++i) {
			const QRegularExpressionMatch m = words.at(i).match(folded);
			if (m.hasMatch())
				return QStringLiteral("Mentions “%1”.").arg(m.captured(0));
		}
		const QString kind = kind_of(it);
		if (kind == QLatin1String("reel") && rules.hide_reels)
			return QStringLiteral("A reel.");
		if (kind == QLatin1String("event") && rules.hide_events)
			return QStringLiteral("An event.");
		if (kind == QLatin1String("share") && rules.hide_shares)
			return QStringLiteral("Somebody else's post, shared.");
		if (kind == QLatin1String("link") && rules.hide_links)
			return QStringLiteral("A link to elsewhere.");
		if (kind == QLatin1String("wordless") && rules.hide_wordless)
			return QStringLiteral("No words, only a picture or a change of picture.");
		if (rules.hide_bait) {
			const bait_report b = bait(it.text + QLatin1Char('\n') + title);
			if (b.bait)
				return QStringLiteral("Engagement bait: %1.").arg(b.triggers.join(QStringLiteral(", ")));
		}
		if (rules.hide_pressure) {
			const bait_report p = pressure(it.text + QLatin1Char('\n') + title);
			if (p.bait)
				return QStringLiteral("Pressure to act: %1.").arg(p.triggers.join(QStringLiteral(", ")));
		}
		const auto model = model_hides.constFind(it.id);
		if (model != model_hides.cend())
			return model->isEmpty() ? QStringLiteral("By your own words, read by the local model.")
			                        : QStringLiteral("By your own words: %1.").arg(*model);
		if (learning) {
			QStringList why;
			*less = learner.belief(it, background, background_total, &why);
			if (*less >= rules.learn_threshold)
				return why.isEmpty() ? QStringLiteral("Like the stories you asked for less of.")
				                     : QStringLiteral("Like the stories you asked for less of: %1.")
				                         .arg(why.join(QStringLiteral(", ")));
		}
		return QString();
	};

	// Echoes: a link, a shared post, or copied words met before.
	QHash<QString, QString> first_of;   // key -> id of the story shown for it
	QHash<uint, QList<int>> by_shingle;
	QList<QSet<uint>> shingles_of;
	QList<QString> id_at;
	for (const feed_item *it : std::as_const(order)) {
		feed_verdict v;
		if (rules.shown_ids.contains(it->id)) {
			out.insert(it->id, v);
			continue;
		}
		v.reason = rule_reason(*it, &v.less);
		v.hidden = !v.reason.isEmpty();
		// The lists turned on: a list set to hide hides, one set to mark
		// says so on the card; the first to match answers.
		for (const auto &list : tie_lists) {
			const QString action = list ? rules.lists.value(list->list.id) : QString();
			if (action.isEmpty() || v.hidden || !v.marked.isEmpty())
				continue;
			QString q;
			const QString why = list->match(*it, rules.ties_off, &q);
			if (why.isEmpty())
				continue;
			v.tie = q;
			v.tie_list = list->list.id;
			if (action == QLatin1String("mark")) {
				v.marked = why;
			} else {
				v.hidden = true;
				v.reason = why;
			}
		}
		if (!v.hidden && rules.fold_echoes) {
			QStringList keys;
			const QString link = canonical_link(it->extra.value(QLatin1String("link")).toObject()
			                                        .value(QLatin1String("url")).toString());
			if (!link.isEmpty())
				keys << QStringLiteral("l:") + link;
			const QString shared = fold(shared_part(it->text));
			if (shared.size() >= 20)
				keys << QStringLiteral("s:") + shared;
			for (const QString &k : keys) {
				const auto first = first_of.constFind(k);
				if (first != first_of.cend() && first.value() != it->id) {
					v.hidden = true;
					v.echo_of = first.value();
					break;
				}
			}
			// Copied words: three-word runs mostly the same as an earlier story's.
			const QStringList w = words_of(fold(own_words(it->text)));
			QSet<uint> mine;
			if (w.size() >= k_echo_words_min)
				for (int i = 0; i + 2 < w.size(); ++i)
					mine.insert(qHash(w.at(i) + QLatin1Char(' ') + w.at(i + 1) + QLatin1Char(' ') + w.at(i + 2)));
			if (!v.hidden && !mine.isEmpty()) {
				QHash<int, int> shared_with;
				for (const uint s : std::as_const(mine))
					for (const int j : by_shingle.value(s))
						++shared_with[j];
				for (auto c = shared_with.cbegin(); c != shared_with.cend(); ++c) {
					const int other = int(shingles_of.at(c.key()).size());
					const double j = double(c.value()) / double(mine.size() + other - c.value());
					if (j >= k_echo_resemblance) {
						v.hidden = true;
						v.echo_of = id_at.at(c.key());
						break;
					}
				}
			}
			if (v.hidden) {
				const feed_item *kept = nullptr;
				for (const feed_item *o : std::as_const(order))
					if (o->id == v.echo_of)
						kept = o;
				const QString who = it->author.isEmpty() ? QStringLiteral("someone") : it->author;
				v.reason = QStringLiteral("The same as %1's story, shown.")
				             .arg(kept && !kept->author.isEmpty() ? kept->author : QStringLiteral("another"));
				out[v.echo_of].echoes << who;
			} else {
				for (const QString &k : keys)
					first_of.insert(k, it->id);
				if (!mine.isEmpty()) {
					const int index = int(shingles_of.size());
					shingles_of << mine;
					id_at << it->id;
					for (const uint s : std::as_const(mine))
						by_shingle[s] << index;
				}
			}
		}
		// Keep echoes recorded for this story by others judged earlier.
		v.echoes = out.value(it->id).echoes;
		out.insert(it->id, v);
	}

	// **Pushes**: a talking point from at least `push_posters` different
	// posters within `push_hours`, counted over every source (`context`),
	// whatever was folded already -- volume is the signal, so an echo or a
	// muted poster still counts. The stories that share pushed points are
	// one push; its oldest story still shown stays, naming the point, and
	// the others shown are folded into it.
	if (rules.push_posters > 1) {
		QHash<QString, const feed_item *> all;
		for (const feed_item &it : context)
			all.insert(it.id, &it);
		for (const feed_item &it : items)
			all.insert(it.id, &it);
		QList<const feed_item *> by_time(all.cbegin(), all.cend());
		std::stable_sort(by_time.begin(), by_time.end(), [](const feed_item *a, const feed_item *b) {
			return a->when != b->when ? a->when < b->when : a->id < b->id;
		});
		QHash<QString, QList<const feed_item *>> users;   // point -> stories, oldest first
		QHash<QString, QStringList> points_of;
		for (const feed_item *it : std::as_const(by_time)) {
			if (it->author.isEmpty())
				continue;
			const QStringList points = talking_points(*it);
			points_of.insert(it->id, points);
			for (const QString &p : points)
				users[p] << it;
		}
		// The stories inside any window of push_hours holding enough
		// different posters, per point.
		const qint64 span = qint64(rules.push_hours) * 3600;
		QHash<QString, QSet<QString>> pushed;   // point -> story ids
		QHash<QString, int> posters_of;         // point -> most different posters in one window
		for (auto u = users.cbegin(); u != users.cend(); ++u) {
			const QList<const feed_item *> &list = u.value();
			if (list.size() < rules.push_posters)
				continue;
			for (int i = 0, j = 0; i < list.size(); ++i) {
				while (j < list.size() && list.at(i)->when.secsTo(list.at(j)->when) <= span)
					++j;
				QSet<QString> who;
				for (int k = i; k < j; ++k)
					who.insert(fold(list.at(k)->author));
				if (who.size() < rules.push_posters)
					continue;
				posters_of[u.key()] = std::max(posters_of.value(u.key()), int(who.size()));
				for (int k = i; k < j; ++k)
					pushed[u.key()].insert(list.at(k)->id);
			}
		}
		// One push per group of stories joined by pushed points.
		QHash<QString, QString> parent;
		auto root = [&parent](QString r) {
			while (parent.contains(r))
				r = parent.value(r);
			return r;
		};
		for (auto p = pushed.cbegin(); p != pushed.cend(); ++p) {
			QString one;
			for (const QString &id : p.value()) {
				if (one.isEmpty()) {
					one = id;
					continue;
				}
				const QString a = root(one), b = root(id);
				if (a != b)
					parent.insert(b, a);
			}
		}
		const QString within = rules.push_hours == 24 ? QStringLiteral("a day")
		  : rules.push_hours % 24 == 0 ? QStringLiteral("%1 days").arg(rules.push_hours / 24)
		  : QStringLiteral("%1 hours").arg(rules.push_hours);
		QHash<QString, const feed_item *> kept;   // push root -> its story shown
		for (const feed_item *it : std::as_const(order)) {
			feed_verdict &v = out[it->id];
			if (v.hidden || rules.shown_ids.contains(it->id))
				continue;
			// The point of it most said, here.
			QString point;
			int most = 0;
			for (const QString &p : points_of.value(it->id))
				if (pushed.value(p).contains(it->id) && posters_of.value(p) > most) {
					point = p;
					most = posters_of.value(p);
				}
			if (point.isEmpty())
				continue;
			const QString r = root(it->id);
			const feed_item *first = kept.value(r);
			if (!first) {
				kept.insert(r, it);
				v.push = point;
				continue;
			}
			v.hidden = true;
			v.reason = QStringLiteral("Repeats “%1”, said by %2 different posters within %3; %4's story is shown.")
			             .arg(point).arg(most).arg(within)
			             .arg(first->author.isEmpty() ? QStringLiteral("another") : first->author);
			++out[first->id].push_folded;
		}
	}

	// **Floods**, last, over what is still shown: per poster and day, the
	// newest `per_day` stay and the rest are folded into the newest.
	if (rules.per_day > 0) {
		QHash<QString, QList<const feed_item *>> days;
		for (const feed_item *it : std::as_const(order)) {
			if (out.value(it->id).hidden)
				continue;
			const QString to = it->extra.value(QLatin1String("to")).toString();
			const QString who = to.isEmpty() ? it->author : to;
			days[fold(who) + QLatin1Char('|') + it->when.date().toString(Qt::ISODate)] << it;
		}
		for (auto d = days.begin(); d != days.end(); ++d) {
			QList<const feed_item *> &list = d.value();
			if (list.size() <= rules.per_day)
				continue;
			std::stable_sort(list.begin(), list.end(),
			                 [](const feed_item *a, const feed_item *b) { return a->when > b->when; });
			const feed_item *newest = list.first();
			const QString to = newest->extra.value(QLatin1String("to")).toString();
			const QString who = to.isEmpty() ? newest->author : to;
			for (int i = rules.per_day; i < list.size(); ++i) {
				feed_verdict &v = out[list.at(i)->id];
				v.hidden = true;
				v.reason = QStringLiteral("One of %1 stories from %2 that day; you see %3 a day from anyone.")
				             .arg(list.size()).arg(who).arg(rules.per_day);
			}
			out[newest->id].more_that_day = int(list.size()) - rules.per_day;
		}
	}
	return out;
}
