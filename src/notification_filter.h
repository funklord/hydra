#pragma once

#include "feed_filter.h"

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QRegularExpression>
#include <QString>
#include <QStringList>

// **The notification filter's core, which needs no phone** (project.md,
// #notification-filter). The holder's plan for an Android notification
// manager (2026-11-12, pasted here 2026-12-08) sorts each notification into
// loud, left alone, or hidden until looked up: rules first, then what was
// learned from the person's own taps, swipes and thumbs, and anything still
// unsure is left alone, "so a vital one is never hidden on a guess". The
// listener service, the overlay and the reposting are Android's and wait on
// that phase; this is the part that decides, built and tested here, and
// kept to Qt Core so it moves unchanged into whichever app runs it.

// One notification, as the listener will hand it over (`from_json`) or as
// `dumpsys notification --noredact` prints it (`notification_dump`).
struct notification_record {
	QString key;            // the system's own key, unique while posted
	QString package;        // the app that posted it
	QString channel;        // its channel id
	QString category;       // Notification.category: msg, call, email, promo ...
	QString title, text, big_text, sub_text;
	QString conversation;   // a conversation's title, MessagingStyle
	struct message { QString from, text; };
	QList<message> messages;
	qint64 when_ms = 0;
	int  importance = 0;
	bool ongoing = false;   // ongoing or a foreground service's: cannot be dismissed
	bool summary = false;   // a group summary, standing for others
	bool redacted = false;  // its text was withheld (dumpsys without --noredact)

	// Everything readable in it, for words and patterns.
	QString all_text() const;
	// Who it is from: the senders of its messages, else the title of one
	// that is a message.
	QStringList senders() const;

	QJsonObject to_json() const;
	static notification_record from_json(const QJsonObject &o);
};

// **The text `adb shell dumpsys notification --noredact` prints, read.** For
// trying the filter on a phone's real notifications from a desktop, before
// any app runs on the phone. The format is AOSP's own debug output, not a
// contract: what it reads was measured on an API 33 emulator (2026-12-10)
// -- a value runs to the last ")" of its line, and a value with a line
// break carries on over unindented lines to that ")"; a message is
// `sender=X, text=Y, time=Z` inside a Bundle. Without `--noredact` every
// text is `String [length=N]`, and such a record comes back `redacted`.
class notification_dump {
public:
	static QList<notification_record> parse(const QString &dump);
};

// **The person's rules, one a line**, read from the words they wrote:
//
//     # anything after # is a comment
//     loud from "Mamma"
//     hide app com.instagram.android
//     hide channel com.shop.app/promotions
//     leave category call
//     hide app com.shop.* text /\d+ ?% off/
//
// An action -- `loud`, `leave` or `hide` -- then one or more pairs of a field
// and a pattern, all of which must match. Fields: `app` (the package, `*`
// matching any run of characters), `channel` (`package/channel`, or the
// channel alone; `*` likewise), `category` (exactly), `from` (a sender,
// containing), `text` (anything readable in it, containing). A pattern is a
// word, a "quoted phrase", or a /regular expression/; words and phrases
// match ignoring case, and so does a regular expression.
//
// **The first rule that matches decides**, as a mail filter's do, so the
// order is the person's to set and reads top to bottom.
struct notification_rule {
	enum class action { loud, leave, hide };
	action act = action::leave;
	struct test {
		QString field;
		QString text;              // a word, phrase or glob
		QRegularExpression pattern;
		bool regex = false;
	};
	QList<test> tests;
	int line = 0;                  // where it was written, from 1
	QString source;                // as written

	bool matches(const notification_record &n) const;
};

struct notification_rules {
	QList<notification_rule> rules;
	// One per line that could not be read: "line 4: ...". A line that is
	// wrong is left out, and the others still apply.
	QStringList problems;

	static notification_rules parse(const QString &text);
};

// What the person did with a notification: the training.
enum class notification_feedback {
	wanted_loud,   // thumbs up
	wanted_gone,   // thumbs down
	opened,        // tapped: it was wanted
	dismissed,     // swiped away unopened
};

struct notification_verdict {
	notification_rule::action act = notification_rule::action::leave;
	// Why, as said to the person: "rule on line 3: hide app com.shop.*",
	// "learned: from the app com.shop, "sale"", "nothing says otherwise".
	QString reason;
};

// **Rules, then what was learned, then nothing.** The model the plan puts
// last, for what neither settles, is the next step and is not here yet;
// until then an unsure notification is left alone.
class notification_filter {
public:
	notification_rules rules;

	notification_verdict judge(const notification_record &n) const;

	// Every notification seen, whatever happened to it: the learners'
	// background, so a word every app uses does not count as a reason.
	void observe(const notification_record &n);
	void teach(const notification_record &n, notification_feedback what);

	// The features it learns from: `p:` the app, `c:` app/channel, `k:` the
	// category, `a:` each sender, `w:` each word, a number by its length
	// (`w:#6`, a code).
	static QStringList features(const notification_record &n);

	QJsonObject to_json() const;     // what was learned; the rules are text
	void from_json(const QJsonObject &o);

	// How sure the learners must be before they move a notification.
	static constexpr double k_sure = 0.9;
	static constexpr int k_background_max = 20000;

private:
	feed_learner m_gone;    // marked: wanted hidden
	feed_learner m_loud;    // marked: wanted loud
	QHash<QString, int> m_background;
	int m_background_total = 0;
};

// `hydra --sort-notifications [RULES]`: a dump on standard input, a verdict
// a line on standard output, rule problems and withheld text on standard
// error. 0 when it read something, 1 when the input held no notification,
// 2 when the rules file cannot be read.
int notification_sort_command(const QString &rules_path);
