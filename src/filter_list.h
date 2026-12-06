#pragma once

#include "element_picker.h"

#include <QHash>
#include <QList>
#include <QReadWriteLock>
#include <QRegularExpression>
#include <QString>
#include <QStringList>

// One filter rule in EasyList / uBO syntax (architecture doc sec 12.3).
struct filter_rule {
	QString text;        // "||ads.example.com^" or "example.com##.ad-banner"
	bool    cosmetic = false;
	// **A scriptlet rule is a third kind, not a cosmetic one with an odd
	// selector.** `site.example##+js(name, arg)` shares the `##` separator and
	// nothing else: there is no selector, nothing is hidden, and no URL is
	// matched. It was read as cosmetic before this flag existed, which gave
	// the page a stylesheet rule whose selector was `+js(...)` -- refused by
	// the CSS parser, so the rule sat in the list looking accepted and did
	// nothing at all.
	bool    scriptlet = false;
	QString scope;       // domain for a site-specific rule, empty = generic
	QString note;        // why it was proposed, if it came from the AI
};

// What a rule would do, computed before it is accepted (architecture doc sec 12.4).
struct dry_run {
	QStringList would_block;   // observed URLs this rule matches
	bool        rejected = false;
	QString     reason;        // set when statically rejected as too broad
	// For a cosmetic rule: does it actually hit the element the user picked?
	// `checked` is false when there was nothing picked to check against.
	bool        cosmetic_checked = false;
	bool        cosmetic_hits    = false;
};

// The AI/user-authored filter list, kept deliberately apart from any imported
// EasyList so a scheduled upstream update never clobbers custom rules (sec 12.5).
//
// The validation half of sec 12.4 is the safety core here, and it is the same
// shape as the reorganizer's invariant check: nothing reaches the accept UI
// until a static breadth check and a simulation against real observed requests
// have both run. A rule that would hide a generic tag globally, match a whole
// TLD, or block a first-party essential is rejected outright rather than shown
// with a warning, because a filter that breaks a page is indistinguishable from
// a broken browser to the person using it.
class filter_list {
public:
	bool load(const QString &path);
	bool save(const QString &path) const;

	// UI thread only: this hands out a reference into the list, so it must not be
	// held while another thread could be adding a rule. `blocks()` is the
	// cross-thread entry point and takes a read lock of its own.
	const QList<filter_rule> &rules() const { return m_rules; }
	bool contains(const QString &text) const;
	void add(const filter_rule &r);

	// **Replace the whole set under one write lock.** For the subscribed list,
	// which is rebuilt from the cached bodies whenever a fetch promotes one --
	// and `request_filter` reads it from the interceptor thread while that
	// happens. Clearing and then adding thousands of rules would take the
	// lock thousands of times, and between any two of them a request would
	// see a half-filled list: not a crash, since every read holds the lock,
	// but a window in which the page somebody is loading is matched against
	// some of the rules. One lock has no such window.
	//
	// Swapping the whole `filter_list` object instead would be worse: the
	// pointer is read by another thread, and deleting the old one is how a
	// reader is handed freed memory. The lock is the mechanism that already
	// exists for this.
	void replace(const QList<filter_rule> &rules);

	// Take one back out, by its exact text. Accepting a rule was reversible only
	// by hand-editing `filters-ai.txt` until now, which is a poor answer for a
	// list built by accepting AI proposals one at a time -- the whole design
	// assumes some of them will turn out wrong. Returns false when there was no
	// such rule, so a caller can tell "removed" from "never there".
	bool remove(const QString &text);

	// **A rule somebody undid because it broke a site** (sec 12's "this rule
	// broke the site" revert, which "feeds back as a negative signal"). The
	// revert used to remove the rule and forget it, so the same proposal could
	// come back for the same site and be offered as new. Kept in this list's
	// file as `! hydra-undone <host> <rule>` -- a comment to every other
	// reader of the format -- and consulted before a proposal is offered.
	void mark_undone(const QString &text, const QString &host);
	// The site it broke, or empty if it never was undone.
	QString undone_on(const QString &text) const;
	// Every rule undone on this host, for telling the model not to repeat them.
	QStringList undone_for(const QString &host) const;

