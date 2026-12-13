#pragma once

#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>

#include <memory>

class feed_tie_index;

// What the feed leaves out, and why (project.md, #feed-filter).
//
// **Every story that is not shown says why**, under Filtered in the feed
// window, where one click brings it back: a filter that hides silently is
// one nobody can correct, and the ones that learn are wrong at first.
//
// The methods, each its own reason:
//
//   - **The person's own rules**: people, groups or pages, and sites muted;
//     words and phrases, matched as whole words with case and accents
//     folded ("politi*" for a stem); kinds -- reels, events, shares of
//     somebody else's post, link shares, stories with no words.
//   - **Echoes**: the same link, the same shared post, or the same words
//     copied (a chain post) met more than once -- the first to say it is
//     shown, the rest folded into it, and it says who else did.
//   - **Engagement bait**: "comment YES", "share if you agree", "only 1%
//     can answer", "tagga en van" -- the patterns a post uses to be pushed
//     by the site's ranking rather than read, in English and Swedish, each
//     named in the reason.
//   - **Pressure to act**: what a story asks of its reader -- send weapons
//     or aid, sign, sanction, boycott, donate, stand with a side, a
//     ceasefire now -- and the stock frames that carry it ("unprovoked",
//     "the right side of history"), named; what is said, not who says it.
//   - **Floods**: at most so many stories a day from one person or group,
//     the newest shown and the rest folded, the shown one saying how many.
//   - **Pushes**: the same talking point -- a run of three words -- from
//     many different posters within a few days, in words that are not
//     copies of each other: the first shown, the rest folded, the reason
//     naming the words and how many said them. Volume and repetition, not
//     who said it or what side it is on.
//   - **What the person taught it**: "Show less like this" and "Show more
//     like this" train a small classifier on the story's words, author,
//     group, site and kind, kept per person, which hides what it is sure of
//     and names the three things that decided.
//   - **Lists** (feed_ties.h): organisations a list names and what they
//     own, fund or share a board with, from the public record; each story
//     matched hidden or marked, the reason giving the chain.
//   - (`feed_judge`, separately: a local model asked about the person's own
//     criteria in plain words.)
//
// Pure: a list in, a verdict per story out, so a suite holds all of it.
struct feed_item {
	QString id, source, author, text, link;
	QJsonObject extra;
	QDateTime when;
};

struct feed_verdict {
	bool    hidden = false;
	QString reason;          // why it is not shown; empty when shown
	QString echo_of;         // folded into this story's id
	QStringList echoes;      // on a shown story: who else said the same
	int     more_that_day = 0;   // on a shown story: its poster's others that day, folded
	QString push;            // on a shown story: the talking point others repeated
	int     push_folded = 0;     // ... and how many stories of it were folded
	QString tie, tie_list;   // the organisation a list matched, and the list's id
	QString marked;          // a list set to mark: why, shown on the card
	double  less = 0;        // the learned filter's belief, 0..1, -1 untrained
};

// The rules and what was learned, kept sealed with the store.
struct feed_rules {
	QStringList people, places, sites, words;
	bool hide_reels = false, hide_events = false, hide_shares = false,
	     hide_links = false, hide_wordless = false, hide_bait = false, hide_pressure = false;
	bool fold_echoes = true;
	// Flood control: at most this many stories a day from one person -- or
	// one group, for a story posted in one -- the newest shown; 0, no limit.
	int per_day = 0;
	// Pushes: a run of three words from at least this many different
	// posters within `push_hours` folds all but the first; 0, off.
	int push_posters = 0;
	int push_hours = 72;
	// Lists turned on (#feed-ties): id -> "hide" or "mark"; and the
	// organisations the person untied.
	QHash<QString, QString> lists;
	QSet<QString> ties_off;
	// What a list leaves out also teaches Show Less, once a story (holder,
	// 2026-12-05: seed the learned filter from the lists); the stories so
	// taught.
	bool lists_teach = true;
	QSet<QString> taught_ids;
	QString criteria;               // the local model's brief, in the person's words
	// The model asked about every story, not only those the other filters
	// are unsure of (holder, 2026-12-05: the model as a tiebreaker).
	bool judge_all = false;
	bool learn = true;              // use what was taught, once enough was
	double learn_threshold = 0.9;   // hide at this belief or above
	QSet<QString> hidden_ids, shown_ids;

