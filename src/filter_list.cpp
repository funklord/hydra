#include "filter_list.h"

#include "scriptlets.h"

#include <QReadLocker>
#include <QWriteLocker>

#include <QFile>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QTextStream>
#include <QUrl>

namespace {

// Cosmetic selectors that would hide a whole page if applied generically.
const char *k_generic_tags[] = {
	"div", "span", "body", "html", "a", "img", "iframe", "p", "section",
	"main", "article", "*",
};

}  // namespace

bool filter_list::parse_rule(const QString &line, filter_rule *out) {
	const QString t = line.trimmed();
	if (t.isEmpty() || t.startsWith('!') || t.startsWith('['))
		return false;   // comment or list header

	filter_rule r;
	r.text = t;
	const int hash = t.indexOf("##");
	if (hash >= 0 &&
	    t.mid(hash + 2).startsWith(QLatin1String("+js("))) {
		// **Checked before the cosmetic branch, because `##` is all the two
		// share.** The catalog, the argument rules and the scope requirement
		// are applied by `evaluate()` through `scriptlets::parse_call`, which
		// is the same classifier a subscribed list goes through -- a second
		// parser for this syntax is how the two would come to disagree.
		r.scriptlet = true;
		r.scope     = t.left(hash);
	} else if (hash >= 0) {
		r.cosmetic = true;
		r.scope    = t.left(hash);
	} else {
		r.cosmetic = false;
		if (t.startsWith("||")) {
			const int end = t.indexOf('^');
			r.scope = (end > 2) ? t.mid(2, end - 2) : t.mid(2);
		}
	}
	*out = r;
	return true;
}

QRegularExpression filter_list::pattern_regex(const QString &pattern) {
	QString p = pattern, re;
	if (p.startsWith(QLatin1String("||"))) {
		re = QStringLiteral("^[a-z][a-z0-9+.-]*://([^/?#]*\\.)?");
		p = p.mid(2);
	} else if (p.startsWith(QLatin1Char('|'))) {
		re = QStringLiteral("^");
		p = p.mid(1);
	}
	bool end = false;
	if (p.endsWith(QLatin1Char('|'))) {
		end = true;
		p.chop(1);
	}
	for (const QChar c : p) {
		if (c == QLatin1Char('*'))
			re += QStringLiteral(".*");
		else if (c == QLatin1Char('^'))
			re += QStringLiteral("(?:[^a-z0-9_.%-]|$)");
		else
			re += QRegularExpression::escape(QString(c));
	}
	if (end)
		re += QLatin1Char('$');
	return QRegularExpression(re, QRegularExpression::CaseInsensitiveOption);
}

namespace {
// Where a `||` pattern's host ends: at the first character a host cannot
// hold. What follows it, beyond a lone `^`, makes the rule more than a host.
int host_end(const QString &p) {
	for (int i = 2; i < p.size(); ++i) {
		const QChar c = p.at(i);
		if (c == QLatin1Char('/') || c == QLatin1Char('^') || c == QLatin1Char('*') ||
		    c == QLatin1Char('?') || c == QLatin1Char(':') || c == QLatin1Char('|'))
			return i;
	}
	return int(p.size());
}
bool host_only(const QString &p, int end) {
	const QString rest = p.mid(end);
	return rest.isEmpty() || rest == QLatin1String("^") || rest == QLatin1String("^|");
}
}  // namespace

bool filter_list::matches(const QString &pattern, const QString &url) {
	QString p = pattern;
	// `||host/path^` and every other `||` pattern that is more than a host:
	// the whole address against the regex. The branch below compared the
	// path with the host and never matched.
	if (p.startsWith("||") && !host_only(p, host_end(p)))
		return pattern_regex(p).match(url).hasMatch();
	// `||host^` -- anchored at a domain boundary.
	if (p.startsWith("||")) {
		p.remove(0, 2);
		const int caret = p.indexOf('^');
		if (caret >= 0)
			p = p.left(caret);
		if (p.isEmpty())
			return false;
		const QString host = QUrl(url).host();
		return host == p || host.endsWith("." + p);
	}
	// Bare substring; `*` is the only wildcard worth supporting here.
	if (p.contains('*')) {
		const QStringList parts = p.split('*', Qt::SkipEmptyParts);
		int at = 0;
		for (const QString &part : parts) {
			at = url.indexOf(part, at);
			if (at < 0)
				return false;
			at += part.size();
		}
		return true;
	}
	return !p.isEmpty() && url.contains(p);
}

