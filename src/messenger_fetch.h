#pragma once

#include <QObject>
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

	// Begin reading `thread` and `older` pages before it. False, with `why`,
	// when one is already being read.
	bool start(const QString &thread, int older, QString *why);
	// "reading", "done N" (N lines kept for it), or "failed: why"; empty
	// before any.
	QString status() const { return m_status; }
	QString thread() const { return m_thread; }

	// How long the page may be quiet before a step counts as finished, and
	// the whole reading's ceiling. Public so a suite can name them.
	static constexpr int k_quiet_ms = 4000;
	static constexpr int k_first_ms = 30000;   // the first lines' wait
	static constexpr int k_ceiling_ms = 180000;

signals:
	void finished(const QString &thread);

private:
	void step();
	void finish(const QString &status);

	site_app_host *m_host;
	messenger_app *m_app;
	message_store *m_store;
	QTimer *m_quiet;
	QTimer *m_ceiling;
	QString m_thread;
	QString m_status;
	int m_older_left = 0;
	bool m_seen_lines = false;
};
