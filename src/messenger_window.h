#pragma once

#include "messenger_app.h"
#include "site_app.h"

#include <QDateTime>
#include <QHash>
#include <QUrl>
#include <QWidget>

class QLabel;
class QListView;
class QListWidget;
class messenger_lines;
class site_pictures;
class QPlainTextEdit;
class QPushButton;
class QTimer;
class message_store;

// Messenger, drawn by Qt from what the hidden page read (project.md,
// *Site apps*). Conversations on the left, the open one on the right, and
// nothing of Facebook's own page: no ads, no notifications, no autoplay.
//
// **Read-only, for now.** Sending goes back through the hidden page, which is
// the only thing that can encrypt for Messenger; until that has been tried
// against the real page, "Open in a Tab" is how a reply is written, and every
// view says so rather than offering a box that may not send.
class messenger_window : public QWidget {
	Q_OBJECT
public:
	messenger_window(site_app_host *host, messenger_app *app, message_store *store,
	                 QWidget *parent = nullptr);

	QString current_thread() const { return m_thread; }

	// Whether, in the background, the page may go and be looked at now and
	// then (messenger_app::k_away). The setting's value; a suite hands its
	// own plan, in seconds rather than minutes.
	void set_let_wait(bool on, const site_app_host::away_plan &plan = messenger_app::k_away);

	// Open a conversation, as choosing it in the list does: what clicking
	// its notification does.
	void show_thread(const QString &thread);

	// **The next conversation the person opens here has its shape
	// recorded** (#site-app-export): structure.jsonl, words masked, as
	// `--read --structure` writes it -- but opened by the person reading,
	// so what it marks seen is theirs (holder, 2026-12-14: no --force).
	// Only that conversation, until another is opened or the window
	// closes. The thread being recorded, empty when none.
	void record_structure_next();
	bool structure_armed() const { return m_structure_armed; }
	QString structure_thread() const { return m_structure_thread; }

	// Whether the window may send (#site-app-send). Off by default and
	// until the holder has tried it against the real Messenger: off, the
	// window is read-only as before and nothing below it is reachable.
	void set_sending(bool on);
	bool sending() const { return m_sending; }
	~messenger_window() override;

	// How long the window may be in the background before its page goes
	// back to the conversation list; a suite shortens it.
	static constexpr int k_leave_ms = 30000;
	void set_leave_after(int ms);

	// How long a sent message is waited for in the log, and the longest
	// sent from here.
	static constexpr int k_send_wait_ms = 20000;
	// How long a sent line must stand in the log without "Couldn't send"
	// under it before the window says Sent: the page draws it at once,
	// before it has gone (2026-12-04).
	static constexpr int k_settle_ms = 6000;
	static constexpr int k_send_max = 5000;
	// How long an ask for older lines is given to bring them, doubled after
	// each that brought none, up to this many times (#messenger-history).
	static constexpr int k_older_wait_ms = 4000;
	static constexpr int k_older_misses = 2;
	// Mark as Seen: how long the page says it is seen, and how long the
	// list is given to show it read before the press is called not taken.
	static constexpr int k_seen_for_ms = 6000;
	static constexpr int k_mark_wait_ms = 20000;
	QPushButton *mark_seen_button() const { return m_mark_seen; }   // for a suite
	static constexpr int k_face_h = 36;   // the header's picture

signals:
	// The person wants the real page: a reply, a call, a photo, a setting.
	void open_in_tab(const QUrl &url);
	// A link in a message, chosen: a Facebook video's page is opened with
	// Find Media, to be watched (main_window).
	void open_link(const QUrl &url);
	// Facebook's push, asked for (holder, 2026-12-15: "activate facebook
	// push, I don't know where to do it"): main_window turns on Hydra's
	// part and opens Facebook's own (#web-push).
	void turn_on_push();

	// What arrived is `messenger_watch`'s to say (#site-app-background),
	// since the page can outlive this window.
	// The window is being looked at again: what was announced is seen.
	void seen();

protected:
	void changeEvent(QEvent *e) override;
	bool eventFilter(QObject *watched, QEvent *e) override;

private:
	void say_photos();
	void show_mark_seen();
	void mark_seen();
	void say_structure();
	bool    m_structure_armed = false;
	QString m_structure_thread;
	void apply_away();
	void send_now();
	void sending_answered(const QString &nonce, bool ok, const QString &why);
	void check_delivered();
	void sending_done(const QString &status, bool clear);
	void refresh_threads();
	void refresh_lines();
	void show_state(site_app_host::state s);
	void choose(const QString &thread);
	bool near_top() const;
	void show_head();
	static QUrl photo_key(const QString &thread, const QString &line, int n);
	void show_theme();
	void show_background();
	void want_older();
	void back_to_newest();

	site_app_host  *m_host;
	messenger_app  *m_app;
	message_store  *m_store;
	QString         m_thread;
	QString         m_prompt;    // a PIN or restore prompt the page put up
	bool            m_let_wait = false;
	site_app_host::away_plan m_away_plan;

	bool            m_sending = false;
	QTimer         *m_leave = nullptr;   // back to the list, in the background
	bool            m_left = false;      // went back; reopen when looked at
	// The one message on its way: sent once, and nothing else until its line
	// is in the log or the wait is over -- a second press while the first is
	// unconfirmed is how a message goes twice.
	struct outgoing {
		QString nonce, thread, text;
		QDateTime asked;
		QDateTime seen;      // when its line first stood in the log
		bool pressed = false;
	};
	outgoing        m_out;
	QTimer         *m_out_wait = nullptr;
	QTimer         *m_older_wait = nullptr;
	int             m_older_rows = 0;     // rows when older lines were last asked for
	int             m_older_misses = 0;   // asks in a row that brought none
	bool            m_older_asked = false;   // the page scrolled back since at newest

	QLabel      *m_status  = nullptr;
	QListWidget *m_threads = nullptr;
	QLabel      *m_title   = nullptr;
	QListView   *m_lines   = nullptr;
	messenger_lines *m_model = nullptr;
	site_pictures *m_pictures = nullptr;
	QHash<QString, QUrl> m_faces;   // a person's picture, by the name shown
	QLabel      *m_face    = nullptr;
	QLabel      *m_presence = nullptr;
	QPushButton *m_open    = nullptr;
	QPushButton *m_mark_seen = nullptr;
	QTimer      *m_mark_wait = nullptr;
	QString      m_marking;   // the conversation a Mark as Seen was for
	QLabel      *m_note    = nullptr;
	QWidget     *m_compose = nullptr;
	QPlainTextEdit *m_box  = nullptr;
	QPushButton *m_send    = nullptr;
	QLabel      *m_send_status = nullptr;
};
