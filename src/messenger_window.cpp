#include "messenger_window.h"

#include "message_store.h"
#include "messenger_app.h"

#include <QEvent>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QPushButton>
#include <QScrollBar>
#include <QSplitter>
#include <QVBoxLayout>

#include <utility>

namespace {

const int k_thread_role = Qt::UserRole + 1;

QString when_text(const site_time::stamp &s) {
	if (!s.valid())
		return QString();
	const QLocale here;
	const QDate today = QDate::currentDate();
	// A rough time from today ("3h") is still best said as a clock.
	if (s.how != site_time::precision::day && s.when.date() == today)
		return here.toString(s.when.time(), QLocale::ShortFormat);
	if (s.how == site_time::precision::minute)
		return here.toString(s.when, QLocale::ShortFormat);
	return here.toString(s.when.date(), QLocale::ShortFormat);
}

}  // namespace

messenger_window::messenger_window(site_app_host *host, messenger_app *app,
                                   message_store *store, QWidget *parent)
  : QWidget(parent, Qt::Window), m_host(host), m_app(app), m_store(store) {
	setWindowTitle(QStringLiteral("Messenger"));
	resize(900, 640);

	auto *outer = new QVBoxLayout(this);
	m_status = new QLabel(this);
	m_status->setWordWrap(true);
	outer->addWidget(m_status);

	auto *split = new QSplitter(this);
	m_threads = new QListWidget(split);
	m_threads->setAccessibleName(QStringLiteral("Conversations"));
	m_threads->setWordWrap(true);

	auto *right = new QWidget(split);
	auto *rv = new QVBoxLayout(right);
	rv->setContentsMargins(0, 0, 0, 0);
	auto *head = new QHBoxLayout;
	m_title = new QLabel(right);
	QFont bold = m_title->font();
	bold.setBold(true);
	m_title->setFont(bold);
	head->addWidget(m_title, 1);
	m_older = new QPushButton(QStringLiteral("Load &Older"), right);
	m_older->setToolTip(QStringLiteral("Read further back in this conversation"));
	m_open = new QPushButton(QStringLiteral("Open in a &Tab"), right);
	m_open->setToolTip(QStringLiteral("Reply, call or see photos on Messenger's own page"));
	head->addWidget(m_older);
	head->addWidget(m_open);
	rv->addLayout(head);
	m_lines = new QListWidget(right);
	m_lines->setAccessibleName(QStringLiteral("Messages"));
	m_lines->setWordWrap(true);
	m_lines->setSelectionMode(QAbstractItemView::NoSelection);
	m_lines->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
	rv->addWidget(m_lines, 1);
	auto *note = new QLabel(QStringLiteral("Read-only here: reply with Open in a Tab."), right);
	note->setEnabled(false);
	rv->addWidget(note);
	split->addWidget(m_threads);
	split->addWidget(right);
	split->setStretchFactor(1, 1);
	split->setSizes({ 280, 620 });
	outer->addWidget(split, 1);

	connect(m_threads, &QListWidget::currentItemChanged, this,
	        [this](QListWidgetItem *item) {
		if (item)
			choose(item->data(k_thread_role).toString());
	});
	connect(m_older, &QPushButton::clicked, this, [this] { m_host->command(QStringLiteral("older")); });
	connect(m_open, &QPushButton::clicked, this, [this] {
		const QUrl base = m_app->start_url();
		emit open_in_tab(m_thread.isEmpty() ? base
		                                    : base.resolved(QUrl(m_thread + QLatin1Char('/'))));
	});
	connect(m_store, &message_store::threads_changed, this, [this](const QString &site) {
		if (site == m_app->id()) {
			note_arrivals();
			refresh_threads();
		}
	});
	connect(m_store, &message_store::lines_changed, this,
	        [this](const QString &site, const QString &thread) {
		if (site == m_app->id() && thread == m_thread)
			refresh_lines();
	});
	connect(m_host, &site_app_host::state_changed, this, &messenger_window::show_state);
	connect(m_app, &messenger_app::prompt, this, [this](bool open, const QString &text) {
		m_prompt = open ? text : QString();
		show_state(m_host->current());
	});

	show_state(m_host->current());
	note_arrivals();   // the baseline, if the page has been read already
	refresh_threads();
	refresh_lines();
}

void messenger_window::set_let_wait(bool on, const site_app_host::away_plan &plan) {
	m_let_wait = on;
	m_away_plan = plan;
	apply_away();
}

// **In the background is not active.** A window behind another, minimised or
// on another desktop is one nobody is reading; coming back to it is
// activating it, and that brings the page back if it went.
void messenger_window::changeEvent(QEvent *e) {
	if (e->type() == QEvent::ActivationChange) {
		apply_away();
		if (isActiveWindow())
			emit seen();
	}
	QWidget::changeEvent(e);
}

void messenger_window::apply_away() {
	const bool away = m_let_wait && !isActiveWindow();
	m_host->set_away(away ? m_away_plan : site_app_host::away_plan{});
}