	// Does this URL match any accepted network rule?
	bool blocks(const QString &url, const QString &site_host) const;

	// The text of a rule that blocks this host whole -- `||host^` with
	// nothing after it, for the host or a parent -- or empty. What a page
	// warning names (`request_filter::page_block`): uBlock's strict blocking
	// is for these, and not for a path rule that a page's address merely
	// contains.
	QString host_rule_for(const QString &host) const;

	// Static breadth check plus simulation against `observed` (sec 12.4).
	static dry_run evaluate(const filter_rule &r, const QStringList &observed,
	                         const QString &site_host,
	                         const picked_element &picked = picked_element{});

	// Would this cosmetic selector hide the picked element?
	//
	// Approximate on purpose: matching a full selector needs a live DOM, which
	// is not available here. This checks the selector's *rightmost* compound --
	// the part that names the element itself -- against the element's tag, id
	// and classes. That answers the question the user actually has ("will this
	// hit the thing I zapped?") and never claims more than it checked.
	static bool cosmetic_matches(const QString &selector, const picked_element &e);

	// Parses one line of EasyList-ish syntax. Returns false on a comment or
	// something unparseable.
	static bool parse_rule(const QString &line, filter_rule *out);

	// Does a single network rule pattern match a URL?
	static bool matches(const QString &pattern, const QString &url);

	// **A network pattern as a regex**, uBlock's reading of it: `||` any
	// scheme and a subdomain boundary, a leading or trailing `|` an anchor,
	// `*` anything, `^` a separator character or the end. Case-insensitive.
	// Used for every pattern that is more than a host -- `||host/path^`,
	// which this file used to compare with the request's host whole, so that
	// such a rule never matched at all.
	static QRegularExpression pattern_regex(const QString &pattern);

	// The token a pattern is filed under -- its longest run of letters and
	// digits pinned on both sides, at least four long -- and the tokens of a
	// URL to look up with. Shared with `network_rules`, which files the rules
	// with options the same way.
	static QString token_of(const QString &pattern);
	// **The longest piece of a pattern that must appear in the URL as
	// written**, lowercased: tested with a plain substring search before a
	// pattern's regex is run, so most rules are dismissed without one. A
	// decision cost 320 microseconds a request with the holder's lists
	// before this (2026-10-29).
	static QString literal_of(const QString &pattern);
	static QStringList tokens_in(const QString &url);

	// **Whether a cosmetic selector can be put in a stylesheet without being
	// able to say anything else.**
	//
	// The selectors are delivered to the page and end up in CSS. A selector
	// carrying `}` closes the rule it was placed in, and everything after it
	// is then arbitrary CSS on that site -- `@import` from a remote host, a
	// full-page overlay, `background: url(...)` on an attribute selector to
	// send what somebody typed somewhere else. None of that is code
	// execution, and all of it is more than hiding an element.
	//
	// Nothing can reach this today: the only source of a cosmetic rule is the
	// evolution loop, which a person accepts one rule at a time. It stops
	// being latent the moment rules arrive from anywhere else, which is the
	// point of the sharing work -- so the check lands before the sharing does,
	// not after.
	//
	// Empty means safe; otherwise the reason.
	static QString why_selector_unsafe(const QString &selector);

	// **`selector:style(declarations)`, uBlock Origin's restyling rule**:
	// the elements get those declarations instead of being hidden. Lists
	// use it for what hiding cannot do -- a page that locks its own scroll
	// under a sign-up cover needs `body:style(overflow: auto !important)`
	// as well as the cover hidden (Fanboy's Annoyance List has 564). Split
	// at the last `:style(`, which must close the selector; false when the
	// selector is not one. `why_selector_unsafe` checks both halves, so
	// every route a rule takes to a page checks a restyling one too.
	static bool split_style(const QString &selector, QString *base, QString *declarations);
	// The declarations' half of that check: property-and-value pairs and
	// nothing that loads anything. Empty means safe.
	static QString why_style_unsafe(const QString &declarations);