namespace {

// The host with its public suffix taken off, by the rule `site_matches`
// states: one or two of them.
QStringList stems_of(const QString &host) {
	const QStringList labels = host.split(QLatin1Char('.'));
	QStringList stems;
	if (labels.size() >= 2)
		stems << labels.mid(0, labels.size() - 1).join(QLatin1Char('.'));
	if (labels.size() >= 3 && labels.last().size() == 2 &&
	    labels.at(labels.size() - 2).size() <= 3)
		stems << labels.mid(0, labels.size() - 2).join(QLatin1Char('.'));
	return stems;
}

}  // namespace

bool filter_list::site_matches(const QString &entry, const QString &host) {
	if (entry.isEmpty() || host.isEmpty())
		return false;
	if (!entry.endsWith(QLatin1String(".*")))
		return host == entry || host.endsWith(QLatin1Char('.') + entry);
	const QString base = entry.chopped(2);
	if (base.isEmpty())
		return false;
	for (const QString &stem : stems_of(host))
		if (stem == base || stem.endsWith(QLatin1Char('.') + base))
			return true;
	return false;
}

QStringList filter_list::entity_keys(const QString &host) {
	QStringList keys;
	for (QString h : stems_of(host))
		for (;;) {
			if (!keys.contains(h + QLatin1String(".*")))
				keys << h + QLatin1String(".*");
			const int dot = h.indexOf(QLatin1Char('.'));
			if (dot < 0)
				break;
			h = h.mid(dot + 1);
		}
	return keys;
}

bool filter_list::scope_matches(const QString &scope, const QString &host) {
	if (scope.isEmpty() || host.isEmpty())
		return false;
	bool hit = false;
	for (QString e : scope.split(QLatin1Char(','))) {
		e = e.trimmed();
		const bool negated = e.startsWith(QLatin1Char('~'));
		if (negated)
			e = e.mid(1);
		if (e.isEmpty())
			continue;
		const bool m = site_matches(e, host);
		if (negated && m)
			return false;
		if (!negated && m)
			hit = true;
	}
	return hit;
}

bool filter_list::split_style(const QString &selector, QString *base, QString *declarations) {
	const QString v = selector.trimmed();
	const int at = v.lastIndexOf(QLatin1String(":style("));
	if (at <= 0 || !v.endsWith(QLatin1Char(')')))
		return false;
	if (base)
		*base = v.left(at).trimmed();
	if (declarations)
		*declarations = v.mid(at + 7, v.size() - at - 8).trimmed();
	return true;
}

QString filter_list::why_style_unsafe(const QString &declarations) {
	const QString d = declarations.trimmed();
	if (d.isEmpty())
		return QStringLiteral("a :style() with nothing in it");
	if (d.size() > 300)
		return QStringLiteral("a :style() absurdly long");
	// The selector's own refusals, less `;`, which separates declarations
	// here; and `<` and `>`, which no declaration a list writes needs.
	for (const QChar c : d) {
		if (c == '{' || c == '}' || c == '@' || c == '\\' || c == '<' || c == '>')
			return QString("a :style() cannot contain \"%1\"").arg(c);
		if (c.category() == QChar::Other_Control)
			return QStringLiteral("a :style() cannot contain control characters");
	}
	if (d.contains(QLatin1String("/*")) || d.contains(QLatin1String("*/")))
		return QStringLiteral("a :style() cannot contain a comment");
	// **Nothing that fetches.** A declaration that loads a resource -- a
	// background `url(...)` on an attribute selector -- can send what a
	// page holds to somebody else's server, which is more than styling.
	// uBlock refuses `url(` for the same reason; the other loaders are its
	// relatives, and the old engines' script hooks are refused by name.
	static const QRegularExpression loads(
	  QStringLiteral("(?:url|image|image-set|-webkit-image-set|cross-fade|element|"
	                 "expression|src|attr)\\s*\\(|-moz-binding|behavior\\s*:"),
	  QRegularExpression::CaseInsensitiveOption);
	if (loads.match(d).hasMatch())
		return QStringLiteral("a :style() cannot load anything");
	static const QRegularExpression declaration(
	  QStringLiteral("^\\s*-{0,2}[a-zA-Z][a-zA-Z0-9-]*\\s*:[^:]+$"));
	for (const QString &one : d.split(QLatin1Char(';'), Qt::SkipEmptyParts))
		if (!one.trimmed().isEmpty() && !declaration.match(one).hasMatch())
			return QString("\"%1\" is not a declaration").arg(one.trimmed().left(60));
	return QString();
}

