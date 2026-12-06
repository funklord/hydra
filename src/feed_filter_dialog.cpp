#include "feed_filter_dialog.h"

#include "feed_ties.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFileDialog>
#include <QMessageBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QVBoxLayout>

namespace {

QStringList lines_of(const QPlainTextEdit *e) {
	QStringList out;
	for (const QString &l : e->toPlainText().split(QLatin1Char('\n'))) {
		const QString t = l.trimmed();
		if (!t.isEmpty() && !out.contains(t))
			out << t;
	}
	return out;
}

QPlainTextEdit *list_box(const QStringList &items, const QString &name, QWidget *parent) {
	auto *e = new QPlainTextEdit(items.join(QLatin1Char('\n')), parent);
	e->setAccessibleName(name);
	e->setTabChangesFocus(true);
	e->setFixedHeight(e->fontMetrics().lineSpacing() * 5 + 12);
	return e;
}

}  // namespace

feed_filter_dialog::feed_filter_dialog(const feed_rules &rules, const feed_learner &learner,
                                       const QString &model_state, feed_lists *lists, QWidget *parent)
  : QDialog(parent), m_rules(rules), m_lists(lists) {
	setWindowTitle(QStringLiteral("Feed Filters"));
	// The sections scroll, the buttons stay: with the lists the window
	// grew past a 1080-line screen (measured 2026-12-05, about 1300).
	auto *outer = new QVBoxLayout(this);
	auto *scroll = new QScrollArea(this);
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	auto *content = new QWidget(scroll);
	auto *v = new QVBoxLayout(content);
	v->setContentsMargins(0, 0, 0, 0);
	scroll->setWidget(content);
	outer->addWidget(scroll, 1);

	auto *mutes = new QGroupBox(QStringLiteral("Muted, one per line"), this);
	auto *mf = new QFormLayout(mutes);
	m_people = list_box(rules.people, QStringLiteral("Muted people"), mutes);
	m_places = list_box(rules.places, QStringLiteral("Muted groups and pages"), mutes);
	m_sites  = list_box(rules.sites, QStringLiteral("Muted sites"), mutes);
	m_words  = list_box(rules.words, QStringLiteral("Muted words"), mutes);
	mf->addRow(QStringLiteral("&People"), m_people);
	mf->addRow(QStringLiteral("&Groups and pages"), m_places);
	mf->addRow(QStringLiteral("&Sites"), m_sites);
	mf->addRow(QStringLiteral("&Words and phrases"), m_words);
	auto *hint = new QLabel(QStringLiteral("Words match whole, with case and accents ignored; "
	                                       "end one with * to match every word it starts."),
	                        mutes);
	hint->setWordWrap(true);
	hint->setEnabled(false);
	mf->addRow(hint);
	v->addWidget(mutes);

	auto *kinds = new QGroupBox(QStringLiteral("Leave out"), this);
	auto *kv = new QVBoxLayout(kinds);
	auto box = [&](const QString &text, bool on) {
		auto *c = new QCheckBox(text, kinds);
		c->setChecked(on);
		kv->addWidget(c);
		return c;
	};
	m_reels    = box(QStringLiteral("&Reels"), rules.hide_reels);
	m_events   = box(QStringLiteral("&Events"), rules.hide_events);
	m_shares   = box(QStringLiteral("Somebody else's post, s&hared"), rules.hide_shares);
	m_links    = box(QStringLiteral("&Links to elsewhere"), rules.hide_links);
	m_wordless = box(QStringLiteral("Stories with &no words (a new profile picture and the like)"),
	                 rules.hide_wordless);
	m_bait     = box(QStringLiteral("Engagement &bait: \"comment YES\", \"share if\", \"tag a friend\""),
	                 rules.hide_bait);
	m_pressure = box(QStringLiteral("Pressure to ac&t: calls to send, sign, sanction or stand with a side, "
	                                "with stock frames like \"unprovoked\""),
	                 rules.hide_pressure);
	m_echoes   = box(QStringLiteral("E&choes: show a link, a shared post or a chain post once, "
	                                "naming who else posted it"),
	                 rules.fold_echoes);
	auto *flood = new QHBoxLayout;
	flood->addWidget(new QLabel(QStringLiteral("At most"), kinds));
	m_per_day = new QSpinBox(kinds);
	m_per_day->setRange(0, 20);
	m_per_day->setSpecialValueText(QStringLiteral("any number of"));
	m_per_day->setValue(rules.per_day);
	m_per_day->setAccessibleName(QStringLiteral("Stories a day from one person or group"));
	flood->addWidget(m_per_day);
	flood->addWidget(new QLabel(QStringLiteral("stories a day from one person or group, the newest"), kinds));
	flood->addStretch(1);
	kv->addLayout(flood);
	// Pushes (#feed-filter): the same three words from many posters.
	auto *push = new QHBoxLayout;
	push->addWidget(new QLabel(QStringLiteral("Show once what"), kinds));
	m_push = new QSpinBox(kinds);
	m_push->setRange(0, 50);
	m_push->setSpecialValueText(QStringLiteral("(off)"));
	m_push->setValue(rules.push_posters > 1 ? rules.push_posters : 0);
	m_push->setAccessibleName(QStringLiteral("Different posters repeating the same words"));
	// One poster repeating itself is a flood, not a push: 1 is skipped.
	connect(m_push, &QSpinBox::valueChanged, this, [this, last = m_push->value()](int n) mutable {
		if (n == 1)
			m_push->setValue(last > 1 ? 0 : 2);
		else
			last = n;
	});
	push->addWidget(m_push);
	push->addWidget(new QLabel(QStringLiteral("or more different posters repeat within"), kinds));
	m_push_days = new QSpinBox(kinds);
	m_push_days->setRange(1, 30);
	m_push_days->setSuffix(QStringLiteral(" days"));
	m_push_days->setValue(qMax(1, rules.push_hours / 24));
	m_push_days->setAccessibleName(QStringLiteral("Days to count repeats over"));
	push->addWidget(m_push_days);
	push->addStretch(1);
	kv->addLayout(push);
	v->addWidget(kinds);

	// **Lists** (#feed-ties): each as its author describes it, off until
	// turned on, hiding or only marking what it ties.
	if (m_lists) {
		auto *group = new QGroupBox(QStringLiteral("Lists"), this);
		auto *gv = new QVBoxLayout(group);
		auto *about = new QLabel(QStringLiteral(
		  "A list names organisations; turned on, it takes in what they own, fund or share a board "
		  "member with, as Wikidata records it, and each story it ties says the chain."), group);
		about->setWordWrap(true);
		gv->addWidget(about);
		m_list_rows_box = new QWidget(group);
		m_list_rows_layout = new QVBoxLayout(m_list_rows_box);
		m_list_rows_layout->setContentsMargins(0, 0, 0, 0);
		gv->addWidget(m_list_rows_box);
		m_lists_teach = new QCheckBox(QStringLiteral("Let what the lists lea&ve out teach Show Less"), group);
		m_lists_teach->setToolTip(QStringLiteral("Each story a list leaves out counts once as one you asked for less of, "
		                                         "so stories like it are left out sooner."));
		m_lists_teach->setChecked(rules.lists_teach);
		gv->addWidget(m_lists_teach);
		auto *buttons = new QHBoxLayout;
		auto *add = new QPushButton(QStringLiteral("&Add List…"), group);
		auto *grow = new QPushButton(QStringLiteral("&Grow Again Now"), group);
		grow->setToolTip(QStringLiteral("Ask Wikidata again for the lists turned on, rather than after a week"));
		buttons->addWidget(add);
		buttons->addWidget(grow);
		buttons->addStretch(1);
		gv->addLayout(buttons);
		connect(add, &QPushButton::clicked, this, [this] {
			const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("Add a List"), QString(),
			                                                  QStringLiteral("Lists (*.json)"));
			if (path.isEmpty())
				return;
			QString why;
			if (!m_lists->add_file(path, &why))
				QMessageBox::warning(this, QStringLiteral("Add a List"),
				                     QStringLiteral("That file is not a list: %1.").arg(why));
		});
		connect(grow, &QPushButton::clicked, this, [this, grow] {
			m_grow_again = true;
			grow->setEnabled(false);
			grow->setText(QStringLiteral("Grown Again When You Press OK"));
		});
		connect(m_lists, &feed_lists::changed, this, &feed_filter_dialog::fill_lists);
		connect(m_lists, &feed_lists::progress, this, &feed_filter_dialog::fill_lists);
		fill_lists();
		v->addWidget(group);
	}

	auto *learned = new QGroupBox(QStringLiteral("Show less / Show more"), this);
	auto *lv = new QVBoxLayout(learned);
	m_taught = new QLabel(learned);
	m_taught->setWordWrap(true);
	m_taught->setText(QStringLiteral("Taught with %1 stories to show less of and %2 to show more of. "
	                                 "It hides nothing until it has %3 of the first.")
	                    .arg(learner.examples(true))
	                    .arg(learner.examples(false))
	                    .arg(feed_learner::k_examples_min));
	lv->addWidget(m_taught);
	m_learn = new QCheckBox(QStringLiteral("&Use what it was taught"), learned);
	m_learn->setChecked(rules.learn);
	lv->addWidget(m_learn);
	auto *row = new QHBoxLayout;
	auto *sure = new QLabel(QStringLiteral("Hide a story when it is this &sure:"), learned);
	row->addWidget(sure);
	m_threshold = new QSpinBox(learned);
	sure->setBuddy(m_threshold);
	m_threshold->setRange(50, 99);
	m_threshold->setSuffix(QStringLiteral(" %"));
	m_threshold->setValue(int(rules.learn_threshold * 100 + 0.5));
	row->addWidget(m_threshold);
	row->addStretch(1);
	lv->addLayout(row);
	auto *forget = new QPushButton(QStringLiteral("&Forget What It Was Taught"), learned);
	forget->setEnabled(learner.examples(true) + learner.examples(false) > 0);
	connect(forget, &QPushButton::clicked, this, [this, forget] {
		m_forget = true;
		forget->setEnabled(false);
		m_taught->setText(QStringLiteral("Forgotten when you press OK."));
	});
	lv->addWidget(forget, 0, Qt::AlignLeft);
	v->addWidget(learned);

	auto *judge = new QGroupBox(QStringLiteral("In your own words, read by the local model"), this);
	auto *jv = new QVBoxLayout(judge);
	m_criteria = new QPlainTextEdit(rules.criteria, judge);
	m_criteria->setAccessibleName(QStringLiteral("What the local model leaves out"));
	m_criteria->setPlaceholderText(QStringLiteral("e.g. posts about politics, and anything selling something"));
	m_criteria->setTabChangesFocus(true);
	m_criteria->setFixedHeight(m_criteria->fontMetrics().lineSpacing() * 3 + 12);
	jv->addWidget(m_criteria);
	m_judge_all = new QCheckBox(QStringLiteral("Ask it about &every story -- otherwise only those the other filters "
	                                           "are unsure of"), judge);
	m_judge_all->setChecked(rules.judge_all);
	jv->addWidget(m_judge_all);
	auto *state = new QLabel(model_state.isEmpty()
	                           ? QStringLiteral("Each story is read on this machine; nothing is sent "
	                                            "anywhere. Empty: off.")
	                           : model_state, judge);
	state->setWordWrap(true);
	state->setEnabled(false);
	jv->addWidget(state);
	v->addWidget(judge);

	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
	connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
	outer->addWidget(buttons);
	resize(sizeHint().width() + 40, 760);
}

