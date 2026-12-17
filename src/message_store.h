#pragma once

#include "site_time.h"

#include <QDateTime>
#include <QHash>
#include <QList>
#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>

#include <functional>

// What a site app has read: conversations and their lines, kept in the
// order the site showed them, with every time made absolute when first seen.
//
// **The shape is fuzznet's message model, not its library** (holder,
// 2026-12-02: "maybe use the fuzznet message store data model"). A line is
// fuzznet's line -- an id, a direction, a time, a text -- a conversation is its
// contact, and the read position is its own record; so a later bridge between
// the two is a mapping, not a translation. The journal itself is not linked:
// it signs every record with a device key and keeps records for ever by its
// holder's decision, while this holds another site's data, which Clear
// browsing data must be able to remove, and a text there is capped at two
// 512-byte parts where a Messenger message is not. project.md, *Site apps*,
// has the comparison.
//
// **Everything here came from a page**, so every field is length-capped and
// every collection bounded: a hostile or broken page posting in a loop must
// not grow this without limit.

struct site_line {
	QString id;          // the site's own, e.g. Messenger's data-message-id
	bool    outgoing = false;
	QString sender;      // as shown; empty when the site did not say
	QString text;        // emoji as their characters
	site_time::stamp when;
	QDateTime first_seen;   // when this browser first read it
	QString link;        // where the line is on the site, when it has a page
	                     // of its own -- a feed story does; empty otherwise
	// What a site says about a line beyond its words, in the site's own
	// terms: a feed story's photos, video, link preview, counts and the
	// group it was posted in (feed_app::extra_of). Empty for a Messenger
	// line; bounded by k_extra_max as compact JSON, dropped whole past it.
	QJsonObject extra;
	// **The line seen directly before this one**, in one screenful the page
	// drew (reported 2026-12-13: nothing said whether what was kept is
	// contiguous). Empty where no screenful showed the two together, so a
	// line whose `after` is not the line kept before it has a gap before it
	// that nobody has seen into.
	QString after;
};

struct site_thread {
	QString id;          // the site's conversation id, e.g. /t/<id>/
	QString title;
	QString snippet;     // the last line as the site's list shows it
	site_time::stamp last;
	bool    unread = false;
	QString read_up_to;  // a line id: fuzznet's read position
	// **The person's picture and whether they are active now**, as the list
	// shows them (holder, 2026-12-12). The picture is an address on the
	// site's image server, signed and short-lived, so it is replaced at each
	// reading; "active" is only as fresh as the last reading.
	QString picture;
	bool    active = false;
	// Read back to the conversation's start: its first kept line is its
	// first (messenger_fetch, `--older all`).
	bool    start = false;
	// **How the start is known** (holder, 2026-12-14: "It needs to inform us
	// the same way facebook does that that is the start of the history"):
	// "page" when the page drew the conversation's opening card above its
	// first message -- certain -- or "dry" when asks for older lines stopped
	// bringing any, which is a judgement. Empty while the start is not known.
	QString start_by;
	// The opening card's own lines, as the page drew them: the person's name,
	// "You're friends on Facebook", the encryption notice. Empty until seen.
	QStringList opening;
};

class message_store : public QObject {
	Q_OBJECT
public:
	explicit message_store(QObject *parent = nullptr);

	// The conversation list as the site shows it, newest activity first.
	// Merged by id: a thread already known keeps its id and any time better
	// than the one now printed (site_time::better).
	void take_threads(const QString &site, const QList<site_thread> &threads);