QString filter_list::why_selector_unsafe(const QString &selector) {
	const QString v = selector.trimmed();
	if (v.isEmpty())
		return QStringLiteral("empty selector");
	QString base, declarations;
	if (split_style(v, &base, &declarations)) {
		if (split_style(base, nullptr, nullptr))
			return QStringLiteral("two :style() in one rule");
		const QString bad = why_style_unsafe(declarations);
		return bad.isEmpty() ? why_selector_unsafe(base) : bad;
	}
	// The same ceiling `site_rules::why_unsafe` uses, and for the same reason:
	// a rule nobody can read is a rule nobody reviewed.
	if (v.size() > 200)
		return QStringLiteral("absurdly long");
	// **The characters that end a selector and start something else.** `{` and
	// `}` are the escape; `;` ends a declaration once escaped; `@` begins an
	// at-rule; `/*` hides the rest of the line from the parser, closing brace
	// included. A CSS selector needs none of them.
	for (const QChar c : v) {
		if (c == '{' || c == '}' || c == ';' || c == '@' || c == '\\')
			return QString("a selector cannot contain \"%1\"").arg(c);
		if (c.category() == QChar::Other_Control)
			return QStringLiteral("a selector cannot contain control characters");
	}
	if (v.contains(QLatin1String("/*")) || v.contains(QLatin1String("*/")))
		return QStringLiteral("a selector cannot contain a comment");
	return QString();
}

bool filter_list::cosmetic_matches(const QString &selector, const picked_element &e) {
	if (!e.is_valid())
		return false;
	// The rightmost compound is the one that describes the target element;
	// anything to its left constrains ancestors we cannot see from here.
	QString last = selector.trimmed();
	for (const QChar sep : {QChar(' '), QChar('>'), QChar('+'), QChar('~')}) {
		const int at = last.lastIndexOf(sep);
		if (at >= 0)
			last = last.mid(at + 1);
	}
	last = last.trimmed();
	if (last.isEmpty())
		return false;

	// Split "tag#id.a.b" into its parts, keeping the leading tag if present.
	QString tag, token;
	QStringList ids, classes;
	QChar kind = QChar(' ');
	auto flush = [&] {
		if (token.isEmpty())
			return;
		if (kind == QChar('#'))      ids << token;
		else if (kind == QChar('.')) classes << token;
		else                         tag = token.toLower();
		token.clear();
	};
	for (const QChar c : last) {
		if (c == QChar('#') || c == QChar('.')) { flush(); kind = c; continue; }
		if (c == QChar('[') || c == QChar(':')) break;   // attribute/pseudo: not checked
		token.append(c);
	}
	flush();

	if (!tag.isEmpty() && tag != "*" && tag != e.tag)
		return false;
	for (const QString &id : ids)
		if (id != e.id)
			return false;
	for (const QString &c : classes)
		if (!e.classes.contains(c))
			return false;
	return !tag.isEmpty() || !ids.isEmpty() || !classes.isEmpty();
}

