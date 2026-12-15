#pragma once

#include "feed_filter.h"

#include <QHash>
#include <QDate>
#include <QJsonArray>
#include <QJsonObject>
#include <QLockFile>
#include <QSet>
#include <QList>
#include <QRegularExpression>
#include <QString>
#include <QStringList>

#include <memory>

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
	QString app;            // its name as the launcher shows it; empty where
	                        // not known (the desktop, history from before)
	QString channel;        // its channel id
	QString category;       // Notification.category: msg, call, email, promo ...
	QString style;          // its template: MediaStyle, MessagingStyle, BigTextStyle
	                        // ...; empty where not known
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
	// **What a person sent**: messages, a conversation, or a category of
	// one (msg, email, call, social). Each is classified for itself.
	bool from_person() const;
	// **A status, not news**: what a player is playing, a download's
	// progress, a route's next turn -- a media or progress style, or a
	// category Android gives such (transport, progress, service, status,
	// sys, navigation, stopwatch, workout, location_sharing) -- and never
	// what a person sent. Its whole text is a variable (holder,
	// 2026-12-13: "ones with music titles not being detected as such ...
	// different from messages from a user ... where we absolutely do want
	// to classify them separately").
	bool is_status() const;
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
// **Positive wins** (holder, 2026-12-10): of every rule that matches, `loud`
// beats `leave` and `leave` beats `hide`, wherever each is written -- as a
// mail client's never-block list beats its block list. Of two rules of the
// same action, the first written is the one named as the reason.
struct notification_rule {
	enum class action { hide, leave, loud };   // ordered: the greater wins
	action act = action::leave;
	// What a loud one does on the phone, written after `loud` --
	// `loud alarm app com.chat` -- as `notification_alert` flags; -1 when
	// the rule says nothing, and the file's `alert` line decides.
	int alert = -1;
	struct test {
		QString field;
		QString text;              // a word, phrase or glob
		QRegularExpression pattern;
		bool regex = false;
	};
	QList<test> tests;
	int line = 0;                  // where it was written, from 1
	QString source;                // as written
	// A `group` line's name; empty for every other rule.
	QString group;

	bool matches(const notification_record &n) const;
};

// **A cleanup rule**, a line of the rules file beginning `forget`:
//
//     forget 365d                       everything not posted for a year
//     forget 30d app:shop is:hidden     a search's worth, sooner
//     forget 2GB                        the oldest first, past two GiB
//     forget 200MB app:news             the same, for what the search finds
//
// An age (`h`, `d`, `w`, `y`) forgets what matches and was last posted that
// long ago; a size (`KB`, `MB`, `GB`, powers of 1024) forgets the oldest of
// what matches until what matches fits. The rest of the line is a search,
// as `notification_query` reads it; none means everything.
struct notification_forget {
	qint64 age_ms = 0;
	qint64 bytes = 0;
	QString query;
	int line = 0;
	QString source;
};

// **What a loud one does on the phone, beyond its own sound** (holder,
// 2026-12-11: "loud should flash the torch and play an alarm as an option,
// and screen"; 2026-12-15: "we need to add vibration ... multiple tiers, at
// least one highlight and one that is similar to normal android alarms").
// Effects, written as words: `torch` strobes the camera's lamp, `tone` (or
// `alarm`, its first name) loops the alarm tone, `chime` plays the
// notification sound once, `vibrate` buzzes (once, or over and over with
// the tone), `screen` frames a locked phone's black screen in a pulsing
// band of the app's colour (where Android allows it; else it wakes the
// screen with the notification on it); `quiet` is none of them.
//
// **Two tiers** (holder, 2026-12-15: "highlight is the loud one, the other
// tier is for normal audible/vibrating notifications"), for a phone whose
// own notification sound and vibration are switched off, so that what
// Hydra leaves is shown silently and only what it makes loud is heard:
//   `highlight`  the bells and whistles: the tone looping, the buzz
//                repeating, the torch and the frame, whatever the sound
//                mode, until the notification is tapped, swiped or taken
//                back, or five minutes have gone;
//   `audible`    a normal notification's: the chime once and a buzz, as
//                the sound mode allows -- the buzz alone on vibrate,
//                nothing on silent or in Do Not Disturb.
// Every sound and buzz is on the alarm stream, so the phone's notification
// volume and vibration being off does not reach them (#notification-tiers).
enum notification_alert : int {
	notification_alert_torch = 1,
	notification_alert_tone = 2,
	notification_alert_screen = 4,
	notification_alert_vibrate = 8,
	notification_alert_chime = 16,
};
constexpr int k_notification_alert_highlight =
  notification_alert_tone | notification_alert_vibrate | notification_alert_torch | notification_alert_screen;