	// One screenful of a conversation, in the order the site shows it. Merged
	// by id into what is already known: a line seen before keeps its place and
	// its best time, an edited text replaces the old one, and a new line goes
	// where it sat between its neighbours. Returns how many lines were new.
	// `screenful`: the lines are one stretch the page drew, in order, so each
	// is recorded as following the one before it (site_line::after). False
	// for lines from anywhere else -- the file, read back.
	int take_lines(const QString &site, const QString &thread,
	               const QList<site_line> &lines, bool screenful = true);
	// The conversation was read back to its start.
	// `by` is "page" (the opening card was seen; `opening` its lines) or
	// "dry"; a start the page showed is never made a guess again.
	void mark_start(const QString &site, const QString &thread,
	                const QString &by = QStringLiteral("dry"),
	                const QStringList &opening = QStringList());
	// Whether everything before the oldest of `seen` is kept, with no gap,
	// back to the start: then reading further back would bring nothing.
	bool whole_before(const QString &site, const QString &thread, const QSet<QString> &seen) const;
	// One field of a line's `extra`, read or set; set refuses past
	// k_extra_max and for a line not kept. For what this program adds to a
	// line itself: the photos written for another program.
	QJsonValue line_extra(const QString &site, const QString &thread,
	                      const QString &line, const QString &key) const;
	bool set_line_extra(const QString &site, const QString &thread,
	                    const QString &line, const QString &key, const QJsonValue &value);

	void mark_read(const QString &site, const QString &thread, const QString &line_id);

	// **For a site whose line ids are unique across conversations**
	// (Messenger's): which conversation other than `except` already holds
	// `line_id`, or empty. A line arriving for a second conversation was
	// read from a page still showing the first (#messenger-misfiled).
	QString thread_holding(const QString &site, const QString &line_id, const QString &except) const;
	// Each line held by more than one conversation of `site` stays only in
	// the one that read it first -- the conversation that was open when it
	// was read; the later copies were misfiled. Lines with no first-read
	// time decide nothing and stay. Returns how many copies went.
	int drop_misfiled(const QString &site);

	// **Keep the earlier text when a line's words are replaced** (a message
	// unsent, or edited), for the named site only, in each line's `extra`
	// under `prior` (#site-app-unsent). Off until set, and set from a
	// per-site choice; the kept text is as private as the message, so it
	// lives in the sealed store and goes with Clear browsing data.
	void set_keep_replaced(const QString &site, bool on);
	// **A site whose conversations run in time order** (Messenger's, not a
	// feed's, which the site ranks): stretches of lines read apart are put
	// in order by their times as they arrive (order_stretches).
	void set_time_ordered(const QString &site, bool on);

	// **A site whose line ids say when each was sent** (Messenger's,
	// messenger_app::time_of): better than anything the page prints, so it
	// replaces what was read, in what is kept already as well. `began` is for
	// a line whose id tells when it began and which the site lists by when it
	// ended, a call; its time is not one to put stretches in order by.
	struct id_time {
		QDateTime when;        // invalid: the id does not say
		bool      began = false;
	};
	using id_time_fn = std::function<id_time(const site_line &line)>;
	void set_id_times(const QString &site, id_time_fn fn);

	// Let a conversation's oldest lines go, by time, past `keep`: a feed is
	// read for what is new, and every save writes all of it.
	void keep_newest(const QString &site, const QString &thread, int keep);

	// A site app's own state, kept sealed with what it read and gone with
	// it: the feed's filters and what they learned (feed_filter.h), which
	// name the person's friends and quote their words. One object per key.
	QJsonObject aux(const QString &site, const QString &key) const;
	void set_aux(const QString &site, const QString &key, const QJsonObject &value);

	QList<site_thread> threads(const QString &site) const;
	QList<site_line>   lines(const QString &site, const QString &thread) const;
	site_thread        thread(const QString &site, const QString &id) const;

	// Clear browsing data's half: everything kept for a site.
	void forget_site(const QString &site);
	// Everything, the file on disk and its key included.
	void forget_all();