dry_run filter_list::evaluate(const filter_rule &r, const QStringList &observed,
                               const QString &site_host,
                               const picked_element &picked) {
	dry_run out;

	// --- Static breadth check: reject dangerously broad rules (sec 12.4).
	if (r.scriptlet) {
		// **The same three refusals a subscribed list meets**, by the same
		// call, because a rule typed here and a rule fetched from a list are
		// the same text with the same powers.
		if (r.scope.isEmpty()) {
			out.rejected = true;
			out.reason   = "A scriptlet with no domain would patch every page.";
			return out;
		}
		const int at = r.text.indexOf("##");
		QString inside = r.text.mid(at + 2).trimmed();
		if (!inside.endsWith(QLatin1Char(')'))) {
			out.rejected = true;
			out.reason   = "Not a scriptlet call: it does not close its "
			                "parenthesis.";
			return out;
		}
		inside = inside.mid(4, inside.size() - 5);
		scriptlet_call call;
		QString why;
		if (!scriptlets::parse_call(inside, &call, &why)) {
			out.rejected = true;
			out.reason   = QString("Not a scriptlet this build runs: %1.")
			                   .arg(why);
			return out;
		}
		// **The trusted class is refused in this list, and that is a
		// judgement rather than a limitation of the parser.** Trust is a
		// statement about a publisher -- the settings page asks it per
		// subscription. This list has no publisher: it holds what a person
		// typed AND what they accepted from the model, and nothing in the
		// file distinguishes the two once it is written. So the powers that
		// act on a page's behalf stay with lists somebody vouched for.
		if (scriptlets::requires_trust(call.name)) {
			out.rejected = true;
			out.reason   = QString("\"%1\" acts on the page's behalf, so it "
			                        "runs only from a subscribed list marked "
			                        "trusted.").arg(call.name);
			return out;
		}
		// Nothing to simulate: a scriptlet matches no URL and hides no
		// element, so an empty `would_block` here is the honest answer rather
		// than a dry run that found nothing.
		return out;
	}
	if (r.cosmetic) {
		const QString selector = r.text.mid(r.text.indexOf("##") + 2).trimmed();
		if (r.scope.isEmpty()) {
			out.rejected = true;
			out.reason   = "Cosmetic rule with no domain would apply to every site.";
			return out;
		}
		for (const char *tag : k_generic_tags) {
			if (selector == QLatin1String(tag)) {
				out.rejected = true;
				out.reason   = QString("Selector \"%1\" hides a generic element.")
				                   .arg(selector);
				return out;
			}
		}
		const QString unsafe = why_selector_unsafe(selector);
		if (!unsafe.isEmpty()) {
			out.rejected = true;
			out.reason   = QString("Not a selector: %1.").arg(unsafe);
			return out;
		}
	} else {
		QString host = r.scope;
		if (host.isEmpty()) {
			out.rejected = true;
			out.reason   = "Network rule with no host would match everywhere.";
			return out;
		}
		// A rule that matches a whole TLD ("||com^") is never right.
		if (!host.contains('.')) {
			out.rejected = true;
			out.reason   = QString("\"%1\" matches an entire TLD.").arg(host);
			return out;
		}
		// Blocking the site's own origin would break the page it is meant to fix.
		if (!site_host.isEmpty() &&
		    (site_host == host || site_host.endsWith("." + host))) {
			out.rejected = true;
			out.reason   = QString("\"%1\" would block the page's own origin.")
			                   .arg(host);
			return out;
		}
	}

	// --- Simulation: show exactly what it would have blocked (sec 12.4).
	if (r.cosmetic && picked.is_valid()) {
		out.cosmetic_checked = true;
		out.cosmetic_hits =
		  cosmetic_matches(r.text.mid(r.text.indexOf("##") + 2).trimmed(), picked);
	}
	if (!r.cosmetic) {
		for (const QString &url : observed)
			if (matches(r.text, url))
				out.would_block << url;
	}
	return out;
}

bool filter_list::remove(const QString &text) {
	QWriteLocker locker(&m_lock);
	for (int i = 0; i < m_rules.size(); ++i) {
		if (m_rules[i].text != text)
			continue;
		m_rules.removeAt(i);
		reindex();
		return true;
	}
	return false;
}

bool filter_list::contains(const QString &text) const {
	QReadLocker locker(&m_lock);
	return contains_locked(text);
}

// Same test, for callers that already hold the lock. Taking it twice is not a
// deadlock with QReadWriteLock's default non-recursive mode -- it is a hang.
bool filter_list::contains_locked(const QString &text) const {
	for (const filter_rule &r : m_rules)
		if (r.text == text)
			return true;
	return false;
}

