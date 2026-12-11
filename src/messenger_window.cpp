#include "messenger_window.h"

#include "message_store.h"
#include "messenger_app.h"
#include "messenger_cards.h"

#include <QEvent>
#include <QKeyEvent>
#include <QIcon>
#include <QPlainTextEdit>
#include <QPainter>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QTimer>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QJsonArray>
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
	m_threads->setItemDelegate(new messenger_cards::thread_delegate(m_threads));
	m_threads->setUniformItemSizes(true);
	m_threads->setMouseTracking(true);   // hover, for the delegate

	auto *right = new QWidget(split);
	auto *rv = new QVBoxLayout(right);
	rv->setContentsMargins(0, 0, 0, 0);
	auto *head = new QHBoxLayout;
	m_title = new QLabel(right);
	QFont bold = m_title->font();
	bold.setBold(true);
	if (bold.pointSizeF() > 0)
		bold.setPointSizeF(bold.pointSizeF() * 1.2);
	m_title->setFont(bold);
	head->setContentsMargins(6, 4, 6, 4);
	head->addWidget(m_title, 1);
	m_older = new QPushButton(QStringLiteral("Load &Older"), right);
	m_older->setFlat(true);
	m_older->setToolTip(QStringLiteral("Read further back in this conversation"));
	m_open = new QPushButton(QStringLiteral("Open in a &Tab"), right);
	m_open->setFlat(true);
	m_open->setToolTip(QStringLiteral("Reply, call or see photos on Messenger's own page"));
	head->addWidget(m_older);
	head->addWidget(m_open);
	rv->addLayout(head);
	m_lines = new QListWidget(right);
	m_lines->setAccessibleName(QStringLiteral("Messages"));
	m_lines->setItemDelegate(new messenger_cards::line_delegate(m_lines));
	m_lines->setSelectionMode(QAbstractItemView::NoSelection);
	m_lines->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
	m_lines->setFrameShape(QFrame::NoFrame);
	// Sizes depend on the width: laid out again when it changes.
	m_lines->setResizeMode(QListView::Adjust);
	m_lines->setIconSize(QSize(4 * k_photo_h, k_photo_h));
	rv->addWidget(m_lines, 1);
	m_note = new QLabel(QStringLiteral("Read-only here: reply with Open in a Tab."), right);
	m_note->setEnabled(false);
	rv->addWidget(m_note);

	// The reply box, there only when sending is turned on.
	m_compose = new QWidget(right);
	auto *cv = new QVBoxLayout(m_compose);
	cv->setContentsMargins(0, 0, 0, 0);
	auto *row = new QHBoxLayout;
	m_box = new QPlainTextEdit(m_compose);
	m_box->setAccessibleName(QStringLiteral("Reply"));
	m_box->setPlaceholderText(QStringLiteral("Write a reply — Enter sends, Shift+Enter starts a new line"));
	m_box->setTabChangesFocus(true);
	m_box->setFixedHeight(m_box->fontMetrics().lineSpacing() * 3 + 12);
	m_box->installEventFilter(this);
	m_send = new QPushButton(QStringLiteral("&Send"), m_compose);
	row->addWidget(m_box, 1);
	row->addWidget(m_send, 0, Qt::AlignBottom);
	cv->addLayout(row);
	m_send_status = new QLabel(m_compose);
	m_send_status->setWordWrap(true);
	m_send_status->hide();
	cv->addWidget(m_send_status);
	rv->addWidget(m_compose);
	m_compose->hide();
	m_out_wait = new QTimer(this);
	m_out_wait->setSingleShot(true);
	m_out_wait->setInterval(k_send_wait_ms);
	connect(m_out_wait, &QTimer::timeout, this, [this] {
		sending_done(QStringLiteral("Messenger has not shown it yet. Look in a tab before "
		                            "sending it again: it may have gone."), false);
	});
	connect(m_send, &QPushButton::clicked, this, &messenger_window::send_now);
	connect(m_app, &messenger_app::sent, this, &messenger_window::sending_answered);
	connect(m_app, &messenger_app::writable_changed, this, [this](const QString &thread, bool) {
		if (thread == m_thread)
			set_sending(m_sending);
	});
	connect(m_app, &messenger_app::photo, this, [this](const QString &thread, const QString &) {
		if (thread == m_thread)
			refresh_lines();
	});
	split->addWidget(m_threads);
	split->addWidget(right);
	split->setStretchFactor(1, 1);
	split->setSizes({ 280, 620 });
	outer->addWidget(split, 1);

	// **A conversation opens only when the person picks it** (holder,
	// 2026-12-03: unread messages are unread for a reason). Opening one on
	// Messenger's page marks what is in it seen. A list view sets its first
	// row current by itself when it gains focus other than by the mouse, so
	// "current changed" alone opened the newest conversation, unread or not,
	// the moment the window came up. Now: a click, Enter, or moving on from a
	// conversation already chosen.
	connect(m_threads, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) {
		choose(item->data(k_thread_role).toString());
	});
	connect(m_threads, &QListWidget::itemActivated, this, [this](QListWidgetItem *item) {
		choose(item->data(k_thread_role).toString());
	});
	connect(m_threads, &QListWidget::currentItemChanged, this,
	        [this](QListWidgetItem *item, QListWidgetItem *previous) {
		if (item && previous && !m_thread.isEmpty() && m_threads->hasFocus())
			choose(item->data(k_thread_role).toString());
	});
	// Left in the background a while, the page goes back to the list, so
	// nothing that arrives in the open conversation is marked seen while
	// nobody looks; looked at again, the conversation is opened again.
	m_leave = new QTimer(this);
	m_leave->setSingleShot(true);
	m_leave->setInterval(k_leave_ms);
	connect(m_leave, &QTimer::timeout, this, [this] {
		if (isActiveWindow() || m_thread.isEmpty())
			return;
		m_left = true;
		m_host->command(QStringLiteral("list"));
	});
	connect(m_older, &QPushButton::clicked, this, [this] { m_host->command(QStringLiteral("older")); });
	connect(m_open, &QPushButton::clicked, this, [this] {
		emit open_in_tab(m_thread.isEmpty() ? m_app->start_url() : m_app->address(m_thread));
	});
	connect(m_store, &message_store::threads_changed, this, [this](const QString &site) {
		if (site == m_app->id())
			refresh_threads();
	});
	connect(m_store, &message_store::lines_changed, this,
	        [this](const QString &site, const QString &thread) {
		if (site == m_app->id() && thread == m_thread)
			refresh_lines();
		if (site == m_app->id() && thread == m_out.thread)
			check_delivered();
	});
	connect(m_host, &site_app_host::state_changed, this, &messenger_window::show_state);
	connect(m_app, &messenger_app::prompt, this, [this](bool open, const QString &text) {
		m_prompt = open ? text : QString();
		show_state(m_host->current());
	});

	show_state(m_host->current());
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
		if (isActiveWindow()) {
			emit seen();
			m_host->retry();
		}
	}
	QWidget::changeEvent(e);
}

