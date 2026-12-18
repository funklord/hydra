#pragma once

#include "message_store.h"
#include "site_app.h"

#include <QColor>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QUrl>
#include <QImage>
#include <QSet>

// Messenger, read from its own page (project.md, *Site apps*; the holder's
// first, 2026-12-02).
//
// **The DOM is the only source.** Messenger's chats are end-to-end encrypted,
// so nothing useful crosses the network; the page decrypts and renders, and
// the capture script reads what it rendered. What it relies on, from the
// session that read Messenger through this browser:
//
//   - each message carries `data-message-id`, and the list is virtualised --
//     a dozen or so in the DOM at once -- so screenfuls are merged by id
//     (message_store::take_lines);
//   - the scroll container is the descendant of `[role="log"]` that
//     overflows; scrolling it to the top loads older lines;
//   - a line's own time is only in an aria-label two levels above the
//     message element, of the form "Message sent 7:36 AM by You: ...";
//     between lines the page prints a day break ("Mon 2:01 PM", "Yesterday");
//   - who sent it is best read from the side the bubble sits on;
//   - emoji are images whose alt text is the character;
//   - a PIN or restore prompt needs the person: the script reads, never
//     clicks one.
//
// Conversations are the page's links to `/messages/t/<id>/` (or `/t/<id>/`
// on messenger.com), which is the one shape that has not moved.
class messenger_app : public site_app {
	Q_OBJECT
public:
	// `base` is facebook.com in use; a suite points it at a local fixture.
	explicit messenger_app(message_store *store,
	                       const QUrl &base = QUrl(QStringLiteral("https://www.facebook.com/")),
	                       QObject *parent = nullptr);

	QString id() const override { return QStringLiteral("messenger"); }
	// **For the log, never the words** (reported 2026-12-14: a whole trial's
	// log said nothing of the reading): "N lines, M stretches, oldest <time>"
	// for a kept conversation.
	QString kept_summary(const QString &thread) const;
	// The photos of `thread` already written at full size, as the capture
	// names them ("<line>#<n>"), so it does not draw and send them again.
	QJsonArray full_photos_kept(const QString &thread) const;
	QString title() const override { return QStringLiteral("Messenger"); }
	QUrl start_url() const override;
	bool owns(const QUrl &url) const override;
	QString capture_source() const override;
	int diet() const override;
	void take(const QJsonObject &record, const QDateTime &read_at) override;

	// The time and the sender out of a message's aria-label, e.g.
	// **When a message was sent, from its id** (the 0.72-040 trial,
	// 2026-12-17, against 1576 times read by hovering: 1562 to the minute,
	// 1572 within one). The 19 digits that end it, shifted right by 22 bits,
	// are milliseconds since 1970. A call's has 16, the same number without
	// its last three, and says when the call began, where the page says when
	// it ended. Invalid for any other id, and for one that gives a time no
	// message has.
	static message_store::id_time sent_at(const QString &id);
	// The same for a line as it is kept: nothing for one that says a message
	// was deleted, whose id is new and tells when that was done, while its
	// place and the page's own time stay those of the sending.
	static message_store::id_time time_of(const site_line &line);

	// "Enter, Message sent 7:36 AM by You: hello" -> "7:36 AM", "You". Empty
	// fields when the label does not say.
	struct label_reading {
		QString when;
		QString sender;
		QString said;   // the message as the label quotes it, maybe cut short
	};
	static label_reading read_label(const QString &label);



	// The conversation id in a Messenger address, or empty.
	static QString thread_of(const QUrl &url);

