#pragma once

#include "messenger_pace.h"

#include <QElapsedTimer>
#include <QObject>
#include <QSet>
#include <QString>

class message_store;
class messenger_app;
class site_app_host;
class QTimer;

// **A conversation read on another program's request** (project.md,
// #site-app-export): `hydra --messages --read THREAD`, and the background
// download. The hidden page opens the conversation, the lines it draws are
// kept, `older` pages back are asked for, and the page goes back to the
// list. Reading there marks nothing seen on Facebook (the holder,
// 2026-12-14); the window's Mark as Seen does.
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
	// `asker` names who wants it, for the log: "on request" (another
	// program, --read) or "in the background" (messenger_download).
	// **Only what is not kept yet** (2026-12-17: a conversation kept whole
	// was read from end to end again, some 170 asks of Facebook for
	// nothing): older lines are asked for until what is shown joins what is
	// kept, where that runs without a gap to the start. `again` reads on.
	bool start(const QString &thread, int older, QString *why, bool structure = false,
	           const QString &asker = QStringLiteral("on request"), bool again = false);
	static constexpr int k_all = -1;
	// Ended now, as failed, when somebody else needs the page: the window
	// opened over a reading.
	void cancel(const QString &why);
	// "reading N shown S asks A", with " until HH:MM" while the hour's asks
	// are used up; "done N"; "done N start", kept back to the conversation's
	// start; "done N limit", ended by the reading's own limit of asks; or
	// "failed: why". N is the lines kept. Empty before any.
	QString status() const { return m_status; }
	// **Ended when whoever asked has gone** (2026-12-17: the command gave
	// up, and the page went on asking Facebook for twenty minutes with
	// nobody waiting). Called after start() and at each question about it:
	// with none for a minute, the reading is cancelled.
	void still_wanted();
	static constexpr int k_wanted_ms = 30000;   // twice, unasked, ends it
	// Shared by every reading; a suite sets its own figures.
	messenger_pace &pace() { return m_pace; }
	QString thread() const { return m_thread; }
	int seconds() const { return m_opened.isValid() ? int(m_opened.elapsed() / 1000) : 0; }   // since its open

	// How long the page may be quiet before a step counts as finished, and
	// the whole reading's ceiling. Public so a suite can name them.
	static constexpr int k_quiet_ms = 4000;
	static constexpr int k_first_ms = 30000;   // the first lines' wait
	// **And for a page already at the conversation**, which is loading it: an
	// encrypted one took half a minute in an ordinary tab, and asking for it
	// again loads the page from the beginning (2026-12-17: 62 of 148
	// readings "drew nothing in 60 s").
	static constexpr int k_patience_ms = 180000;
	// A page that goes on drawing is taken as read after this long, at each
	// ask. The whole is bounded by the number of asks (messenger_pace).
	static constexpr int k_ceiling_ms = 180000;
	// **Back to the start is bounded by nothing new, not by a clock**
	// (reported 2026-12-13: a long conversation took fifteen minutes to read
	// whole). This many asks in a row that show no line this reading has
	// not already been shown, and the start is taken as reached. New to the
	// reading, not to the store: a conversation read before is scrolled
	// back through lines the store holds, and counting those as nothing new
	// stopped one at 156 of 200 calling it the start.
	static constexpr int k_dry_steps = 6;

signals:
	void finished(const QString &thread);

private:
	void step();
	void ask_older();      // after a pause, and when the hour allows
	void say_reading(const QString &more = QString());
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
	bool m_again = false;
	bool m_pausing = false;   // between one ask and the next
	int m_asks = 0;           // made by this reading
	messenger_pace m_pace;
	QTimer *m_pause;
	QTimer *m_wanted;
	int m_unasked = 0;        // m_wanted's turns since anybody asked
	int m_dry = 0;          // asks in a row that showed no line not yet seen
	QSet<QString> m_seen;   // the lines this reading has been shown
	int m_seen_before = 0;  // how many before the last ask
	bool m_seen_lines = false;
	bool m_reached = false;   // the page drew the opening card
	bool m_asked_again = false;   // the open asked a second time
	QString m_page_path;          // as the last page that began said
	bool m_told_again = false;    // a page that began anew told once more
	bool m_open_live = false;     // asked of a page that was up, and not queued for one loading
	QElapsedTimer m_opened;       // since the last open
	void ask_open();
	void say_open();
};