void messenger_window::apply_away() {
	const bool away = m_let_wait && !isActiveWindow();
	m_host->set_away(away ? m_away_plan : site_app_host::away_plan{});
	if (isActiveWindow()) {
		m_leave->stop();
		if (m_left && !m_thread.isEmpty())
			m_host->command(QStringLiteral("open"),
			                QJsonObject{ { QStringLiteral("thread"), m_thread },
			                             { QStringLiteral("e2ee"), m_app->encrypted(m_thread) } });
		m_left = false;
	} else if (!m_thread.isEmpty() && !m_left) {
		m_leave->start();
	}
}

void messenger_window::set_leave_after(int ms) {
	m_leave->setInterval(qMax(0, ms));
}

// **A conversation the page offers no box for takes no reply from here**
// (#site-app-send): the account's conversation with itself, measured
// 2026-12-04, shows a notice and a Continue button instead. The window says
// so rather than taking text it would only answer "no message box" to; what
// the page asks is for the person to answer, in a tab.
static const QString k_no_box = QStringLiteral(
  "Messenger takes no reply in this conversation from here. Open in a Tab shows what it asks.");

void messenger_window::set_sending(bool on) {
	m_sending = on;
	m_compose->setVisible(on);
	m_note->setVisible(!on);
	const bool writable = m_thread.isEmpty() || m_app->writable(m_thread);
	m_box->setEnabled(on && !m_thread.isEmpty() && m_out.nonce.isEmpty() && writable);
	m_send->setEnabled(m_box->isEnabled());
	if (!writable && m_out.nonce.isEmpty()) {
		m_send_status->setText(k_no_box);
		m_send_status->show();
	} else if (m_send_status->text() == k_no_box) {
		m_send_status->clear();
		m_send_status->hide();
	}
}

bool messenger_window::eventFilter(QObject *watched, QEvent *e) {
	if (watched == m_box && e->type() == QEvent::KeyPress) {
		auto *k = static_cast<QKeyEvent *>(e);
		if ((k->key() == Qt::Key_Return || k->key() == Qt::Key_Enter) &&
		    !(k->modifiers() & Qt::ShiftModifier)) {
			send_now();
			return true;
		}
	}
	return QWidget::eventFilter(watched, e);
}

