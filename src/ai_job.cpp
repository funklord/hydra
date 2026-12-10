#include "ai_job.h"

void ai_job::set_state(state s) {
	if (m_state == s)
		return;
	m_state = s;
	emit job_changed();
}

void ai_job::run() {
	if (m_state == state::running || m_state == state::stopping)
		return;
	m_done = 0;
	m_total = 0;
	m_outcome.clear();
	set_state(state::running);
	begin();
}

void ai_job::stop() {
	switch (m_state) {
	case state::queued:
		m_outcome = QStringLiteral("stopped before it began");
		add_line(QStringLiteral("Stopped before it began."));
		set_state(state::ended);
		emit job_ended();
		return;
	case state::running:
		set_state(state::stopping);
		add_line(QStringLiteral("Stopping once the item in flight is done."));
		wind_down();
		return;
	default:
		return;
	}
}

void ai_job::kill() {
	switch (m_state) {
	case state::queued:
		stop();
		return;
	case state::running:
	case state::stopping:
		// Cancelling a request can report its failure synchronously, and
		// the job's own handler would then end it as "failed"; while
		// abandoning, only this end counts.
		m_abandoning = true;
		abandon();
		m_abandoning = false;
		end(QStringLiteral("killed"));
		return;
	default:
		return;
	}
}

void ai_job::set_progress(int done, int total) {
	if (done == m_done && total == m_total)
		return;
	m_done = done;
	m_total = total;
	emit job_changed();
}

void ai_job::add_line(const QString &line) {
	m_log << line;
	while (m_log.size() > k_log_max)
		m_log.removeFirst();
	emit job_line(line);
}

void ai_job::end(const QString &outcome) {
	if (m_abandoning)
		return;
	if (m_state != state::running && m_state != state::stopping)
		return;
	m_outcome = outcome;
	add_line(QStringLiteral("Ended: ") + outcome);
	set_state(state::ended);
	emit job_ended();
}

void ai_job_queue::add(ai_job *job) {
	if (!job || job->active())
		return;
	m_jobs.removeAll(QPointer<ai_job>(job));
	// Unique, so a job asked for again and again is connected once.
	connect(job, &ai_job::job_changed, this, &ai_job_queue::changed,
	        Qt::UniqueConnection);
	connect(job, &ai_job::job_ended, this, &ai_job_queue::pump,
	        Qt::UniqueConnection);
	connect(job, &QObject::destroyed, this, &ai_job_queue::drop_dead,
	        Qt::UniqueConnection);
	m_jobs << QPointer<ai_job>(job);
	job->set_state(ai_job::state::queued);
	if (job->interactive())
		job->run();
	forget_ended();
	pump();
}

// A job was destroyed: its QPointer is already null. Drop it, and let the
// next one go -- a running job deleted mid-run ends nothing else's turn.
void ai_job_queue::drop_dead() {
	m_jobs.removeAll(QPointer<ai_job>());
	pump();
}

QList<ai_job *> ai_job_queue::jobs() const {
	QList<ai_job *> out;
	for (const QPointer<ai_job> &j : m_jobs)
		if (j)
			out << j.data();
	return out;
}

int ai_job_queue::active() const {
	int n = 0;
	for (const QPointer<ai_job> &j : m_jobs)
		if (j && j->active())
			++n;
	return n;
}

// One background job at a time: start the oldest queued one when no other
// background job is running or stopping.
void ai_job_queue::pump() {
	ai_job *next = nullptr;
	for (const QPointer<ai_job> &j : std::as_const(m_jobs)) {
		if (!j || j->interactive())
			continue;
		const ai_job::state s = j->current();
		if (s == ai_job::state::running || s == ai_job::state::stopping)
			return;
		if (s == ai_job::state::queued && !next)
			next = j.data();
	}
	if (next)
		next->run();
	emit changed();
}

void ai_job_queue::forget_ended() {
	int ended = 0;
	for (const QPointer<ai_job> &j : std::as_const(m_jobs))
		if (j && !j->active())
			++ended;
	for (int i = 0; i < m_jobs.size() && ended > k_ended_kept;) {
		if (m_jobs.at(i) && !m_jobs.at(i)->active()) {
			m_jobs.removeAt(i);
			--ended;
		} else {
			++i;
		}
	}
}
