#pragma once

#include "messenger_app.h"
#include "site_app.h"

#include <QWidget>

class QLabel;
class QListWidget;
class QPushButton;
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

signals:
	// The person wants the real page: a reply, a call, a photo, a setting.
	void open_in_tab(const QUrl &url);

protected:
	void changeEvent(QEvent *e) override;

private:
	void apply_away();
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

	QLabel      *m_status  = nullptr;
	QListWidget *m_threads = nullptr;
	QLabel      *m_title   = nullptr;
	QListWidget *m_lines   = nullptr;
	QPushButton *m_older   = nullptr;
	QPushButton *m_open    = nullptr;
};
