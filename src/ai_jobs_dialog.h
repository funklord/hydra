#pragma once

#include <QDialog>
#include <QPointer>

class QLabel;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QSlider;
class ai_job;
class ai_job_queue;

// **The one place the AI work is shown** (project.md, #ai-jobs): every job
// the queue knows, with its state and progress, the selected one's log, Stop
// and Kill for it, and the load knob -- the 2026-09-01 requirement's "tiny
// display" expanded, as `downloads_dialog` is from its own indicator.
//
// A job with a window of its own (the Annoyed window's investigation) keeps
// its questions there; this lists it beside the rest so nothing running is
// out of sight.
class ai_jobs_dialog : public QDialog {
	Q_OBJECT
public:
	ai_jobs_dialog(ai_job_queue *queue, QWidget *parent = nullptr);

	// The knob's position, without emitting `load_changed`.
	void set_load(int percent);

	// "AI: <title> 3/8", or empty when nothing is queued or running: what the
	// status-bar button says. Pure on the queue, so a suite can ask it.
	static QString summary(const ai_job_queue *queue);
	// One row's text: title, state, progress, outcome.
	static QString describe(const ai_job *job);

signals:
	void load_changed(int percent);

private:
	void rebuild();
	void show_selected();
	ai_job *selected() const;

	ai_job_queue    *m_queue = nullptr;
	QListWidget     *m_list = nullptr;
	QPlainTextEdit  *m_log = nullptr;
	QPushButton     *m_stop = nullptr;
	QPushButton     *m_kill = nullptr;
	QSlider         *m_load = nullptr;
	QLabel          *m_load_text = nullptr;
	QPointer<ai_job> m_shown;
};