void filter_list::replace(const QList<filter_rule> &rules) {
	QWriteLocker locker(&m_lock);
	m_rules.clear();
	m_compiled.clear();
	m_by_host.clear();
	m_by_host_path.clear();
	m_regex.clear();
	m_by_token.clear();
	m_untokenised.clear();
	// Deduplicated rather than trusting the caller: two subscriptions overlap
	// by design -- an annoyance list and a base list share rules -- and a
	// duplicate in the index is a duplicate in every bucket it is filed under.
	//
	// **With a set, not `contains_locked`.** That scans every rule kept so
	// far, so a replace was quadratic: EasyList and uBlock filters together
	// are about 60,000 rules, and measured against the holder's cached copies
	// this call took 55 seconds -- on the UI thread, holding the write lock
	// the request interceptor waits on. It was the settings dialog's freeze
	// on the Trusted box, which the debounce above it could only make happen
	// once instead of twice.
	QSet<QString> seen;
	seen.reserve(rules.size());
	for (const filter_rule &r : rules) {
		if (seen.contains(r.text))
			continue;
		seen.insert(r.text);
		m_rules.push_back(r);
		index_one(m_rules.size() - 1);
	}
}

void filter_list::add(const filter_rule &r) {
	QWriteLocker locker(&m_lock);
	if (!contains_locked(r.text)) {
		m_rules.push_back(r);
		index_one(m_rules.size() - 1);
	}
}

// The longest run of letters and digits in a pattern, lowercased -- the token a
// rule is filed under. Four characters is the floor: shorter than that and the
// bucket holds most of the list, which is the linear scan again with a hash in
// front of it.
// **A run is only a usable token if the pattern pins both its ends.** This
// took the longest run of letters and digits anywhere in the pattern, and a
// run touching a `*` or the end of a floating pattern is not one the index
// can look up: both absorb letters and digits, so what the pattern calls
// `banner` can be `banner9` in the URL -- and a URL is tokenised into whole
// runs, so the bucket named `banner` is never consulted.
//
// Measured: `*banner*.gif` was filed under `banner`, while
// `other.example/a/banner9.gif` yields the tokens `https`, `other`,
// `example`, `banner9`, so the rule never fired. The differential check
// beside the benchmark in `test_bundle` found it the moment a wildcard was
// put in the fixture -- every rule there had been host-anchored or a plain
// substring whose token happened to be a whole run in the URL.
//
// A run with a separator on each side is safe, because a separator in the
// pattern has to be a separator in the URL too: `*/track/*` keeps `track`.
// A pattern that can offer nothing goes to `m_untokenised`, which is tested
// for every request and is exactly what that list is for.
QString filter_list::literal_of(const QString &pattern) {
	QString p = pattern;
	if (p.startsWith(QLatin1String("||")))
		p = p.mid(2);
	else if (p.startsWith(QLatin1Char('|')))
		p = p.mid(1);
	QString best, run;
	for (const QChar c : p) {
		if (c == QLatin1Char('*') || c == QLatin1Char('^') || c == QLatin1Char('|')) {
			if (run.size() > best.size())
				best = run;
			run.clear();
		} else {
			run += c;
		}
	}
	if (run.size() > best.size())
		best = run;
	return best.size() >= 3 ? best.toLower() : QString();
}

QString filter_list::token_of(const QString &pattern) {
	QString best;
	const int n = pattern.size();
	int i = 0;
	while (i < n) {
		if (!pattern.at(i).isLetterOrNumber()) {
			++i;
			continue;
		}
		int j = i;
		while (j < n && pattern.at(j).isLetterOrNumber())
			++j;
		// `i > 0` and `j < n`: a run at either end of the pattern is unpinned,
		// because a substring or wildcard rule floats -- anything may precede
		// and follow it in the URL, including more letters and digits.
		const bool pinned_left  = i > 0 && pattern.at(i - 1) != QLatin1Char('*');
		const bool pinned_right = j < n && pattern.at(j) != QLatin1Char('*');
		if (pinned_left && pinned_right && j - i > best.size())
			best = pattern.mid(i, j - i).toLower();
		i = j;
	}
	return best.size() >= 4 ? best : QString();
}

