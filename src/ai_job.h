#pragma once

#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

// **One piece of AI work a person can watch, stop and kill** (project.md,
// #ai-jobs). Asked for on 2026-09-01 -- "a tiny display showing progress and
// a log for AI batch jobs", with "stop and kill buttons" -- and answered the
// same day:
//
//   - **Stop** lets the item in flight finish, then halts. What the model was
//     already asked is not wasted: its answer is used.
//   - **Kill** abandons it at once, the request already sent included.
//
// A job is what the work is (a feed being judged, a page investigated); the
// queue below decides when it runs. Subclasses do the work in `begin()`,
// react to `wind_down()` (stop after the current item) and `abandon()` (now),
// and call `end()` exactly once when they have stopped, for whatever reason.
// Progress is `done` of `total` items; `total` 0 means not known in advance.
class ai_job : public QObject {
	Q_OBJECT
public:
	enum class state {
		idle,       // never run, or ended and not asked for again
		queued,     // waiting for the queue to let it run
		running,
		stopping,   // Stop was asked; finishing the item in flight
		ended,
	};

	explicit ai_job(QObject *parent = nullptr) : QObject(parent) {}

	virtual QString title() const = 0;
	// **Runs at once, beside anything else, rather than waiting its turn.**
	// For work somebody started on purpose and is sitting in front of -- the
	// Annoyed window's investigation -- where a queue would only look broken.
	virtual bool interactive() const { return false; }

	state current() const { return m_state; }
	bool  active() const {
		return m_state == state::queued || m_state == state::running ||
		       m_state == state::stopping;
	}
	int     done() const { return m_done; }
	int     total() const { return m_total; }
	// How the last run ended, in a few words; empty while it has not.
	QString outcome() const { return m_outcome; }
	// The run's log, newest last, bounded at `k_log_max` lines.
	QStringList log() const { return m_log; }
	static constexpr int k_log_max = 200;

	// Called by the queue (or directly, with no queue): start the work.
	void run();
	// **The gentle one.** Queued: taken out of the queue, never started.
	// Running: the item in flight is finished, then the job ends.
	void stop();
	// **The hard one.** Ends now; whatever is in flight is abandoned.
	void kill();

signals:
	void job_changed();             // state or progress
	void job_line(const QString &line);
	void job_ended();

protected:
	virtual void begin() = 0;
	// Stop was asked while running. Finish the item in flight and then call
	// `end()`; with nothing in flight, call it now.
	virtual void wind_down() = 0;
	// Kill was asked. Abandon what is in flight; `end()` follows from the base.
	virtual void abandon() = 0;

	bool stopping() const { return m_state == state::stopping; }
	void set_progress(int done, int total);
	void add_line(const QString &line);
	// The work has stopped. Ignored when the job is not running, so a late
	// reply after Kill cannot end it twice.
	void end(const QString &outcome);

private:
	friend class ai_job_queue;
	void set_state(state s);

	state       m_state = state::idle;
	int         m_done = 0;
	int         m_total = 0;
	bool        m_abandoning = false;
	QString     m_outcome;
	QStringList m_log;
};

// **Where the AI work waits its turn, and the one list of it.** Background
// jobs run one at a time, oldest first: they share one model on one machine,
// and two at once only makes both slower and the machine less usable.
// Interactive jobs start at once. The queue owns nothing -- a job belongs to
// whatever made it -- and forgets a job that is destroyed.
//
// The list keeps ended jobs too, so their log can still be read, up to
// `k_ended_kept` of them; a job added again moves to the end.
class ai_job_queue : public QObject {
	Q_OBJECT
public:
	explicit ai_job_queue(QObject *parent = nullptr) : QObject(parent) {}

	// Ask for `job` to run. A job already queued or running is left alone.
	void add(ai_job *job);
	QList<ai_job *> jobs() const;
	// Jobs queued, running or stopping.
	int active() const;
	static constexpr int k_ended_kept = 8;

signals:
	void changed();

private:
	void pump();
	void drop_dead();
	void forget_ended();

	QList<QPointer<ai_job>> m_jobs;
};