constexpr int k_notification_alert_audible = notification_alert_chime | notification_alert_vibrate;
// What a plain Highlight does unless the file's `alert` line says otherwise.
constexpr int k_notification_alert_default = k_notification_alert_highlight;
// "highlight", "audible", "tone torch screen", "quiet" for none; and back:
// the flags a word stands for, false for a word that is none of them.
QString notification_alert_words(int alert);
bool notification_alert_word(const QString &word, int *flag);

struct notification_rules {
	QList<notification_rule> rules;
	QList<notification_forget> forgets;   // the `forget` lines
	// **Groups** (holder, 2026-12-15: "reordering or categorizing
	// notifications under menus"): `group "Deliveries" app com.post* text
	// shipped` files what matches under a name, for the window to list by;
	// the first line that matches decides, and a group changes nothing about
	// whether a notification is loud, left or hidden.
	QList<notification_rule> groups;
	QString group_of(const notification_record &n) const;
	QStringList group_names() const;      // in the file's order, each once
	// The `alert` line -- `alert torch alarm` -- what a loud one does when
	// its rule does not say; the last such line, or the default when none.
	int alert = k_notification_alert_default;
	int alert_line = 0;                   // where it was written; 0 for none
	// One per line that could not be read: "line 4: ...". A line that is
	// wrong is left out, and the others still apply.
	QStringList problems;

	static notification_rules parse(const QString &text);
};

// **What the person can do to a notification, from its own view** (holder,
// 2026-12-10): strengthen, weaken, highlight, ban.
//
//   - `highlight` and `ban` are decisions: a rule, loud or hide, for every
//     notification like this one -- from the same sender in the same app
//     when it has one, else on the same channel, else from the same app.
//     The rule is written out as text, so the person can read and change it.
//   - `strengthen` and `weaken` are nudges: they rank notifications like this
//     one up or down by what was learned, and once the learner is sure, a
//     strengthened kind is never hidden, and a weakened one is shown
//     without Hydra's alert -- popped up, not hidden, no alarm or torch
//     even where a loud rule covers it (holder, 2026-12-15).
//
// Marking one again replaces the mark on the same notifications, so a
// highlight after a ban takes the ban away rather than sitting beside it.
enum class notification_mark { highlight, strengthen, weaken, ban, audible, show };

// What the person did without marking: training too, more weakly read.
enum class notification_seen {
	opened,       // tapped: it was wanted
	dismissed,    // swiped away unopened
};

struct notification_verdict {
	notification_rule::action act = notification_rule::action::leave;
	// Why, as said to the person: "rule on line 3: hide app com.shop.*",
	// "highlighted: loud app com.chat from "Mamma"", "learned: ...",
	// "nothing says otherwise".
	QString reason;
	// For ordering a list: the action first, then what was learned, from
	// -1 (weakened, surely) to 1 (strengthened, surely).
	double rank = 0;
	// For a loud one, what it does on the phone (`notification_alert`); 0
	// otherwise.
	int alert = 0;
};

// **Rules and marks, then what was learned, then nothing.** The model the
// plan puts last, for what neither settles, is not here yet; until then an
// unsure notification is left alone.
class notification_filter {
public:
	notification_rules rules;      // the person's own file

	notification_verdict judge(const notification_record &n) const;

	// Every notification seen, whatever happened to it: the learners'
	// background, so a word every app uses does not count as a reason.
	void observe(const notification_record &n);
	// `scope` is how far a highlight or ban reaches, a rule's tests:
	// `scope_of(n, ...)`, or empty for the narrowest. Strengthen and weaken
	// ignore it, the learner deciding how far they reach.
	void mark(const notification_record &n, notification_mark what, const QString &scope = QString());
	void seen(const notification_record &n, notification_seen what);