// The same decomposition of a URL: every run of four or more, so a rule filed
// under any of them is reached. Deliberately every run rather than the longest
// -- the rule chose its own token and this side does not know which.
QStringList filter_list::tokens_in(const QString &url) {
	QStringList out;
	QString run;
	for (const QChar c : url) {
		if (c.isLetterOrNumber()) {
			run.append(c.toLower());
		} else {
			if (run.size() >= 4) out << run;
			run.clear();
		}
	}
	if (run.size() >= 4) out << run;
	return out;
}

// Called with the write lock held. `m_compiled[i]` must not exist yet.
void filter_list::index_one(int i) {
	const filter_rule &r = m_rules[i];
	compiled c;
	if (r.cosmetic || r.scriptlet) {
		// Present so the two lists stay index-parallel; never consulted by
		// `blocks()`, which reaches a rule only through the host, substring
		// and wildcard tables and neither kind is entered in them.
		//
		// **A scriptlet rule has to be excluded here explicitly.** With
		// `cosmetic` false it fell through to the substring branch and became
		// a network needle holding the whole line, spaces and parentheses
		// included -- unmatchable rather than dangerous, but a rule in the
		// index pretending to be something it is not.
		m_compiled.push_back(c);
		return;
	}
	QString p = r.text;
	// **More than a host: indexed by its host, matched by its regex.** This
	// went to the branch below, which keyed `||host/path^` under the string
	// `host/path` -- a key no request host can equal -- so every such rule in
	// a subscription was counted as in use and never matched. 2640 of the
	// 44361 host-anchored rules in the holder's lists, measured 2026-10-29.
	if (p.startsWith(QLatin1String("||")) && !host_only(p, host_end(p))) {
		const int end = host_end(p);
		c.rx = pattern_regex(p);
		c.literal = literal_of(p);
		const QString h = p.mid(2, end - 2).toLower();
		// A wildcard right after a partial host -- `||animeflv.*/api/pop.php`
		// -- has no host to index under, and is always tried.
		if (h.isEmpty() || h.endsWith(QLatin1Char('.')) ||
		    (end < p.size() && p.at(end) == QLatin1Char('*'))) {
			c.k = compiled::kind::regex;
			m_compiled.push_back(c);
			m_regex.append(i);
		} else {
			c.k    = compiled::kind::host_path;
			c.host = h;
			m_compiled.push_back(c);
			m_by_host_path[h].append(i);
		}
		return;
	}
	if (p.startsWith(QLatin1String("||"))) {
		p.remove(0, 2);
		const int caret = p.indexOf('^');
		if (caret >= 0)
			p = p.left(caret);
		c.k    = compiled::kind::host;
		c.host = p.toLower();
		m_compiled.push_back(c);
		if (!c.host.isEmpty())
			m_by_host[c.host].append(i);
		return;
	}
	if (p.contains('*')) {
		c.k     = compiled::kind::wildcard;
		c.parts = p.split('*', Qt::SkipEmptyParts);
	} else {
		c.k      = compiled::kind::substring;
		c.needle = p;
	}
	m_compiled.push_back(c);
	if (p.isEmpty())
		return;
	const QString tok = token_of(p);
	if (tok.isEmpty())
		m_untokenised.append(i);
	else
		m_by_token[tok].append(i);
}

// Called with the write lock held. Whole-list, for the paths that move indices
// under the existing entries -- which is `remove()` and nothing else.
void filter_list::reindex() {
	m_compiled.clear();
	m_by_host.clear();
	m_by_host_path.clear();
	m_regex.clear();
	m_by_token.clear();
	m_untokenised.clear();
	m_compiled.reserve(m_rules.size());
	for (int i = 0; i < m_rules.size(); ++i)
		index_one(i);
}

