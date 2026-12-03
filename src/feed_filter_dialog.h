#pragma once

#include "feed_filter.h"

#include <QDialog>

class QCheckBox;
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
	feed_filter_dialog(const feed_rules &rules, const feed_learner &learner,
	                   QWidget *parent = nullptr);

	feed_rules rules() const;
	bool forget_learned() const { return m_forget; }

private:
	feed_rules m_rules;
	bool m_forget = false;
	QPlainTextEdit *m_people = nullptr, *m_places = nullptr, *m_sites = nullptr, *m_words = nullptr;
	QCheckBox *m_reels = nullptr, *m_events = nullptr, *m_shares = nullptr, *m_links = nullptr,
	          *m_wordless = nullptr, *m_bait = nullptr, *m_echoes = nullptr, *m_learn = nullptr;
	QSpinBox *m_threshold = nullptr;
	QLabel *m_taught = nullptr;
};
