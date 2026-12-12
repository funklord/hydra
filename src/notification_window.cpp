#include "notification_window.h"

#include "empty_state.h"
#include "flow_layout.h"
#include "notification_filter.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTabWidget>
#include <QTreeWidget>
#include <QTimer>
#include <QVBoxLayout>

#ifdef Q_OS_ANDROID
#include <QCoreApplication>
#include <QJniEnvironment>
#include <QJniObject>
#endif

namespace {

enum column { when, times, verdict, app, what, why };

QString verdict_word(notification_rule::action a) {
	return a == notification_rule::action::loud ? QStringLiteral("loud")
	     : a == notification_rule::action::hide ? QStringLiteral("hidden")
	                                            : QStringLiteral("left");
}

QString summary_of(const notification_record &n) {
	QString text = n.title;
	const QString body = (n.messages.isEmpty() ? n.text : n.messages.last().text).simplified();
	if (!body.isEmpty())
		text += (text.isEmpty() ? QString() : QStringLiteral(": ")) + body;
	return text.simplified();
}

// The reaches offered, in the order a person narrows them; the second is
// the word `notification_apply_mark` reads.
const QList<QPair<QString, QString>> k_reaches{
	{ QStringLiteral("Like this one"), QString() },
	{ QStringLiteral("From this sender"), QStringLiteral("from") },
	{ QStringLiteral("On this channel"), QStringLiteral("channel") },
	{ QStringLiteral("The whole app"), QStringLiteral("app") },
	{ QStringLiteral("Containing these words:"), QStringLiteral("words") },
};

}  // namespace

