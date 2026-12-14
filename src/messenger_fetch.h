#pragma once

#include <QObject>
#include <QSet>
#include <QString>

class message_store;
class messenger_app;
class site_app_host;
class QTimer;

// **A conversation read on another program's request** (project.md,
// #site-app-export): `hydra --messages --read THREAD --force`. The hidden
// page opens the conversation, the lines it draws are kept, `older` pages
// back are asked for, and the page goes back to the list. Opening a
// conversation marks it seen for its sender on Facebook, which is why the
// command refuses without --force; this side only does what it is asked.
//
// Done is "nothing new for a while": the page draws a conversation in
// pieces, and no signal says it has finished. One reading at a time.
class messenger_fetch : public QObject {
	Q_OBJECT
public:
	messenger_fetch(site_app_host *host, messenger_app *app, message_store *store,
	                QObject *parent = nullptr);

	// Begin reading `thread` and `older` pages before it, or with
	// k_all, back to its start. False, with `why`, when one is already
	// being read.
	// With `structure`, each message's shape -- its words masked -- is also
	// written beside the conversation's photos, as structure.jsonl.
	bool start(const QString &thread, int older, QString *why, bool structure = false);
	static constexpr int k_all = -1;
	// Ended now, as failed, when somebody else needs the page: the window
	// opened over a reading.
	void cancel(const QString &why);
	// **What stands between a reading and --force** (holder, 2026-12-14:
	// "--force is only to force it to download unread messages, else fetch
	// everything"): "unread" for a conversation the list last showed with
	// unread lines, "unknown" for one it never showed (it may be unread),
	// empty when opening it marks nothing new seen.
	static QString needs_force(const message_store *store, const QString &site,
	                           const QString &thread);
	// "reading N" (N lines kept so far), "done N", "done N start" (read
	// back to the conversation's start), or "failed: why"; empty before any.
	QString status() const { return m_status; }
	QString thread() const { return m_thread; }

	// How long the page may be quiet before a step counts as finished, and
	// the whole reading's ceiling. Public so a suite can name them.
	static constexpr int k_quiet_ms = 4000;
	static constexpr int k_first_ms = 30000;   // the first lines' wait
	static constexpr int k_ceiling_ms = 180000;   // a reading of N pages
	// **Back to the start is bounded by nothing new, not by a clock**
	// (reported 2026-12-13: a long conversation took fifteen minutes to read
	// whole). This many asks in a row that show no line this reading has
	// not already been shown, and the start is taken as reached. New to the
	// reading, not to the store: a conversation read before is scrolled
	// back through lines the store holds, and counting those as nothing new
	// stopped one at 156 of 200 calling it the start. The clock is only a
	// backstop against a page that keeps drawing for ever.
	static constexpr int k_dry_steps = 6;
	static constexpr int k_all_ceiling_ms = 4 * 3600 * 1000;

signals:
	void finished(const QString &thread);

private:
	void step();
	void finish(const QString &status);
	void say_modes();
	int kept() const;
	bool reading() const { return m_status.startsWith(QLatin1String("reading")); }

	site_app_host *m_host;
	messenger_app *m_app;
	message_store *m_store;
	QTimer *m_quiet;
	QTimer *m_ceiling;
	QString m_thread;
	QString m_status;
	int m_older_left = 0;
	bool m_all = false;
	bool m_structure = false;
	int m_dry = 0;          // asks in a row that showed no line not yet seen
	QSet<QString> m_seen;   // the lines this reading has been shown
	int m_seen_before = 0;  // how many before the last ask
	bool m_seen_lines = false;
	bool m_asked_again = false;   // the open asked a second time
	void ask_open();
};
