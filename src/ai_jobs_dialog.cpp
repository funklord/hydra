#include "ai_jobs_dialog.h"

#include "ai_job.h"

#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSlider>
#include <QVBoxLayout>

namespace {

QString state_word(const ai_job *job) {
	switch (job->current()) {
	case ai_job::state::idle:     return QStringLiteral("idle");
	case ai_job::state::queued:   return QStringLiteral("waiting its turn");
	case ai_job::state::running:  return QStringLiteral("running");
	case ai_job::state::stopping: return QStringLiteral("stopping");
	case ai_job::state::ended:
		return job->outcome().isEmpty() ? QStringLiteral("ended") : job->outcome();
	}
	return QString();
}

QString count_of(const ai_job *job) {
	if (job->total() > 0)
		return QStringLiteral("%1/%2").arg(job->done()).arg(job->total());
	if (job->done() > 0)
		return QString::number(job->done());
	return QString();
}

}  // namespace

QString ai_jobs_dialog::describe(const ai_job *job) {
	const QString n = count_of(job);
	return n.isEmpty() ? QStringLiteral("%1 -- %2").arg(job->title(), state_word(job))
	                   : QStringLiteral("%1 -- %2, %3").arg(job->title(), state_word(job), n);
}

QString ai_jobs_dialog::summary(const ai_job_queue *queue) {
	if (!queue || queue->active() == 0)
		return QString();
	const ai_job *first = nullptr;
	for (const ai_job *j : queue->jobs())
		if (j->current() == ai_job::state::running || j->current() == ai_job::state::stopping) {
			first = j;
			break;
		}
	QString s = QStringLiteral("AI: ");
	if (first) {
		s += first->title();
		const QString n = count_of(first);
		if (!n.isEmpty())
			s += QLatin1Char(' ') + n;
	} else {
		s += QStringLiteral("waiting");
	}
	const int more = queue->active() - (first ? 1 : 0);
	if (more > 0 && first)
		s += QStringLiteral(" (+%1)").arg(more);
	return s;
}

ai_jobs_dialog::ai_jobs_dialog(ai_job_queue *queue, QWidget *parent)
  : QDialog(parent), m_queue(queue) {
	setWindowTitle(QStringLiteral("AI Work"));
	setObjectName(QStringLiteral("ai_jobs"));
	auto *box = new QVBoxLayout(this);

	m_list = new QListWidget(this);
	m_list->setObjectName(QStringLiteral("ai_jobs_list"));
	box->addWidget(m_list, 1);

	auto *row = new QHBoxLayout;
	m_stop = new QPushButton(QStringLiteral("S&top"), this);
	m_stop->setObjectName(QStringLiteral("ai_jobs_stop"));
	m_stop->setToolTip(QStringLiteral("Finishes the item the AI is working on, then stops. "
	                                  "Waiting work is taken off the queue."));
	m_kill = new QPushButton(QStringLiteral("&Kill"), this);
	m_kill->setObjectName(QStringLiteral("ai_jobs_kill"));
	m_kill->setToolTip(QStringLiteral("Stops now, and drops the request the AI is working on."));
	row->addWidget(m_stop);
	row->addWidget(m_kill);
	row->addStretch(1);
	box->addLayout(row);

	// The same knob as the Annoyed window's, writing the same setting: one
	// machine, one share of it for the AI.
	auto *load_row = new QHBoxLayout;
	auto *load_label = new QLabel(QStringLiteral("AI &load:"), this);
	m_load = new QSlider(Qt::Horizontal, this);
	m_load->setObjectName(QStringLiteral("ai_jobs_load"));
	m_load->setRange(1, 10);
	m_load->setPageStep(1);
	m_load->setValue(10);
	m_load->setToolTip(QStringLiteral("How much of this machine the AI may use. A local model "
	                                  "gets fewer threads from its next request, and at 30% or "
	                                  "less leaves memory after each answer."));
	load_label->setBuddy(m_load);
	m_load_text = new QLabel(QStringLiteral("100%"), this);
	m_load_text->setMinimumWidth(m_load_text->fontMetrics().horizontalAdvance("100%") + 4);
	load_row->addWidget(load_label);
	load_row->addWidget(m_load, 1);
	load_row->addWidget(m_load_text);
	box->addLayout(load_row);
	connect(m_load, &QSlider::valueChanged, this, [this](int tens) {
		m_load_text->setText(QStringLiteral("%1%").arg(tens * 10));
		emit load_changed(tens * 10);
	});

	m_log = new QPlainTextEdit(this);
	m_log->setObjectName(QStringLiteral("ai_jobs_log"));
	m_log->setReadOnly(true);
	m_log->setMaximumBlockCount(ai_job::k_log_max);
	box->addWidget(m_log, 2);

	auto *bb = new QDialogButtonBox(QDialogButtonBox::Close, this);
	connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
	box->addWidget(bb);

	connect(m_stop, &QPushButton::clicked, this, [this] {
		if (ai_job *j = selected())
			j->stop();
	});
	connect(m_kill, &QPushButton::clicked, this, [this] {
		if (ai_job *j = selected())
			j->kill();
	});
	connect(m_list, &QListWidget::currentRowChanged, this, &ai_jobs_dialog::show_selected);
	connect(m_queue, &ai_job_queue::changed, this, &ai_jobs_dialog::rebuild);
	rebuild();
	resize(520, 420);
}

void ai_jobs_dialog::set_load(int percent) {
	const QSignalBlocker quiet(m_load);
	const int tens = qBound(1, (percent + 5) / 10, 10);
	m_load->setValue(tens);
	m_load_text->setText(QStringLiteral("%1%").arg(tens * 10));
}

ai_job *ai_jobs_dialog::selected() const {
	const QList<ai_job *> jobs = m_queue->jobs();
	const int row = m_list->currentRow();
	return row >= 0 && row < jobs.size() ? jobs.at(row) : nullptr;
}

// Rows are rebuilt whole on every change -- a handful of jobs, a few times a
// second at most -- keeping the selection on the same job rather than the
// same row, since an ended job can move.
void ai_jobs_dialog::rebuild() {
	const QPointer<ai_job> keep = selected() ? selected() : m_shown.data();
	const QList<ai_job *> jobs = m_queue->jobs();
	const QSignalBlocker quiet(m_list);
	m_list->clear();
	int pick = -1;
	for (int i = 0; i < jobs.size(); ++i) {
		m_list->addItem(describe(jobs.at(i)));
		if (jobs.at(i) == keep)
			pick = i;
	}
	if (pick < 0)
		for (int i = 0; i < jobs.size(); ++i)
			if (jobs.at(i)->active()) {
				pick = i;
				break;
			}
	if (pick < 0 && !jobs.isEmpty())
		pick = int(jobs.size()) - 1;
	m_list->setCurrentRow(pick);
	show_selected();
}

void ai_jobs_dialog::show_selected() {
	ai_job *j = selected();
	m_stop->setEnabled(j && (j->current() == ai_job::state::queued ||
	                         j->current() == ai_job::state::running));
	m_kill->setEnabled(j && j->active());
	// The shown job's lines arrive through `job_line`, so the log is
	// replaced only when the selection moves to another job.
	if (j == m_shown)
		return;
	if (m_shown)
		disconnect(m_shown, &ai_job::job_line, this, nullptr);
	m_shown = j;
	m_log->setPlainText(j ? j->log().join(QLatin1Char('\n')) : QString());
	if (j)
		connect(j, &ai_job::job_line, this,
		        [this](const QString &line) { m_log->appendPlainText(line); });
}
