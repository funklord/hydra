#pragma once

#include "site_app.h"

#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QString>

#include <functional>

class message_store;
class messenger_app;

// **What arrived in Messenger, whether or not its window is open**
// (project.md, #site-app-background). It watches the store the hidden page
// fills, and says `arrived` for a conversation that turns unread, or whose
// last line changes while it is unread -- with the conversation's name and
// last line as the list shows them (#site-app-notify). The line is the
// list's, so telling it opens nothing and marks nothing read.
//
// This was the window's own job until the page was allowed to outlive the
// window: a window that is not there cannot notice anything, so the watch
// lives as long as the browser and the window only says whether somebody is
// reading (`set_looking`).
//
// **An arrival is told by its time, not by the list changing** (measured
// live, 2026-12-08). The real list keeps loading for many seconds and keeps
// redrawing: rows lower down appear, a row's weight and line settle -- and on
// a read-only run with nothing arriving, "turned unread, or its line changed
// while unread" announced fourteen conversations. So a conversation is
// announced when it is unread and its last activity, as the row shows it, is
// no older than the read before this one (a minute's slack, for "5m" counted
// down) and later than the time this watch last knew for it by more than the
// drift of a re-read "2h". A row that surfaces as the list loads is old; a row
// redrawn has not moved; a message that came in has.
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
	void arrived(const QString &thread, const QString &name, const QString &line);

private:
	void note();

	site_app_host *m_host;
	messenger_app *m_app;
	message_store *m_store;
	bool m_notify = false;
	bool m_primed = false;
	std::function<bool()> m_looking;
	QDateTime m_prev_read;                // when the list was last read
	QHash<QString, QDateTime> m_seen;     // conversation -> latest activity known
};