	// **Kept on disk as plaintext JSON, owner-only** (holder, 2026-12-08;
	// project.md, #site-app-plaintext). Earlier it was sealed with a key in
	// the Secret Service; the holder's considered view is that encrypting a
	// file in $HOME is obfuscation -- the key is on the same disk or in a
	// keyring that often auto-unlocks -- while real at-rest confidentiality
	// is the disk's job (full-disk or encrypted $HOME). Sealing also made one
	// bad byte, or an absent keyring, lose the whole store. So the store is a
	// `0600` file now, and the protection is the permissions and the disk.
	// A store a sealing build wrote (`old_sealed_path`) is read once through
	// the keyring and rewritten in the clear on the next save, its key then
	// dropped from the keyring. Loading merges into what is in memory; both
	// are called when a site app's window opens and closes.
	bool load_from_disk(QString *why = nullptr);
	bool save_to_disk(QString *why = nullptr);

	// The JSON form; pure, for a suite. `sealed`/`open_sealed` remain only to
	// read a sealing build's file at migration (open) and to exercise that in
	// the suite (seal).
	QByteArray to_json() const;
	bool       from_json(const QByteArray &json);
	QByteArray sealed(const QByteArray &key) const;
	bool       open_sealed(const QByteArray &blob, const QByteArray &key);
	// **What another program reads** (`hydra --messages`, #site-app-export):
	// one JSON object a line, so a reader needs nothing of this program's.
	// `site` and `thread` narrow it when not empty; `seen_since`, when valid,
	// keeps the lines this browser first read at or after it -- the question
	// an analysis fetching what is new asks, since a line's own time can be
	// a day or "3h" (site_time::precision) and an old line read late is new
	// to the reader. With `threads_only`, one line per conversation instead.
	struct export_query {
		QString   site;
		QString   thread;
		QDateTime seen_since;
		bool      threads_only = false;
		// Where a line's photos were written, to give their full paths.
		QString   photo_dir;
		// **A line's words as the site's own view draws them**, by site:
		// the store keeps what was read, and lines read before a capture
		// learned better still carry its headings run into the words.
		// Unset, the kept text. What it takes out of the words it hands
		// back in `extra` -- a heading as "context", the page's mark as
		// "edited" -- exported in the line's extra where the line has none.
		using text_fn = std::function<QString(const site_thread &, const QList<site_line> &,
		                                      const site_line &, QJsonObject *extra)>;
		QHash<QString, text_fn> text_for;
	};
	QByteArray export_lines(const export_query &query) const;

	static QString file_path();
	static QString old_sealed_path();   // a sealing build's file, for migration
	static const char *key_name();      // the migrated key's keyring item, for the suite

	// Bounds, public so a suite can say what it tested.
	static constexpr int k_text_max    = 20000;
	static constexpr int k_field_max   = 300;
	static constexpr int k_link_max    = 2000;
	static constexpr int k_extra_max   = 16000;   // compact JSON, per line
	static constexpr int k_threads_max = 5000;
	static constexpr int k_lines_max   = 100000;   // per conversation
	static constexpr int k_prior_max   = 50;        // kept earlier texts per line

signals:
	void threads_changed(const QString &site);
	void lines_changed(const QString &site, const QString &thread);

private:
	struct conversation {
		site_thread       head;
		QList<site_line>  lines;
		QHash<QString, int> index;   // line id -> position in `lines`
	};
	using site_map = QHash<QString, conversation>;
	QHash<QString, site_map> m_sites;
	QHash<QString, QJsonObject> m_aux;   // site -> { key: object }

	void reindex(conversation &c);
	bool order_stretches(const QString &site, conversation &c);
	// Whether lines nobody has seen may stand before line `i`.
	static bool gap_before(const conversation &c, int i);
	bool take_id_time(const QString &site, site_line &l) const;
	// The store's key, once the keyring has given it: a save every minute
	// must not be a bus call every minute. Dropped by forget_all().
	QByteArray m_key;
	bool key(QString *why, bool create);
	bool m_from_sealed = false;       // loaded a sealing build's file; rewrite plain
	bool m_migration_pending = false; // a sealed file exists but could not be read
	QSet<QString> m_time_ordered;    // sites ordered by time (above)
	QSet<QString> m_keep_replaced;   // sites that keep replaced text (above)
	QHash<QString, id_time_fn> m_id_times;   // sites whose ids say when (above)
};