	// **Whether a rule's site scope covers this host**, where the scope is a
	// list: `a.example,b.example##.ad` names two sites, and `~host` excludes
	// one. Each entry is the host or a parent of it. A scope of exclusions
	// only matches nothing, since a rule for every site but one is the
	// unscoped kind this project declines to apply. The scriptlet runner
	// applies the same test in the page, for the same rules.
	static bool scope_matches(const QString &scope, const QString &host);
	// One entry of a scope against a host: `example.com` matches it and its
	// subdomains; **`example.*` is uBlock's entity**, matching the site under
	// any public suffix -- `google.*` on google.com, google.co.uk and
	// www.google.de. 1,381 scoped hiding and scriptlet lines and 329
	// `domain=` options of the default lists use one, and applied nowhere
	// while this compared them as literal hosts (2026-10-30). There is no
	// public-suffix list here, so the suffix is the last label, or the last
	// two where a two-letter country code follows a label of three letters
	// or fewer (`co.uk`, `com.au`, `or.jp`). The same rule is written in the
	// scriptlet bundle's JavaScript (`scriptlets.cpp`); change both.
	static bool site_matches(const QString &entry, const QString &host);
	// Every entity a host answers to, `www.google.*` and `google.*` for
	// www.google.co.uk: the keys an index filed by scope entry looks up.
	static QStringList entity_keys(const QString &host);

private:
	bool contains_locked(const QString &text) const;

	// --- The index, which is what makes a real list usable -------------
	//
	// `blocks()` was a linear scan calling `matches()` on every rule, and
	// `matches()` copied the pattern and built a whole `QUrl` **per rule**. On
	// the handful of rules the evolution loop produces that is free. On a
	// subscription list it is not: every request would parse the URL tens of
	// thousands of times.
	//
	// Two structures, chosen from what the syntax actually contains rather
	// than from a general idea about matching:
	//
	//  * **Host-anchored rules** (`||ads.example^`) are the large majority and
	//    they are an exact host test. Keyed by host, and a URL is checked by
	//    walking its own suffixes -- `a.b.example` asks for `a.b.example`,
	//    `b.example`, `example`. Three or four hash lookups whatever the list
	//    holds.
	//  * **Everything else** is a substring or a wildcard, and is bucketed by
	//    one token taken from the pattern: its longest run of letters and
	//    digits. A URL is tokenised the same way and only the buckets its own
	//    tokens name are tested. This is what every real blocker does, and the
	//    reason it works is that a pattern which cannot contribute a token is
	//    rare -- those go in `m_untokenised` and are always tested.
	//
	// Rebuilt whenever the rules change, under the same write lock.
	struct compiled {
		enum class kind { host, host_path, regex, substring, wildcard } k = kind::substring;
		QString     host;    // for `host` and `host_path`: the bare domain, lowercased
		QString     needle;  // for `substring`: the pattern as written
		QStringList parts;   // for `wildcard`: the pieces between the stars
		// For `host_path` (`||host/path^`, tried only when the host matches)
		// and `regex` (`||name.*/path`, a wildcard in the host, always tried).
		QRegularExpression rx;
		QString            literal;   // `literal_of`, tested before `rx`
	};
	void reindex();
	// **One rule, appended.** `add()` used to call `reindex()`, which rebuilt
	// the whole index per rule -- fine for the handful the evolution loop
	// produces, quadratic for a subscription. Measured: adding 25,000 rules
	// that way took minutes; the benchmark that found it is in `test_bundle`.
	void index_one(int i);

	QList<compiled>            m_compiled;    // parallel to m_rules
	QHash<QString, QList<int>> m_by_host;
	QHash<QString, QList<int>> m_by_host_path;
	QList<int>                 m_regex;
	QHash<QString, QList<int>> m_by_token;
	QList<int>                 m_untokenised;

	QList<filter_rule> m_rules;
	// Guards m_rules across the one thread boundary this class has: rules are
	// added and removed on the UI thread while the interceptor asks blocks() on
	// Qt WebEngine's. Mutable so the const read path can take it.
	mutable QReadWriteLock m_lock;
	QHash<QString, QString> m_undone;   // rule text -> the host it broke
};
