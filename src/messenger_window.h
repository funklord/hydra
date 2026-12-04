#pragma once

#include "messenger_app.h"
#include "site_app.h"

#include <QDateTime>
#include <QHash>
#include <QWidget>

class QLabel;
class QListWidget;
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

	// Whether a message arriving while the window is in the background is
	// announced, by `arrived` (#site-app-notify). Off by default.
	void set_notify(bool on) { m_notify = on; }

	// Open a conversation, as choosing it in the list does: what clicking
	// its notification does.
	void show_thread(const QString &thread);

	// Whether the window may send (#site-app-send). Off by default and
	// until the holder has tried it against the real Messenger: off, the
	// window is read-only as before and nothing below it is reachable.
	void set_sending(bool on);
	bool sending() const { return m_sending; }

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
	static constexpr int k_photo_h = 160;   // a message's photos, drawn this tall
	static constexpr int k_send_max = 5000;

signals:
	// The person wants the real page: a reply, a call, a photo, a setting.
	void open_in_tab(const QUrl &url);

	// **A conversation has something new and nobody is looking**: it turned
	// unread, or its last line changed while it was unread, with the window
	// in the background and the setting on. `name` is the conversation's as
	// the list shows it -- the one thing a notification carries.
	void arrived(const QString &thread, const QString &name);
	// The window is being looked at again: what was announced is seen.
	void seen();

protected:
	void changeEvent(QEvent *e) override;
	bool eventFilter(QObject *watched, QEvent *e) override;

private:
	void apply_away();
	void note_arrivals();
	void send_now();
	void sending_answered(const QString &nonce, bool ok, const QString &why);
	void check_delivered();
	void sending_done(const QString &status, bool clear);
	void refresh_threads();
	void refresh_lines();
	void show_state(site_app_host::state s);
	void choose(const QString &thread);

	site_app_host  *m_host;
	messenger_app  *m_app;
	message_store  *m_store;
	QString         m_thread;
	QString         m_prompt;    // a PIN or restore prompt the page put up
	bool            m_let_wait = false;
	site_app_host::away_plan m_away_plan;
	bool            m_notify = false;
	// Unread conversations and their last line, as last read. Not primed
	// until the page has been read once, so what was already waiting when the
	// window opened is not announced as though it had just come in.
	QHash<QString, QString> m_unread;
	bool            m_primed = false;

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

	QLabel      *m_status  = nullptr;
	QListWidget *m_threads = nullptr;
	QLabel      *m_title   = nullptr;
	QListWidget *m_lines   = nullptr;
	QPushButton *m_older   = nullptr;
	QPushButton *m_open    = nullptr;
	QLabel      *m_note    = nullptr;
	QWidget     *m_compose = nullptr;
	QPlainTextEdit *m_box  = nullptr;
	QPushButton *m_send    = nullptr;
	QLabel      *m_send_status = nullptr;
};