	// **Letting messages wait, when the person has chosen to** (holder,
	// 2026-12-03: a setting, off by default; project.md, #site-app-away).
	// The live page is 0.94 GB and is what reads a message as it arrives.
	// Chosen, a window ten minutes in the background lets it go, loads it
	// every five minutes to look, and lets it go again fifteen seconds after
	// the look has read the list: a message shows up to five minutes late.
	static constexpr site_app_host::away_plan k_away{ 10 * 60000, 5 * 60000, 15000 };
	// **With the window closed** (#site-app-background): nobody is about to
	// come back to it, so the page goes a minute after it falls asleep rather
	// than ten, and is looked at every five minutes as when away.
	static constexpr site_app_host::away_plan k_watch{ 60000, 5 * 60000, 15000 };
	// **With Facebook's own push on** (#web-push; holder, 2026-12-14: "any
	// poll you do to fb needs to be minimal, prefer to set up some kind of
	// notification"): a notification from Facebook starts a look at once
	// (main_window::site_notified), so the timed look is only a safety net
	// for one that never came -- every half hour.
	static constexpr site_app_host::away_plan k_watch_pushed{ 60000, 30 * 60000, 15000 };

signals:
	// The page put up a prompt only the person can answer -- a PIN, a
	// restore -- or took it down. Never answered from here.
	void prompt(bool open, const QString &text);
	// The page was asked to send: `ok` when the text was put in the
	// conversation's box and the send pressed, otherwise `why` not. Whether
	// it went is the line arriving, which the window waits for.
	void sent(const QString &nonce, bool ok, const QString &why);
	// A photo of a message arrived (#messenger-photos).
	void photo(const QString &thread, const QString &line);
	// A picture the page fetched itself, with its own session: one on the
	// site's own host (#messenger-pictures).
	void picture(const QUrl &url, const QImage &image);
	// The page's capture has started, on every load: what it should know
	// from the window (the pictures kept) is told again.
	void page_started(const QString &path);   // the new page's own
	// The page drew `thread`'s opening card: its history starts here
	// (message_store::mark_start, "page").
	void opening_seen(const QString &thread);
	// How a conversation looks changed: looks(thread).
	void looks_changed(const QString &thread);
	// Whether the open conversation has a message box on the page: the
	// account's conversation with itself has none (#site-app-send).
	void writable_changed(const QString &thread, bool writable);
	// A screenful of `thread` was read, new lines or not: what
	// messenger_fetch waits on, since a conversation already kept whole
	// draws nothing the store calls a change (#site-app-export).
	void lines_read(const QString &thread, const QStringList &ids);

public:
	// A message's photos as the page decrypted them, scaled: in memory only,
	// the newest k_photos_max messages' worth.
	QList<QImage> photos(const QString &thread, const QString &line) const {
		return m_photos.value(thread + QLatin1Char('|') + line);
	}
	static constexpr int k_photos_max = 300;

	// **Photos at full size, on disk, for another program** (#site-app-export):
	// while `hydra --messages --read` reads a conversation, each of its
	// photos is written here as <thread>/<line id>-<n>.jpg and listed in the
	// line's `extra` under `photos`. Only then: every photo of every
	// conversation read would grow without bound. Gone with Clear browsing
	// data, as the store is (message_store::forget_*).
	static QString photo_dir();
	void set_photo_dir(const QString &dir) { m_photo_dir = dir; }   // for a suite
	QString photo_folder() const { return m_photo_dir; }   // where this one keeps them
	// A full-size photo is several megabytes as JPEG text.
	int record_max() const override { return 16 << 20; }

	// **A conversation's own address**: the encrypted one where the list
	// links there. The plain address of an encrypted chat shows an older
	// copy that takes no reply (measured 2026-12-04).
	bool encrypted(const QString &thread) const { return m_encrypted.contains(thread); }
	QUrl address(const QString &thread) const;
	// **What may be fetched as a picture** (#messenger-pictures): an
	// address on the site's own image servers (fbcdn.net), or on the site
	// itself, and nothing else a page could name.
	bool picture_allowed(const QUrl &url) const;

	// Whether the page last showed a message box in that conversation;
	// true until it has been seen without one.
	bool writable(const QString &thread) const { return m_writable.value(thread, true); }

	// **How a conversation looks, as its page last showed it** (holder,
	// 2026-12-12): "Active now" or "Active 9m ago" from its header, its
	// theme's colour for one's own bubbles, and its background picture.
	// Read only while it is open, kept for the session.
	struct looks {
		QString presence;
		QColor  colour;
		QUrl    background;
	};
	looks looks_of(const QString &thread) const { return m_looks.value(thread); }
	// The colour a conversation with no theme of its own has (measured
	// 2026-12-12): drawn as one's own bubbles already are.
	static QColor default_colour() { return QColor(0x08, 0x66, 0xff); }

private:
	QString m_photo_dir = photo_dir();
	// Full-size photos written before their line was kept, by thread|line.
	QHash<QString, QList<QJsonObject>> m_waiting_photos;
	bool list_photo(const QString &thread, const QString &line, const QJsonObject &entry);
	QUrl m_base;
	QHash<QString, QList<QImage>> m_photos;
	QSet<QString> m_encrypted;
	QHash<QString, bool> m_writable;
	QHash<QString, looks> m_looks;
	bool m_repaired = false;   // drop_misfiled run on this store
};