QString filter_list::host_rule_for(const QString &host) const {
	QReadLocker locker(&m_lock);
	if (m_compiled.size() != m_rules.size())
		return QString();
	const QString h = host.toLower();
	for (int at = 0; at >= 0 && at < h.size(); at = h.indexOf('.', at + 1) + 1) {
		const auto it = m_by_host.constFind(h.mid(at));
		if (it != m_by_host.cend() && !it->isEmpty())
			return m_rules.at(it->first()).text;
		// The step wraps to 0 once no dot is left; `blocks` stops the same way.
		if (h.indexOf('.', at) < 0)
			break;
	}
	return QString();
}

bool filter_list::blocks(const QString &url, const QString &site_host) const {
	// Read-locked: this is the one method called off the UI thread -- the
	// interceptor runs on Qt WebEngine's own thread -- while rules are added and
	// removed on the UI thread as the user accepts them. `rules()` hands out a
	// reference and stays UI-thread-only by contract; this does not.
	// `site_host` is unused, and that is a statement about the syntax rather than
	// an oversight. **A network rule here applies on every site.**
	//
	// This looked like a bug worth fixing -- `filter_rule::scope` is documented
	// as "domain for a site-specific rule" and blocks() ignored it -- and
	// filtering by it turned out to be exactly wrong. `parse_rule` fills `scope`
	// with two different things: for a cosmetic rule it is the site the rule
	// applies *on*, and for `||host^` it is the host being blocked. `evaluate()`
	// depends on the second meaning for its breadth check, which is why the field
	// reads as dual rather than confused. Comparing a blocked host against the
	// visiting site would have matched almost nothing and quietly disabled every
	// network rule -- a whole feature turned off by a change that reads as a fix.
	//
	// Per-site network rules would need `$domain=`, which this parser does not
	// implement. Until it does, the honest behaviour is the EasyList default:
	// network rules are global, and the per-site lever is the shield's ads
	// setting, which `request_filter` checks before ever calling this.
	Q_UNUSED(site_host);
	QReadLocker locker(&m_lock);
	if (m_compiled.size() != m_rules.size())
		return false;   // never seen; the index is rebuilt with every change

	// **The URL is parsed once**, which is the single biggest thing this
	// function used to get wrong: `matches()` built a `QUrl` for every
	// host-anchored rule it tried.
	const QString host = QUrl(url).host().toLower();
	// For the literal checks: lowercased once, then searched case-sensitively.
	const QString lower = url.toLower();

	// Host-anchored: the URL's own host and each parent domain.
	for (int at = 0; at >= 0 && at < host.size();
	      at = host.indexOf('.', at + 1) + 1) {
		const auto it = m_by_host.constFind(host.mid(at));
		if (it != m_by_host.cend() && !it->isEmpty())
			return true;
		const auto paths = m_by_host_path.constFind(host.mid(at));
		if (paths != m_by_host_path.cend())
			for (int i : *paths) {
				const compiled &c = m_compiled[i];
				if (!c.literal.isEmpty() && !lower.contains(c.literal))
					continue;
				if (c.rx.match(url).hasMatch())
					return true;
			}
		if (host.indexOf('.', at) < 0)
			break;
	}

	auto try_rules = [&](const QList<int> &ids) {
		for (int i : ids) {
			const compiled &c = m_compiled[i];
			if (c.k == compiled::kind::substring) {
				if (!c.needle.isEmpty() && url.contains(c.needle))
					return true;
			} else if (c.k == compiled::kind::wildcard) {
				int cursor = 0;
				bool all = true;
				for (const QString &part : c.parts) {
					cursor = url.indexOf(part, cursor);
					if (cursor < 0) { all = false; break; }
					cursor += part.size();
				}
				if (all && !c.parts.isEmpty())
					return true;
			}
		}
		return false;
	};

	for (int i : m_regex) {
		const compiled &c = m_compiled[i];
		if (!c.literal.isEmpty() && !lower.contains(c.literal))
			continue;
		if (c.rx.match(url).hasMatch())
			return true;
	}
	if (try_rules(m_untokenised))
		return true;
	for (const QString &tok : tokens_in(url)) {
		const auto it = m_by_token.constFind(tok);
		if (it != m_by_token.cend() && try_rules(*it))
			return true;
	}
	return false;
}