notification_window::notification_window(notification_store *store, QWidget *parent)
  : QDialog(parent), m_store(store) {
	setWindowTitle(QStringLiteral("Notifications"));
	setObjectName(QStringLiteral("notification_window"));
	auto *box = new QVBoxLayout(this);
	auto *tabs = new QTabWidget(this);
	box->addWidget(tabs, 1);

	// --- History ---------------------------------------------------------
	auto *history = new QWidget(tabs);
	auto *hv = new QVBoxLayout(history);
	m_search = new QLineEdit(history);
	m_search->setObjectName(QStringLiteral("notification_search"));
	m_search->setPlaceholderText(QStringLiteral("app:shop from:mamma is:hidden after:2026-12-01 \"a phrase\" -word"));
	m_search->setClearButtonEnabled(true);
	hv->addWidget(m_search);
	m_search_problems = new QLabel(history);
	m_search_problems->setObjectName(QStringLiteral("notification_search_problems"));
	m_search_problems->setWordWrap(true);
	m_search_problems->hide();
	hv->addWidget(m_search_problems);

	m_list = new QTreeWidget(history);
	m_list->setObjectName(QStringLiteral("notification_list"));
	m_list->setHeaderLabels({ QStringLiteral("When"), QStringLiteral("Times"), QStringLiteral("Now"),
	                          QStringLiteral("App"), QStringLiteral("Notification"), QStringLiteral("Why") });
	m_list->setRootIsDecorated(false);
	m_empty = new empty_state(m_list, this);
	m_list->setUniformRowHeights(true);
	m_list->setAlternatingRowColors(true);
	// The short columns as wide as what they hold; the notification itself
	// takes what is left, since it is what is read.
	m_list->header()->setStretchLastSection(false);
	for (const int c : { int(column::when), int(column::times), int(column::verdict), int(column::app),
	                     int(column::why) })
		m_list->header()->setSectionResizeMode(c, QHeaderView::ResizeToContents);
	m_list->header()->setSectionResizeMode(column::what, QHeaderView::Stretch);
	hv->addWidget(m_list, 1);
	m_count = new QLabel(history);
	m_count->setObjectName(QStringLiteral("notification_count"));
	hv->addWidget(m_count);

	auto *marks = new QHBoxLayout;
	auto *reach_label = new QLabel(QStringLiteral("&Reach:"), history);
	m_reach = new QComboBox(history);
	m_reach->setObjectName(QStringLiteral("notification_reach"));
	for (const auto &r : k_reaches)
		m_reach->addItem(r.first, r.second);
	reach_label->setBuddy(m_reach);
	m_words = new QLineEdit(history);
	m_words->setObjectName(QStringLiteral("notification_reach_words"));
	m_words->setPlaceholderText(QStringLiteral("words that make it this type"));
	m_words->setEnabled(false);
	marks->addWidget(reach_label);
	marks->addWidget(m_reach);
	marks->addWidget(m_words, 1);
	hv->addLayout(marks);
	// A row that wraps: five buttons in one line are wider than a phone, and
	// a dialog cannot be made narrower than its widest row, so on the
	// emulator Unmark and Close were off the screen (as the downloads
	// dialog's were, flow_layout.h).
	auto *buttons = new flow_layout;
	const QList<QPair<QString, QString>> actions{
		{ QStringLiteral("&Highlight"), QStringLiteral("highlight") },
		{ QStringLiteral("&Strengthen"), QStringLiteral("strengthen") },
		{ QStringLiteral("&Weaken"), QStringLiteral("weaken") },
		{ QStringLiteral("&Ban"), QStringLiteral("ban") },
		{ QStringLiteral("&Unmark"), QStringLiteral("unmark") },
	};
	const QStringList tips{
		QStringLiteral("Always loud, as far as the reach goes. A highlight wins over a ban."),
		QStringLiteral("More like this; once sure, never hidden."),
		QStringLiteral("Less like this; once sure, hidden."),
		QStringLiteral("Always hidden, as far as the reach goes, unless something highlights or keeps it."),
		QStringLiteral("Take back every highlight and ban that reaches this one."),
	};
	for (int i = 0; i < actions.size(); ++i) {
		auto *b = new QPushButton(actions.at(i).first, history);
		b->setObjectName(QStringLiteral("mark_") + actions.at(i).second);
		b->setToolTip(tips.at(i));
		b->setEnabled(false);
		const QString word = actions.at(i).second;
		connect(b, &QPushButton::clicked, this, [this, word] { mark(word); });
		buttons->addWidget(b);
		m_mark_buttons << b;
	}
	hv->addLayout(buttons);
	tabs->addTab(history, QStringLiteral("&History"));

	// --- Rules -----------------------------------------------------------
	auto *rules = new QWidget(tabs);
	auto *rv = new QVBoxLayout(rules);
	auto *rules_help = new QLabel(
	  QStringLiteral("One a line: loud, leave or hide, then fields and patterns -- app, channel, category, "
	                 "from, text; a word, a \"phrase\" or a /pattern/. The stronger wins: loud over leave "
	                 "over hide. And forget lines: forget 90d, forget 2GB, each with a search after it. "
	                 "A loud rule may say what it does on the phone first: loud alarm app com.door."),
	  rules);
	rules_help->setWordWrap(true);
	rv->addWidget(rules_help);
	m_rules = new QPlainTextEdit(rules);
	m_rules->setObjectName(QStringLiteral("notification_rules_edit"));
	m_rules->setPlaceholderText(QStringLiteral("hide app com.shop.*\nloud app com.shop.* text \"has shipped\"\n"
	                                           "forget 365d"));
	rv->addWidget(m_rules, 2);
	m_rule_problems = new QListWidget(rules);
	m_rule_problems->setObjectName(QStringLiteral("notification_rule_problems"));
	m_rule_problems->setMaximumHeight(m_rule_problems->fontMetrics().height() * 6);
	rv->addWidget(m_rule_problems);
	// **What a loud one does, as boxes** rather than a line to remember
	// the words of: a click writes the `alert` line into the text above,
	// saved with the rest, and the text sets the boxes as it is typed.
	auto *alert_row = new flow_layout;
	alert_row->addWidget(new QLabel(QStringLiteral("A loud one, on the phone:"), rules));
	m_torch = new QCheckBox(QStringLiteral("Flash the &torch"), rules);
	m_torch->setObjectName(QStringLiteral("notification_alert_torch"));
	m_alarm = new QCheckBox(QStringLiteral("Sound an &alarm"), rules);
	m_alarm->setObjectName(QStringLiteral("notification_alert_alarm"));
	m_alarm->setToolTip(QStringLiteral("On the alarm stream, which silent mode does not quiet"));
	m_screen = new QCheckBox(QStringLiteral("Wake the scr&een"), rules);
	m_screen->setObjectName(QStringLiteral("notification_alert_screen"));
	for (QCheckBox *c : { m_torch, m_alarm, m_screen }) {
		alert_row->addWidget(c);
		connect(c, &QCheckBox::toggled, this, &notification_window::write_alert);
	}
#ifdef Q_OS_ANDROID
	// Tried as ticked, for five seconds: the same code a loud one runs.
	auto *try_alert = new QPushButton(QStringLiteral("Tr&y"), rules);
	connect(try_alert, &QPushButton::clicked, this, [this] {
		const int alert = (m_torch->isChecked() ? notification_alert_torch : 0)
		                | (m_alarm->isChecked() ? notification_alert_alarm : 0)
		                | (m_screen->isChecked() ? notification_alert_screen : 0);
		const char *cls = "se/vibes/hydra/LoudAlert";
		QJniObject::callStaticMethod<void>(cls, "start", "(Landroid/content/Context;Ljava/lang/String;I)V",
		                                   QNativeInterface::QAndroidApplication::context().object(),
		                                   QJniObject::fromString(QStringLiteral("try")).object<jstring>(),
		                                   jint(alert));
		QJniEnvironment().checkAndClearExceptions();
		QTimer::singleShot(5000, qApp, [cls] {
			QJniObject::callStaticMethod<void>(cls, "stop", "(Ljava/lang/String;)V",
			                                   QJniObject::fromString(QStringLiteral("try")).object<jstring>());
			QJniEnvironment().checkAndClearExceptions();
		});
	});
	alert_row->addWidget(try_alert);
#endif
	rv->addLayout(alert_row);
	m_save = new QPushButton(QStringLiteral("Sa&ve Rules"), rules);
	m_save->setObjectName(QStringLiteral("notification_rules_save"));
	m_save->setEnabled(false);
	auto *save_row = new QHBoxLayout;
	save_row->addStretch(1);
	save_row->addWidget(m_save);
	rv->addLayout(save_row);
	rv->addWidget(new QLabel(QStringLiteral("Your marks, as the rules they are:"), rules));
	m_marks = new QListWidget(rules);
	m_marks->setObjectName(QStringLiteral("notification_marks"));
	rv->addWidget(m_marks, 1);
	tabs->addTab(rules, QStringLiteral("&Rules"));

	m_error = new QLabel(this);
	m_error->setObjectName(QStringLiteral("notification_error"));
	m_error->setWordWrap(true);
	m_error->hide();
	box->addWidget(m_error);
	auto *bb = new QDialogButtonBox(QDialogButtonBox::Close, this);
	connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
	box->addWidget(bb);

	connect(m_search, &QLineEdit::textChanged, this, &notification_window::refresh);
	connect(m_list, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *now) {
		for (QPushButton *b : std::as_const(m_mark_buttons))
			b->setEnabled(now != nullptr);
	});
	connect(m_reach, &QComboBox::currentIndexChanged, this, [this](int i) {
		m_words->setEnabled(m_reach->itemData(i).toString() == QLatin1String("words"));
	});
	connect(m_rules, &QPlainTextEdit::textChanged, this, &notification_window::check_rules);
	connect(m_save, &QPushButton::clicked, this, &notification_window::save_rules);

	m_rules->setPlainText(m_store->rules_text);
	check_rules();               // an empty text sends no change, and the boxes want setting
	m_save->setEnabled(false);   // setPlainText counted as an edit
	refresh();
	resize(900, 600);
}