// The rows again, keeping what was chosen in them.
void feed_filter_dialog::fill_lists() {
	for (const list_row &row : std::as_const(m_list_rows)) {
		if (row.on->isChecked())
			m_rules.lists.insert(row.id, row.action->currentIndex() == 1 ? QStringLiteral("mark") : QStringLiteral("hide"));
		else
			m_rules.lists.remove(row.id);
	}
	m_list_rows.clear();
	while (QLayoutItem *it = m_list_rows_layout->takeAt(0)) {
		delete it->widget();
		delete it;
	}
	const QList<feed_list> all = m_lists->available();
	if (all.isEmpty()) {
		auto *none = new QLabel(QStringLiteral("No lists yet. A list is a file; Add List takes one."), m_list_rows_box);
		none->setEnabled(false);
		m_list_rows_layout->addWidget(none);
		return;
	}
	for (const feed_list &l : all) {
		auto *row = new QWidget(m_list_rows_box);
		auto *rv = new QVBoxLayout(row);
		rv->setContentsMargins(0, 0, 0, 6);
		auto *top = new QHBoxLayout;
		list_row r;
		r.id = l.id;
		r.on = new QCheckBox(l.name, row);
		r.on->setChecked(m_rules.lists.contains(l.id));
		r.action = new QComboBox(row);
		r.action->addItems({ QStringLiteral("Leave out what it ties"), QStringLiteral("Only mark it") });
		r.action->setCurrentIndex(m_rules.lists.value(l.id) == QLatin1String("mark") ? 1 : 0);
		r.action->setAccessibleName(QStringLiteral("What %1 does").arg(l.name));
		r.action->setEnabled(r.on->isChecked());
		connect(r.on, &QCheckBox::toggled, r.action, &QWidget::setEnabled);
		top->addWidget(r.on);
		top->addWidget(r.action);
		top->addStretch(1);
		rv->addLayout(top);
		QString text = l.description;
		if (!l.author.isEmpty())
			text += (text.isEmpty() ? QString() : QStringLiteral(" ")) + QStringLiteral("By %1.").arg(l.author);
		text += QStringLiteral(" Starts from %1, %2 step%3 out%4%5.")
		          .arg(l.roots.size() == 1 ? QStringLiteral("1 organisation")
		                                   : QStringLiteral("%1 organisations").arg(l.roots.size()))
		          .arg(l.depth).arg(l.depth == 1 ? QString() : QStringLiteral("s"))
		          .arg(l.min_share > 0 ? QStringLiteral(", stakes of %1 % or more").arg(l.min_share * 100) : QString())
		          .arg(l.boards ? QStringLiteral(", shared board members counted") : QString());
		auto *desc = new QLabel(text.trimmed(), row);
		desc->setWordWrap(true);
		desc->setTextFormat(Qt::PlainText);
		rv->addWidget(desc);
		auto *state = new QLabel(m_lists->state(l.id), row);
		state->setWordWrap(true);
		state->setEnabled(false);
		rv->addWidget(state);
		m_list_rows_layout->addWidget(row);
		m_list_rows << r;
	}
}