void messenger_window::send_now() {
	const QString text = m_box->toPlainText().trimmed();
	// Nothing while one is on its way, and nothing at all with sending off:
	// the gate is checked here as well as by the box being hidden.
	if (!m_sending || m_thread.isEmpty() || text.isEmpty() || !m_out.nonce.isEmpty())
		return;
	if (text.size() > k_send_max) {
		m_send_status->setText(QStringLiteral("Too long to send from here (%1 characters); "
		                                      "Messenger's own page takes longer messages.")
		                         .arg(text.size()));
		m_send_status->show();
		return;
	}
	m_out = { QString::number(QRandomGenerator::global()->generate64(), 36), m_thread, text,
	          QDateTime::currentDateTime(), QDateTime(), false };
	m_box->setEnabled(false);
	m_send->setEnabled(false);
	m_send_status->setText(QStringLiteral("Sending…"));
	m_send_status->show();
	m_out_wait->start();
	m_host->command(QStringLiteral("send"),
	                QJsonObject{ { QStringLiteral("thread"), m_out.thread },
	                             { QStringLiteral("text"), m_out.text },
	                             { QStringLiteral("nonce"), m_out.nonce } });
}

void messenger_window::sending_answered(const QString &nonce, bool ok, const QString &why) {
	if (nonce.isEmpty() || nonce != m_out.nonce)
		return;
	if (!ok) {
		// Not sent: the page said so before pressing anything, so the text
		// stays to try again.
		sending_done(QStringLiteral("Not sent: %1.").arg(why), false);
		return;
	}
	m_out.pressed = true;
	check_delivered();
}

// **Sent is the line in the log**, outgoing, with the text, read after the
// press -- not the press itself, which a page can swallow.
void messenger_window::check_delivered() {
	if (m_out.nonce.isEmpty() || !m_out.pressed)
		return;
	// Compared with every space taken out: a line break comes back from the
	// log as a space, or as nothing, depending on how the page draws it.
	auto bare = [](QString t) { return t.remove(QRegularExpression(QStringLiteral("\\s+"))); };
	const QString want = bare(m_out.text);
	for (const site_line &l : m_store->lines(m_app->id(), m_out.thread))
		if (l.outgoing && l.first_seen >= m_out.asked.addSecs(-1) && bare(l.text) == want) {
			// **The line can be there and not have gone** (2026-12-04, the
			// first live send): Messenger drew it with "Couldn't send"
			// under it. The text stays in the box; trying again is the
			// person's, in a tab, where the page offers its own retry.
			if (l.extra.value(QLatin1String("failed")).toBool()) {
				sending_done(QStringLiteral("Messenger couldn't send it (it says so under the "
				                            "message). Open in a Tab to try again there."),
				             false);
				return;
			}
			// Drawn is not gone: it has to stand a while unrefused.
			const QDateTime now = QDateTime::currentDateTime();
			// **A precise timer, and an early look sets another for the
			// rest.** The default single shot is coarse and may fire up to
			// 5% early; the look then found the line not yet settled, fell
			// back to the twenty-second wait, and a reply that had gone
			// said "Messenger has not shown it yet" -- try_site_app's reply
			// checks failed in some runs from it (2026-12-11).
			const QString nonce = m_out.nonce;
			const auto look_again = [this, nonce](qint64 in_ms) {
				QTimer::singleShot(int(qMax<qint64>(1, in_ms)), Qt::PreciseTimer, this, [this, nonce] {
					if (m_out.nonce != nonce)
						return;
					check_delivered();
					// Gone from the log meanwhile: the long wait again.
					if (m_out.nonce == nonce)
						m_out_wait->start();
				});
			};
			if (!m_out.seen.isValid()) {
				m_out.seen = now;
				m_out_wait->stop();
				look_again(k_settle_ms);
				return;
			}
			const qint64 waited = m_out.seen.msecsTo(now);
			if (waited >= k_settle_ms - 50)
				sending_done(QStringLiteral("Sent."), true);
			else
				look_again(k_settle_ms - waited);
			return;
		}
}

void messenger_window::sending_done(const QString &status, bool clear) {
	m_out_wait->stop();
	m_out = {};
	if (clear)
		m_box->clear();
	m_send_status->setText(status);
	m_send_status->show();
	set_sending(m_sending);
}