void notification_window::show_error(const QString &text) {
	m_error->setText(text);
	m_error->setVisible(!text.isEmpty());
}

void notification_window::refresh() {
	const QString keep_id = m_list->currentItem() ? m_list->currentItem()->data(column::when, Qt::UserRole).toString()
	                                              : QString();
	const notification_query q = notification_query::parse(m_search->text());
	m_search_problems->setText(q.problems.join(QLatin1Char('\n')));
	m_search_problems->setVisible(!q.problems.isEmpty());
	m_list->clear();
	const notification_filter &f = m_store->filter;
	const QList<notification_entry> &all = m_store->history.entries();
	QList<const notification_entry *> rows;
	for (const notification_entry &e : all)
		if (q.problems.isEmpty() && q.matches(e, f))
			rows << &e;
	std::sort(rows.begin(), rows.end(),
	          [](const notification_entry *a, const notification_entry *b) { return a->last() > b->last(); });
	QList<QTreeWidgetItem *> items;
	QTreeWidgetItem *current = nullptr;
	for (const notification_entry *e : std::as_const(rows)) {
		const notification_verdict v = f.judge(e->record);
		auto *item = new QTreeWidgetItem;
		item->setText(column::when, QDateTime::fromMSecsSinceEpoch(e->last()).toString(QStringLiteral("yyyy-MM-dd HH:mm")));
		item->setData(column::when, Qt::UserRole, e->id);
		item->setText(column::times, e->times.size() > 1 ? QString::number(e->times.size()) : QString());
		item->setText(column::verdict, verdict_word(v.act));
		item->setText(column::app, e->record.package);
		item->setText(column::what, summary_of(e->record));
		item->setToolTip(column::what, e->record.all_text());
		item->setText(column::why, v.reason);
		items << item;
		if (e->id == keep_id)
			current = item;
	}
	m_list->addTopLevelItems(items);
	if (current)
		m_list->setCurrentItem(current);
	m_count->setText(QStringLiteral("%1 of %2").arg(rows.size()).arg(all.size()));
	// **What an empty list means, and where the rows come from.** It opened
	// as a bare table, which said nothing to a new user about whose
	// notifications these are (2026-12-11, the walk). A search that matched
	// nothing is a different empty, and is said as one.
#ifdef Q_OS_ANDROID
	const QString none = QStringLiteral(
	  "No notifications kept yet.\n\nOnce Hydra has notification access, "
	  "what arrives is listed here, with what the rules did with it.");
#else
	const QString none = QStringLiteral(
	  "No notifications kept yet.\n\nThis lists a phone's notifications "
	  "and what the rules did with them. Hydra keeps them on the phone "
	  "itself; to read a phone's here, run\nadb shell dumpsys notification "
	  "--noredact | hydra --sort-notifications --keep");
#endif
	m_empty->set_text(all.isEmpty() ? none : QStringLiteral("Nothing matches the search."));
	m_marks->clear();
	m_marks->addItems(f.marks());
}