	// The highlights and bans, as rule lines; and taking one back -- every
	// mark whose reach includes `n`, its noise mark, and what the learner
	// is sure of about it: its features are taken out of the side that is
	// sure until it no longer is. The examples that taught a strengthen or
	// weaken were not kept, so this is as near to taking them back as the
	// counts allow; before it, Unmark left a weakened one weakened.
	QStringList marks() const { return m_marks; }
	// One mark taken back, as it is written (the window's Remove).
	void remove_mark(const QString &line) {
		QStringList kept = m_marks;
		kept.removeAll(line);
		set_marks(kept);
	}
	void unmark(const notification_record &n);

	// **Noise** (holder, 2026-12-13: "a separate list for pure noise
	// notifications ... noise does not classify the notifications other
	// than move them away from the ones that are interesting to classify").
	// A reach, as a mark's, written as a rule's tests without the action;
	// it changes no verdict and teaches the learners nothing. Everything
	// ongoing is noise without a mark: a download's progress, a charger, a
	// player -- none can be hidden or wants sorting.
	bool is_noise(const notification_record &n) const;
	void mark_noise(const notification_record &n, const QString &scope = QString());
	// Takes back every noise mark that reaches `n`; an ongoing one stays.
	void unmark_noise(const notification_record &n);
	QStringList noise() const { return m_noise; }

	// **Varies**: as far as the reach goes, one notification whose text is
	// the variable -- a status the record does not say it is (holder,
	// 2026-12-13: "several notifications with variables ... not being
	// detected"). Kept as reaches, which the history reads
	// (notification_history::set_varies); what a person sent stays its own.
	void mark_varies(const notification_record &n, const QString &scope = QString());
	void unmark_varies(const notification_record &n);
	QStringList varies() const { return m_varies; }

	// **How far a mark reaches** (holder, 2026-12-10: "a specific type of
	// message only, from an app, with a loud signal, and most others
	// hidden" -- a ban on the app and a highlight on the type, the highlight
	// winning). As a rule's tests:
	//   narrowest  `app P from "S"`, else `app P channel P/C text "TITLE"`
	//              (a title with no digit), else `app P channel P/C`, else `app P`
	//   from       `app P from "S"` (the first sender), else as channel
	//   channel    `app P channel P/C`, else `app P`
	//   app        `app P`
	//   words      `app P text "WORDS"`: the type, by what it says
	enum class reach { narrowest, from, channel, app, words };
	static QString scope_of(const notification_record &n, reach r = reach::narrowest,
	                        const QString &words = QString());

	// The features it learns from: `p:` the app, `c:` app/channel, `k:` the
	// category, `a:` each sender, `w:` each word, a number by its length
	// (`w:#6`, a code).
	static QStringList features(const notification_record &n);

	QJsonObject to_json() const;     // marks and what was learned; the rules are the person's file
	void from_json(const QJsonObject &o);

	// How sure the learners must be before they move a notification.
	static constexpr double k_sure = 0.9;

private:
	void set_marks(const QStringList &lines);

	void set_noise(const QStringList &lines);

	QStringList        m_marks;
	notification_rules m_mark_rules;
	QStringList        m_noise;        // reaches, as `app "P" channel "P/C"`
	notification_rules m_noise_rules;  // the same, each read as `leave REACH`
	QStringList        m_varies;       // reaches, as the noise's
	feed_learner m_down;    // marked: weakened, banned; a tap teaches against it
	feed_learner m_up;      // marked: strengthened, highlighted
	// Swiped away unopened, or tapped: the order of the list only. Swiping
	// is how a read notification is cleared, so it moves nothing a tier
	// (#notification-tiers); a kind is hidden by learning only from Weaken.
	feed_learner m_swiped;
	QHash<QString, int> m_background;
	int m_background_total = 0;
};

