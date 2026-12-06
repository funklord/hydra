#pragma once

#include "feed_filter.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QVBoxLayout;
class feed_lists;
class QLabel;
class QPlainTextEdit;
class QSpinBox;

// The feed's filters, as lists a person can read and edit (project.md,
// #feed-filter): who and where is muted, which words, which kinds, bait,
// echoes, and what the learned filter was taught -- with a way to make it
// forget. One line per entry, so a list pasted from anywhere works.
class feed_filter_dialog : public QDialog {
	Q_OBJECT
public:
	// `model_state`: whether the local model can read the feed, and if not
	// why -- said beside the box its brief is written in.
	// `lists`: the lists a person can turn on (#feed-ties); none, no such
	// section.
	feed_filter_dialog(const feed_rules &rules, const feed_learner &learner,
	                   const QString &model_state = QString(), feed_lists *lists = nullptr,
	                   QWidget *parent = nullptr);

	feed_rules rules() const;
	bool forget_learned() const { return m_forget; }
	bool grow_again() const { return m_grow_again; }   // Grow Again was pressed

private:
	feed_rules m_rules;
	bool m_forget = false;
	QPlainTextEdit *m_people = nullptr, *m_places = nullptr, *m_sites = nullptr, *m_words = nullptr,
	               *m_criteria = nullptr;
	QCheckBox *m_reels = nullptr, *m_events = nullptr, *m_shares = nullptr, *m_links = nullptr,
	          *m_wordless = nullptr, *m_bait = nullptr, *m_pressure = nullptr, *m_judge_all = nullptr, *m_lists_teach = nullptr, *m_echoes = nullptr, *m_learn = nullptr;
	QSpinBox *m_threshold = nullptr;
	QSpinBox *m_per_day = nullptr;
	QSpinBox *m_push = nullptr, *m_push_days = nullptr;
	struct list_row {
		QString id;
		QCheckBox *on = nullptr;
		QComboBox *action = nullptr;
	};
	void fill_lists();
	feed_lists *m_lists = nullptr;
	QWidget *m_list_rows_box = nullptr;
	QVBoxLayout *m_list_rows_layout = nullptr;
	QList<list_row> m_list_rows;
	bool m_grow_again = false;
	QLabel *m_taught = nullptr;
};