void notification_window::mark(const QString &what) {
	QTreeWidgetItem *item = m_list->currentItem();
	if (!item)
		return;
	const QString id = item->data(column::when, Qt::UserRole).toString();
	QString reach = m_reach->currentData().toString();
	if (reach == QLatin1String("words")) {
		reach = m_words->text().trimmed();
		if (reach.isEmpty()) {
			show_error(QStringLiteral("Say which words make it this type, or choose another reach."));
			return;
		}
	}
	// What another process wrote since the window loaded comes in first,
	// or saving would undo it (notification_store::lock).
	QString why;
	const std::unique_ptr<QLockFile> held = m_store->lock(&why);
	if (!held || !m_store->refresh(&why)) {
		show_error(QStringLiteral("Not marked: ") + why);
		return;
	}
	const notification_entry *e = m_store->history.find(id);
	if (!e) {
		show_error(QStringLiteral("Not marked: it has been forgotten since."));
		refresh();
		return;
	}
	notification_apply_mark(m_store->filter, e->record, what, reach);
	show_error(m_store->save_state(&why) ? QString() : why);
	refresh();
}

void notification_window::check_rules() {
	const notification_rules r = notification_rules::parse(m_rules->toPlainText());
	m_rule_problems->clear();
	m_rule_problems->addItems(r.problems);
	m_rule_problems->setVisible(!r.problems.isEmpty());
	m_save->setEnabled(m_rules->toPlainText() != m_store->rules_text);
	m_showing_alert = true;
	m_torch->setChecked(r.alert & notification_alert_torch);
	m_alarm->setChecked(r.alert & notification_alert_alarm);
	m_screen->setChecked(r.alert & notification_alert_screen);
	m_showing_alert = false;
}

// Replaces the `alert` line that counts, or adds one at the end: a file
// with none follows the default, and only a click pins it.
void notification_window::write_alert() {
	if (m_showing_alert)
		return;
	const int alert = (m_torch->isChecked() ? notification_alert_torch : 0)
	                | (m_alarm->isChecked() ? notification_alert_alarm : 0)
	                | (m_screen->isChecked() ? notification_alert_screen : 0);
	const QString line = QStringLiteral("alert ") + notification_alert_words(alert);
	QString text = m_rules->toPlainText();
	const int at = notification_rules::parse(text).alert_line;
	if (at > 0) {
		QStringList lines = text.split(QLatin1Char('\n'));
		lines[at - 1] = line;
		text = lines.join(QLatin1Char('\n'));
	} else {
		if (!text.isEmpty() && !text.endsWith(QLatin1Char('\n')))
			text += QLatin1Char('\n');
		text += line + QLatin1Char('\n');
	}
	m_rules->setPlainText(text);
}

void notification_window::save_rules() {
	QString why;
	const std::unique_ptr<QLockFile> held = m_store->lock(&why);
	if (!held || !m_store->refresh(&why) || !m_store->save_rules(m_rules->toPlainText(), &why)) {
		show_error(QStringLiteral("The rules were not saved: ") + why);
		return;
	}
	show_error(QString());
	m_save->setEnabled(false);
	refresh();
}