feed_rules feed_filter_dialog::rules() const {
	feed_rules r = m_rules;   // the ids hidden and shown one by one stay
	for (const list_row &row : m_list_rows) {
		if (row.on->isChecked())
			r.lists.insert(row.id, row.action->currentIndex() == 1 ? QStringLiteral("mark") : QStringLiteral("hide"));
		else
			r.lists.remove(row.id);
	}
	r.people = lines_of(m_people);
	r.places = lines_of(m_places);
	r.sites  = lines_of(m_sites);
	r.words  = lines_of(m_words);
	r.hide_reels    = m_reels->isChecked();
	r.hide_events   = m_events->isChecked();
	r.hide_shares   = m_shares->isChecked();
	r.hide_links    = m_links->isChecked();
	r.hide_wordless = m_wordless->isChecked();
	r.hide_bait     = m_bait->isChecked();
	r.hide_pressure = m_pressure->isChecked();
	r.fold_echoes   = m_echoes->isChecked();
	r.learn         = m_learn->isChecked();
	r.learn_threshold = m_threshold->value() / 100.0;
	r.criteria = m_criteria->toPlainText().trimmed().left(2000);
	r.judge_all = m_judge_all->isChecked();
	if (m_lists_teach)
		r.lists_teach = m_lists_teach->isChecked();
	r.per_day = m_per_day->value();
	r.push_posters = m_push->value() > 1 ? m_push->value() : 0;
	r.push_hours = m_push_days->value() * 24;
	return r;
}