bool filter_list::load(const QString &path) {
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
		return false;
	QWriteLocker locker(&m_lock);
	m_rules.clear();
	m_compiled.clear();
	m_by_host.clear();
	m_by_host_path.clear();
	m_regex.clear();
	m_by_token.clear();
	m_untokenised.clear();
	m_undone.clear();
	QTextStream in(&f);
	// **A rule's note is the comment line in front of it**, which is how
	// `save` writes it. Nothing read it back, so every note -- the model's
	// reason for a rule, which is what the person approved it on -- was gone
	// after the first restart, and a settings backup made after that had
	// none to carry. The file's own two header lines are comments too, and
	// are not anybody's note.
	QString note;
	while (!in.atEnd()) {
		const QString line = in.readLine();
		static const QString undone_tag = QStringLiteral("! hydra-undone ");
		if (line.startsWith(undone_tag)) {
			const QString rest = line.mid(undone_tag.size()).trimmed();
			const int sp = rest.indexOf(' ');
			if (sp > 0)
				m_undone.insert(rest.mid(sp + 1).trimmed(), rest.left(sp));
			note.clear();
			continue;
		}
		if (line.startsWith(QLatin1String("! "))) {
			const bool header = line.startsWith(QLatin1String("! Hydra AI/user-authored")) ||
			                    line.startsWith(QLatin1String("! EasyList so upstream"));
			note = header ? QString() : line.mid(2).trimmed();
			continue;
		}
		filter_rule r;
		if (parse_rule(line, &r)) {
			r.note = note;
			m_rules.push_back(r);
			index_one(m_rules.size() - 1);
		}
		note.clear();
	}
	return true;
}

// **Atomic, and able to fail -- the same two faults `tree_outline::save` had.**
// This file is the user's and the model's own filter rules, kept apart from
// any imported EasyList precisely because they are expensive to recreate, and
// it is written from the same persistence path as the tree. A truncate-then-
// write leaves a half-list that parses, with the rules from the top of the set
// in it and none of the rest.
//
// The second fault was quieter: `QTextStream` buffers, so every write landed
// after the last statement of the function and the unconditional `return true`
// reported success before any of it reached the disk. `commit()` is the first
// thing here that can say the bytes arrived.
//
// The stream is scoped so it flushes into the temporary before `commit()`
// renames it; left to the end of the function the order reverses and commit
// publishes a file missing its tail.
bool filter_list::save(const QString &path) const {
	QSaveFile f(path);
	if (!f.open(QIODevice::WriteOnly | QIODevice::Text))
		return false;
	{
		QTextStream out(&f);
		out << "! Hydra AI/user-authored filters — kept apart from imported\n"
		    << "! EasyList so upstream updates never clobber these (arch §12.5).\n";
		for (const filter_rule &r : m_rules) {
			// One line, or the rest of a note -- from a model, or a backup
			// somebody edited -- would load as a rule of its own.
			QString note = r.note;
			static const QRegularExpression breaks(
			  QStringLiteral("[\\x{00}-\\x{1f}\\x{7f}\\x{85}\\x{2028}\\x{2029}]+"));
			note = note.replace(breaks, QStringLiteral(" ")).trimmed();
			if (!note.isEmpty())
				out << "! " << note << "\n";
			out << r.text << "\n";
		}
		for (auto it = m_undone.cbegin(); it != m_undone.cend(); ++it)
			out << "! hydra-undone " << it.value() << " " << it.key() << "\n";
	}
	return f.commit();
}

void filter_list::mark_undone(const QString &text, const QString &host) {
	const QString t = text.trimmed();
	const QString h = host.trimmed();
	// A host with a space in it would not read back; neither is a real host.
	if (t.isEmpty() || h.isEmpty() || h.contains(' '))
		return;
	QWriteLocker locker(&m_lock);
	m_undone.insert(t, h);
}

QString filter_list::undone_on(const QString &text) const {
	QReadLocker locker(&m_lock);
	return m_undone.value(text.trimmed());
}

QStringList filter_list::undone_for(const QString &host) const {
	QReadLocker locker(&m_lock);
	QStringList out;
	for (auto it = m_undone.cbegin(); it != m_undone.cend(); ++it)
		if (it.value() == host)
			out << it.key();
	out.sort();
	return out;
}