	QJsonObject to_json() const;
	static feed_rules from_json(const QJsonObject &o);
};

// A multinomial naive Bayes over a story's features, two classes: stories
// the person asked for less of, and everything else -- the ones asked for
// more, counted three times, and the feed at large, which stands in for
// "the rest" when the person has only ever said less.
class feed_learner {
public:
	void teach(const feed_item &item, bool less);
	// The same on features made by somebody else -- the notification filter
	// (notification_filter.h) learns with this algorithm over its own. A
	// feature is a one-letter kind, a colon and its value, as
	// `feed_filter::features` makes them.
	void teach(const QStringList &features, bool less);
	// Takes one example of `features` back out of a class: each feature's
	// count one lower, none below nothing. What Unmark uses on a learned
	// verdict, since the examples that taught it were not kept.
	void untrain(const QStringList &features, bool less);
	double belief(const QStringList &features, const QHash<QString, int> &background,
	              int background_total, QStringList *why = nullptr) const;
	void forget();
	int examples(bool less) const { return less ? m_docs_less : m_docs_more; }
	// 0..1 that `item` is one the person wants less of; -1 while fewer than
	// k_examples_min stories have been marked less. `why`: the features
	// that pushed it most, as a person would say them.
	double belief(const feed_item &item, const QHash<QString, int> &background,
	              int background_total, QStringList *why = nullptr) const;

	QJsonObject to_json() const;
	static feed_learner from_json(const QJsonObject &o);

	static constexpr int k_examples_min = 3;
	static constexpr int k_more_weight = 3;
	static constexpr int k_features_max = 20000;

private:
	QHash<QString, int> m_less, m_more;
	int m_total_less = 0, m_total_more = 0, m_docs_less = 0, m_docs_more = 0;
};

struct bait_report {
	QStringList triggers;    // what was found, as said to the person
	bool bait = false;
};

class feed_filter {
public:
	feed_rules   rules;
	feed_learner learner;
	// What the local model said to leave out, for `rules.criteria`: story
	// id -> its reason (feed_judge::hides).
	QHash<QString, QString> model_hides;
	// The lists turned on, grown (feed_ties.h); only those `rules.lists`
	// names are asked.
	QList<std::shared_ptr<const feed_tie_index>> tie_lists;

	// A verdict for every story of `items`, by id. Echoes are judged within
	// the list, oldest first.
	// `context`: stories from the feed's other sources, counted for pushes
	// and not judged.
	QHash<QString, feed_verdict> judge(const QList<feed_item> &items,
	                                   const QList<feed_item> &context = {}) const;

	// The pieces, public for a suite.
	static QString fold(const QString &s);              // lower case, accents off, spaces one
	static QStringList features(const feed_item &item); // what the learner counts
	static bait_report bait(const QString &text);
	// **Pressure to act** (#feed-filter): what a story asks of its reader
	// -- send, sign, sanction, boycott, donate, stand with a side -- and
	// the stock frames that carry it, in either direction; `bait` true
	// when there is enough of it (two of a kind, or one of each).
	static bait_report pressure(const QString &text);
	// **Where the cheap filters are unsure**, and only there is the local
	// model asked unless `judge_all`: shown, yet leaned on -- the learned
	// filter past even but short of sure, a sign of pressure or bait short
	// of their bar, or a list that only marks.
	static bool unsure(const feed_item &item, const feed_verdict &v, const feed_rules &rules);
	static QString canonical_link(const QString &url);  // tracking parameters off
	static double resemblance(const QString &a, const QString &b);   // 0..1, word triples
	static bool word_match(const QString &folded_text, const QString &pattern);
	static QString domain_of(const feed_item &item);
	static QString kind_of(const feed_item &item);       // reel, event, share, link, wordless, ""
	static QStringList talking_points(const feed_item &item);   // its three-word runs, folded

	static constexpr double k_echo_resemblance = 0.8;
	static constexpr int k_echo_words_min = 12;
};