// **Every notification seen, kept to be searched** (holder, 2026-12-10:
// "search a complete history, based on app, properties, keywords"), with no
// limit of its own: "we have a handle on huge files and we create specific
// rules for cleaning up (time/size/filter), and we dedup too".
//
//   - **Kept once by what it says**: an app posting the same thing again --
//     the same app, channel, title, text and messages -- adds a time to the
//     entry rather than an entry. The id is that content's hash.
//   - **Appended, never rewritten to add**: a line a new entry, a line a
//     time again, so a large history costs only what is new. Cleaning up
//     rewrites it once, compacted.
//   - **In the clear at 0600**, as the site-app store is
//     (#site-app-plaintext): the protection is the account and the disk.
//   - **A number is a variable** (holder, 2026-12-13: "detect
//     notifications like 'Charging (2 m until full)' as a notification with
//     a variable"): the id is taken with every run of digits as `#`, so
//     "2 m until full" and "5 m until full" are one entry, and the numbers
//     each time had are kept beside its time -- nothing said is lost, the
//     list is not a page of near-copies. A conversation's own messages are
//     left as they are: "at 5" and "at 6" from a person are two things said.
struct notification_entry {
	notification_record record;   // as first kept
	QString id;                   // the content's hash, short: for marking from a list
	QList<qint64> times;          // when each copy was posted, oldest first
	// The numbers each copy had, beside `times`; empty when the entry has
	// none, as most do.
	QList<QStringList> values;
	// The record as copy `i` said it, its own numbers put back; `latest()`
	// the newest.
	notification_record record_at(int i) const;
	notification_record latest() const { return record_at(int(times.size()) - 1); }
	// Whether the numbers differ between copies: what makes it a variable.
	bool varies() const;
	qint64 first() const { return times.isEmpty() ? 0 : times.first(); }
	qint64 last() const { return times.isEmpty() ? 0 : times.last(); }
	qint64 bytes = 0;             // what it takes in the file, for the size rules
	// A status (notification_history::is_status): its whole text is the
	// variable, and `values` hold the five fields whole.
	bool status = false;
};

class notification_history {
public:
	enum class added { added, again, same };
	added add(const notification_record &n, qint64 now_ms);
	const QList<notification_entry> &entries() const { return m_entries; }
	const notification_entry *find(const QString &id) const;
	qint64 bytes() const { return m_bytes; }

	// The file, one JSON object a line: {"add": record, "id", "t": [times]}
	// or {"again": id, "t": time}. `load` replays it; `append` writes what
	// was added since the last load or save; `save` writes it whole.
	bool load(const QString &path, QString *why = nullptr);
	bool append(const QString &path, QString *why = nullptr);
	bool save(const QString &path, QString *why = nullptr);

	// What the rules forget, by id: nothing is removed until `forget_ids`.
	QStringList to_forget(const QList<notification_forget> &rules, const class notification_filter &f,
	                      qint64 now_ms) const;
	void forget_ids(const QStringList &ids);

	// The id a record is kept under: a status's is its app and channel,
	// any other's its text with the numbers masked. `id_of` counts the
	// person's Varies marks; `content_id` only what the record says.
	static QString content_id(const notification_record &n, bool status);
	static QString content_id(const notification_record &n) { return content_id(n, n.is_status()); }
	QString id_of(const notification_record &n) const { return content_id(n, is_status(n)); }
	// The variables in the fields they are read from, in order: title,
	// text, big text, sub text, conversation. The numbers in them; of a
	// status, the five fields whole.
	static QStringList variables_of(const notification_record &n, bool status);

	// **What the person said varies** (the Varies mark, holder 2026-12-13):
	// rule tests, as noise's are. A record they reach is a status, unless
	// a person sent it. Set before `load`, which takes ids again by it.
	void set_varies(const QStringList &scopes);
	bool is_status(const notification_record &n) const;

private:
	QList<notification_entry> m_entries;   // in the order first kept
	QHash<QString, int> m_index;           // id -> position
	QStringList m_pending;                 // lines not yet in the file
	notification_rules m_varies;
	static void put_time(notification_entry &e, qint64 t, const QStringList &numbers);
	// Into the entry its id names, made when there is none.
	notification_entry &entry_for(const notification_record &r, const QString &id, bool status);
	qint64 m_bytes = 0;
};

