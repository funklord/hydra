#pragma once

#include "message_store.h"

#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>

class message_store;
class messenger_app;
class messenger_fetch;
class site_app_host;
class QTimer;

// **What a conversation holds, fetched with its window closed** (holder,
// 2026-12-14: "Hydra also does not read/download in the background", and it
// should -- new lines, photos, videos; project.md #messenger-download).
// It rides on the background watch's looks (#site-app-background): after a
// look has read the list, it opens conversations one at a time through
// `messenger_fetch`, which writes their photos and videos as it reads.
//
// **Unread ones too** (holder, 2026-12-14: "I already read new messages in
// hydra and they were not marked seen until I opened them in the browser
// so clearly it is already working"): the hidden page is never seen or in
// front, and Facebook marks nothing seen from it. Seen is the person's to
// say, with the window's Mark as Seen (#messenger-mark-seen).
//
// What is chosen: a conversation whose list row says it moved after the
// newest line kept, newest first, every one that moved. **Only what
// moved, never history** (holder, 2026-12-14: "any poll you do to fb needs
// to be minimal, prefer to set up some kind of notification"): reading a
// conversation back is many loads of Facebook's page, and is left to the
// window and `--read`. A look itself is started by Facebook's own push
// where that is on (#web-push), the timed look only a safety net.
class messenger_download : public QObject {
	Q_OBJECT
public:
	messenger_download(site_app_host *host, messenger_app *app, message_store *store,
	                   messenger_fetch *fetch, QObject *parent = nullptr);

	// On while the background reading is chosen and no window has the page.
	void set_on(bool on);
	bool on() const { return m_on; }
	bool busy() const { return m_busy; }
	// Something arrived (Facebook's own notification): the next list read
	// starts a round, even within the look that already had one.
	void new_look() { m_this_look = 0; m_look_done = false; m_read_this_look.clear(); }

	// The next conversation to read and how many pages back, or empty.
	struct choice {
		QString thread;
		int older = 0;
		QString why;   // "newer", for the log
	};
	choice next() const;

	static constexpr int k_settle_ms = 8000;   // the list loading and redrawing, after a look

	// The list's time for each as it was read last. Not read again before
	// that has moved, where nothing came of it, or where the newest line is a
	// call: kept by when it began, and listed by when it ended.
	struct last_read {
		QDateTime listed;
		int       dry = 0;   // readings in a row that brought nothing
	};
	static bool has_newer(const site_thread &t, const QList<site_line> &lines, const last_read &before);

signals:
	// A reading started or the round ended: the page must not be let go
	// while one runs (site_app_host::set_away).
	void busy_changed(bool busy);

private:
	void step();
	void done(const QString &thread);

	site_app_host *m_host;
	messenger_app *m_app;
	message_store *m_store;
	messenger_fetch *m_fetch;
	QTimer *m_settle;
	bool m_on = false;
	bool m_busy = false;
	int m_this_look = 0;      // readings this look, for the log
	bool m_look_done = false; // nothing left to read this look
	QSet<QString> m_read_this_look;   // each once a look, so one that still
	                                  // looks moved after it is read ends
	QString m_reading;
	int m_kept_before = 0;
	QHash<QString, last_read> m_last_read;
};
