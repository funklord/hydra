#pragma once

#include "site_app.h"

#include <QHash>
#include <QObject>
#include <QString>

#include <functional>

class message_store;
class messenger_app;

// **What arrived in Messenger, whether or not its window is open**
// (project.md, #site-app-background). It watches the store the hidden page
// fills, and says `arrived` for a conversation that turns unread, or whose
// last line changes while it is unread -- by the conversation's name as the
// list shows it, never what was written (#site-app-notify).
//
// This was the window's own job until the page was allowed to outlive the
// window: a window that is not there cannot notice anything, so the watch
// lives as long as the browser and the window only says whether somebody is
// reading (`set_looking`).
//
// **Primed, not announced, after every start.** The first list a freshly
// loaded page reads is what was already waiting -- the window's bold rows
// show it -- and a page stopped and started again starts over, so what came
// in while nothing was reading is not announced as though it had just come.
class messenger_watch : public QObject {
	Q_OBJECT
public:
	messenger_watch(site_app_host *host, messenger_app *app, message_store *store,
	                QObject *parent = nullptr);

	// Whether arrivals are announced at all. Off by default.
	void set_notify(bool on) { m_notify = on; }
	bool notify() const { return m_notify; }
	// Somebody is reading Messenger now -- its window is active -- so nothing
	// is announced; the window shows it.
	void set_looking(std::function<bool()> looking) { m_looking = std::move(looking); }

signals:
	void arrived(const QString &thread, const QString &name);

private:
	void note();

	site_app_host *m_host;
	messenger_app *m_app;
	message_store *m_store;
	bool m_notify = false;
	bool m_primed = false;
	std::function<bool()> m_looking;
	QHash<QString, QString> m_unread;   // conversation -> its last line, while unread
};