// **A search, in the words of a mail search** -- Gmail's operators, which
// the most people already know:
//
//     app:whatsapp from:mamma "on my way" dinner -pizza
//     is:hidden after:2026-12-01 category:msg channel:promo
//
// Every term must hold. `app:`, `channel:`, `category:` and `from:` contain,
// ignoring case; a bare word or a "phrase" is anywhere in its text; `-`
// before a term negates it. `is:` asks the verdict now -- `loud`, `hidden`,
// `left` -- or its state: `ongoing`, `marked` (a highlight or ban reaches
// it), `noise`. `after:` and `before:` take a date, when it was posted.
struct notification_query {
	struct term { QString field, value; bool negate = false; QDate date; };
	QList<term> terms;
	QStringList problems;

	static notification_query parse(const QString &text);
	bool matches(const notification_entry &e, const notification_filter &f) const;
};

// **The person's files, together**: the rules they wrote, the marks and what
// was learned, the history. One place for the commands and the window to
// load and save them the same way. `dir` is Hydra's data directory unless
// a test names another.
class notification_store {
public:
	explicit notification_store(const QString &dir = QString());

	QString rules_path, state_path, history_path;
	QString rules_text;            // as the person wrote it
	notification_filter filter;    // its rules parsed from rules_text
	notification_history history;

	// `rules_file`, when named, replaces the rules path and must exist.
	bool load(QString *why, const QString &rules_file = QString());
	bool save_rules(const QString &text, QString *why);
	bool save_state(QString *why) const;
	// Applies the forget rules; writes the history whole when anything
	// went or `rewrite`, else appends what is new. How many went.
	int settle(bool rewrite, QString *why, bool *ok);
	// After the Varies marks changed: the history read again by them, its
	// ids taken again, and written whole. Under the lock, as any write.
	bool retake_ids(QString *why);

	// **Two processes share these files**: on the phone the listener's and
	// the window's, on a desktop the window and a command. Each holds the
	// store in memory, so one writing what it loaded earlier would undo
	// what the other wrote since, and a history two of them append to
	// stops deduplicating. So: hold `lock()` while reading, changing and
	// writing, and `refresh` first, which loads again when another process
	// has written since this one last read or wrote. Null, with `why`,
	// when the lock is not had within a few seconds.
	std::unique_ptr<QLockFile> lock(QString *why) const;
	bool refresh(QString *why, bool *reloaded = nullptr);

	static QString default_dir();

private:
	// Device, inode, size and modification time of each file, as this
	// process last read or wrote them; an inode changes when a file is
	// replaced, as QSaveFile does, so two writes in one tick still differ.
	mutable QList<qint64> m_stamps;
	QList<qint64> stamps() const;
	void note_files() const { m_stamps = stamps(); }
};

// A mark by its word -- highlight, strengthen, weaken, ban, unmark, noise,
// not-noise, varies, not-varies -- with a reach by its word: empty for the narrowest, `app`,
// `channel`, `from`, or anything else as the words that make it the type.
// False for a word that is none of those. The one mapping the commands and
// the window share.
bool notification_apply_mark(notification_filter &f, const notification_record &n, const QString &what,
                             const QString &reach);

// **One notification as it arrives**: judged by what the store holds, then
// kept in its history, and learned from as background when it is new --
// judged first, so a notification is not its own evidence. What
// `--sort-notifications --keep` does for each one in a dump, and the
// phone's listener for each one posted. Writes nothing; `settle` and
// `save_state` do. `how`, when given, says what the history made of it.
notification_verdict notification_sort(notification_store &s, const notification_record &n, qint64 now_ms,
                                       notification_history::added *how = nullptr);
// `loud`, `leave` or `hide`.
const char *notification_action_word(notification_rule::action a);

// The commands, for trying all of this from a desktop on a phone's dumps:
//
//   hydra --sort-notifications [--rules FILE] [--keep]   < dump
//   hydra --notifications [--rules FILE] [QUERY...]
//   hydra --mark-notification ID highlight|strengthen|weaken|ban|unmark|noise|not-noise|varies|not-varies [REACH]
//   hydra --forget-notifications [--dry-run]
//
// The dump is `adb shell dumpsys notification --noredact`; `--keep` adds what
// it holds to the history and then applies the `forget` rules. The rules
// default to `notification-rules.txt`, the marks and what was learned to
// `notifications.json`, the history to `notification-history.jsonl`, all in
// Hydra's data directory. 0 on success, 1 when there was nothing, 2 on a bad argument
// or a file that cannot be read or written.
int notification_command(const QStringList &args);