void messenger_window::show_thread(const QString &thread) {
	{
		const QSignalBlocker quiet(m_threads);
		for (int i = 0; i < m_threads->count(); ++i)
			if (m_threads->item(i)->data(k_thread_role).toString() == thread)
				m_threads->setCurrentRow(i);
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
			                      "Open it in a tab, then come back: this window tries "
			                      "again when you do.");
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
		item->setData(messenger_cards::title_role, t.title.isEmpty() ? t.id : t.title);
		item->setData(messenger_cards::snippet_role, t.snippet);
		item->setData(messenger_cards::when_role, when);
		item->setData(messenger_cards::unread_role, t.unread);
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
	m_host->command(QStringLiteral("open"),
	                QJsonObject{ { QStringLiteral("thread"), thread },
	                             { QStringLiteral("e2ee"), m_app->encrypted(thread) } });
	m_left = false;
	refresh_lines();
	// Chosen while the window is not the active one (a suite, a
	// notification's click before activation): the wait starts now.
	apply_away();
}

void messenger_window::refresh_lines() {
	const bool at_bottom = m_lines->verticalScrollBar() == nullptr ||
	                       m_lines->count() == 0 ||
	                       m_lines->verticalScrollBar()->value() ==
	                         m_lines->verticalScrollBar()->maximum();
	m_lines->clear();
	m_older->setEnabled(!m_thread.isEmpty());
	set_sending(m_sending);
	m_open->setEnabled(true);
	if (m_thread.isEmpty())
		return;
	using namespace messenger_cards;
	const QLocale here;
	QDate day;
	// The last message drawn, so a run of one sender's lines shows the name
	// once and closes with a wider gap (#messenger-design).
	QListWidgetItem *last = nullptr;
	QString last_who;
	bool last_own = false;
	const auto close_run = [&] {
		if (last)
			last->setData(run_end_role, true);
		last = nullptr;
	};
	for (const site_line &l : m_store->lines(m_app->id(), m_thread)) {
		// A day label where the day changes, as the site's own breaks are.
		if (l.when.valid() && l.when.how != site_time::precision::rough &&
		    l.when.when.date() != day) {
			day = l.when.when.date();
			close_run();
			auto *h = new QListWidgetItem(here.toString(day, QLocale::LongFormat), m_lines);
			h->setData(day_role, true);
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
		const bool failed = l.extra.value(QLatin1String("failed")).toBool();
		const QString failed_text = failed ? QStringLiteral("\n(Messenger couldn't send this)") : QString();
		// Earlier wording kept when the message was unsent or edited
		// (#site-app-unsent): shown under it, oldest first.
		QString earlier;
		QStringList earlier_lines;
		for (const QJsonValue &pv : l.extra.value(QLatin1String("prior")).toArray()) {
			const QString was = pv.toObject().value(QLatin1String("text")).toString();
			if (!was.isEmpty()) {
				earlier += QStringLiteral("\n— earlier: ") + was;
				earlier_lines << QStringLiteral("earlier: ") + was;
			}
		}
		// The whole line as text, for a screen reader and the drivers.
		auto *item = new QListWidgetItem(who + l.text + failed_text + earlier +
		                                   (time.isEmpty() ? QString() : QStringLiteral("\n") + time),
		                                 m_lines);
		const bool starts = !last || last_own != l.outgoing || last_who != l.sender;
		if (starts)
			close_run();
		item->setData(run_start_role, starts);
		item->setData(sender_role, l.sender);
		item->setData(text_role, l.text);
		item->setData(time_role, time);
		item->setData(outgoing_role, l.outgoing);
		item->setData(failed_role, failed);
		item->setData(earlier_role, earlier_lines.join(QLatin1Char('\n')));
		last = item;
		last_who = l.sender;
		last_own = l.outgoing;
		// A message's photos, as the page decrypted them (#messenger-photos):
		// drawn side by side in its bubble.
		const QList<QImage> pics = m_app->photos(m_thread, l.id);
		QList<QImage> shown;
		for (const QImage &p : pics)
			if (!p.isNull())
				shown << p.scaledToHeight(qMin(p.height(), k_photo_h), Qt::SmoothTransformation);
		if (!shown.isEmpty()) {
			int w = 0;
			for (const QImage &p : shown)
				w += p.width() + 4;
			QPixmap strip(w - 4, k_photo_h);
			strip.fill(Qt::transparent);
			QPainter paint(&strip);
			int x = 0;
			for (const QImage &p : shown) {
				paint.drawImage(x, 0, p);
				x += p.width() + 4;
			}
			paint.end();
			item->setIcon(QIcon(strip));
			item->setData(photos_role, strip);
			if (l.text.trimmed().isEmpty())
				item->setText(item->text().isEmpty() ? QStringLiteral("[photo]")
				                                     : who + QStringLiteral("[photo]") +
				                                         (time.isEmpty() ? QString() : QStringLiteral("\n") + time));
		}
		item->setToolTip(l.when.valid() ? here.toString(l.when.when, QLocale::LongFormat)
		                                : QString());
	}
	close_run();
	if (at_bottom)
		m_lines->scrollToBottom();
}