void messenger_window::note_arrivals() {
	QHash<QString, QString> now;
	QHash<QString, QString> names;
	for (const site_thread &t : m_store->threads(m_app->id()))
		if (t.unread) {
			now.insert(t.id, t.snippet);
			names.insert(t.id, t.title.isEmpty() ? t.id : t.title);
		}
	const bool primed = m_primed;
	const QHash<QString, QString> before = std::exchange(m_unread, now);
	// A list read from the disk, or by a page still loading, is what was
	// there before; the first read of a loaded page is the baseline.
	if (!primed) {
		m_primed = m_host->current() == site_app_host::state::reading;
		return;
	}
	if (!m_notify || isActiveWindow())
		return;
	for (auto it = now.cbegin(); it != now.cend(); ++it) {
		const auto was = before.constFind(it.key());
		if (was == before.cend() || was.value() != it.value())
			emit arrived(it.key(), names.value(it.key()));
	}
}

void messenger_window::show_thread(const QString &thread) {
	for (int i = 0; i < m_threads->count(); ++i)
		if (m_threads->item(i)->data(k_thread_role).toString() == thread) {
			m_threads->setCurrentRow(i);   // choose() through currentItemChanged
			return;
		}
	choose(thread);
}

void messenger_window::show_state(site_app_host::state s) {
	QString text;
	switch (s) {
		case site_app_host::state::stopped:   text = QStringLiteral("Not connected."); break;
		case site_app_host::state::loading:   text = QStringLiteral("Loading Messenger…"); break;
		case site_app_host::state::reading:   text = QString(); break;
		case site_app_host::state::needs_you:
			text = QStringLiteral("Messenger wants you to sign in or confirm something. "
			                      "Open it in a tab, then come back.");
			break;
		case site_app_host::state::failed:
			text = QStringLiteral("Messenger's page stopped working. Close this window and "
			                      "open it again.");
			break;
	}
	if (!m_prompt.isEmpty())
		text = QStringLiteral("Messenger is asking for something only you can answer "
		                      "(a PIN or a restore). Open it in a tab to answer.");
	m_status->setText(text);
	m_status->setVisible(!text.isEmpty());
}

void messenger_window::refresh_threads() {
	const QSignalBlocker quiet(m_threads);
	m_threads->clear();
	for (const site_thread &t : m_store->threads(m_app->id())) {
		const QString when = when_text(t.last);
		auto *item = new QListWidgetItem(
		  (t.title.isEmpty() ? t.id : t.title) +
		  (t.snippet.isEmpty() && when.isEmpty()
		       ? QString()
		       : QLatin1Char('\n') + t.snippet +
		             (when.isEmpty() ? QString() : QStringLiteral("  ") + when)),
		  m_threads);
		item->setData(k_thread_role, t.id);
		if (t.unread) {
			QFont f = item->font();
			f.setBold(true);
			item->setFont(f);
		}
		if (t.id == m_thread)
			m_threads->setCurrentItem(item);
	}
}

void messenger_window::choose(const QString &thread) {
	if (thread == m_thread)
		return;
	m_thread = thread;
	const site_thread t = m_store->thread(m_app->id(), thread);
	m_title->setText(t.title.isEmpty() ? thread : t.title);
	m_host->command(QStringLiteral("open"), QJsonObject{ { QStringLiteral("thread"), thread } });
	refresh_lines();
}

void messenger_window::refresh_lines() {
	const bool at_bottom = m_lines->verticalScrollBar() == nullptr ||
	                       m_lines->count() == 0 ||
	                       m_lines->verticalScrollBar()->value() ==
	                         m_lines->verticalScrollBar()->maximum();
	m_lines->clear();
	m_older->setEnabled(!m_thread.isEmpty());
	m_open->setEnabled(true);
	if (m_thread.isEmpty())
		return;
	const QLocale here;
	QDate day;
	const QColor mine = palette().color(QPalette::Highlight).lighter(170);
	for (const site_line &l : m_store->lines(m_app->id(), m_thread)) {
		// A day heading where the day changes, as the site's own breaks do.
		if (l.when.valid() && l.when.how != site_time::precision::rough &&
		    l.when.when.date() != day) {
			day = l.when.when.date();
			auto *h = new QListWidgetItem(here.toString(day, QLocale::LongFormat), m_lines);
			h->setTextAlignment(Qt::AlignHCenter);
			h->setFlags(Qt::NoItemFlags);
		}
		// A rough time is a line whose day break never shared a screenful
		// with it: its clock, from its own label, is right, and only its day
		// is unsure -- so the clock is shown and the line gets no heading.
		const QString time = l.when.how == site_time::precision::minute ||
		                             l.when.how == site_time::precision::rough
		                         ? here.toString(l.when.when.time(), QLocale::ShortFormat)
		                         : QString();
		const QString who = l.outgoing ? QString()
		                               : (l.sender.isEmpty() ? QString() : l.sender + QLatin1Char('\n'));
		auto *item = new QListWidgetItem(who + l.text + (time.isEmpty() ? QString()
		                                                             : QStringLiteral("\n") + time),
		                                 m_lines);
		item->setTextAlignment(l.outgoing ? Qt::AlignRight : Qt::AlignLeft);
		if (l.outgoing)
			item->setBackground(mine);
		item->setToolTip(l.when.valid() ? here.toString(l.when.when, QLocale::LongFormat)
		                                : QString());
	}
	if (at_bottom)
		m_lines->scrollToBottom();
}
