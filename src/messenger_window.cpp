#include "messenger_window.h"

#include "qtkit/qtkit_finger.h"
#include "message_store.h"
#include "messenger_app.h"
#include "messenger_cards.h"
#include "messenger_lines.h"
#include "site_pictures.h"
#include "web_view_backend.h"

#include <QDialog>
#include <QDir>
#include <QMenu>
#include <QCursor>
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
#include <QShortcut>
#include <QCoreApplication>
#include <QSplitter>
#include <QStandardPaths>
#include <QVBoxLayout>

#include <functional>
#include <utility>

namespace {

const int k_thread_role = Qt::UserRole + 1;

// Run in the page's own world: the capture's world has its own `document`
// properties, and Facebook's script reads the page's. %1 the conversation,
// %2 how long the page says it is seen.
const char k_seen_source[] = R"JS((function () {
  if (location.pathname.indexOf('/t/%1') < 0) return 'not open';
  var d = document, had_focus = d.hasFocus;
  try { Object.defineProperty(d, 'visibilityState', { configurable: true, get: function () { return 'visible'; } }); } catch (e) {}
  try { Object.defineProperty(d, 'hidden', { configurable: true, get: function () { return false; } }); } catch (e) {}
  d.hasFocus = function () { return true; };
  d.dispatchEvent(new Event('visibilitychange'));
  window.dispatchEvent(new FocusEvent('focus'));
  var log = d.querySelector('[role="log"]');
  (log || d.body).dispatchEvent(new MouseEvent('mousemove', { bubbles: true }));
  setTimeout(function () {
    try { delete d.visibilityState; delete d.hidden; } catch (e) {}
    d.hasFocus = had_focus;
    d.dispatchEvent(new Event('visibilitychange'));
    window.dispatchEvent(new FocusEvent('blur'));
  }, %2);
  return 'seen';
})())JS";

QString when_text(const site_time::stamp &s) {
	return site_time::shown(s);
}

}  // namespace

namespace {

// **A message's photos, large** (holder, 2026-12-15: "we can't click on
// photos to see full size"): one at a time, fitted to the window, Left and
// Right or the buttons for the others, Escape to close.
class photo_view : public QWidget {
public:
	explicit photo_view(QWidget *parent) : QWidget(parent) {
		setMinimumSize(200, 150);
		setAutoFillBackground(true);
		QPalette pal = palette();
		pal.setColor(QPalette::Window, Qt::black);
		setPalette(pal);
	}
	void show_image(const QImage &image) {
		m_image = image;
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override {
		if (m_image.isNull())
			return;
		QPainter p(this);
		p.setRenderHint(QPainter::SmoothPixmapTransform);
		const QSize fit = m_image.size().scaled(size(), Qt::KeepAspectRatio);
		const QRect at(QPoint((width() - fit.width()) / 2, (height() - fit.height()) / 2), fit);
		p.drawImage(at, m_image);
	}

private:
	QImage m_image;
};

void show_photos(QWidget *parent, const QList<QImage> &pictures, const QString &title) {
	if (pictures.isEmpty())
		return;
	QDialog dlg(parent);
	dlg.setWindowTitle(title);
	auto *box = new QVBoxLayout(&dlg);
	auto *view = new photo_view(&dlg);
	box->addWidget(view, 1);
	auto *row = new QHBoxLayout;
	auto *back = new QPushButton(QCoreApplication::translate("messenger_window", "\u2190 &Previous"), &dlg);
	auto *where = new QLabel(&dlg);
	auto *next = new QPushButton(QCoreApplication::translate("messenger_window", "&Next \u2192"), &dlg);
	row->addWidget(back);
	row->addStretch(1);
	row->addWidget(where);
	row->addStretch(1);
	row->addWidget(next);
	box->addLayout(row);
	int at = 0;
	const auto show_at = [&](int i) {
		at = (i + int(pictures.size())) % int(pictures.size());
		view->show_image(pictures.at(at));
		where->setText(QCoreApplication::translate("messenger_window", "%1 of %2  (%3 \u00d7 %4)")
		                 .arg(at + 1).arg(pictures.size())
		                 .arg(pictures.at(at).width()).arg(pictures.at(at).height()));
	};
	QObject::connect(back, &QPushButton::clicked, &dlg, [&] { show_at(at - 1); });
	QObject::connect(next, &QPushButton::clicked, &dlg, [&] { show_at(at + 1); });
	back->setEnabled(pictures.size() > 1);
	next->setEnabled(pictures.size() > 1);
	auto *left = new QShortcut(QKeySequence(Qt::Key_Left), &dlg);
	auto *right = new QShortcut(QKeySequence(Qt::Key_Right), &dlg);
	QObject::connect(left, &QShortcut::activated, &dlg, [&] { show_at(at - 1); });
	QObject::connect(right, &QShortcut::activated, &dlg, [&] { show_at(at + 1); });
	show_at(0);
	const QSize room = parent ? parent->window()->size() : QSize(1000, 750);
	dlg.resize(room.width() * 9 / 10, room.height() * 9 / 10);
	dlg.exec();
}

}  // namespace

messenger_window::messenger_window(site_app_host *host, messenger_app *app,
                                   message_store *store, QWidget *parent)
  : QWidget(parent, Qt::Window), m_host(host), m_app(app), m_store(store) {
	setWindowTitle(QStringLiteral("Messenger"));
	resize(900, 640);

	m_pictures = new site_pictures(site_pictures::disk_dir(), this);
	// Hydra asks only the site's image servers; a picture on the site's own
	// host needs the page's session, and the page sends it (picture).
	m_pictures->set_fetchable([](const QUrl &url) {
		const QString host = url.host().toLower();
		return host == QLatin1String("fbcdn.net") || host.endsWith(QLatin1String(".fbcdn.net"));
	});
	connect(m_app, &messenger_app::picture, m_pictures, &site_pictures::put);
	// **What is kept is not fetched again** (holder, 2026-12-13): told to the
	// page each time it starts reading, and a message's photos kept the same
	// way, by a name of their own, so they show before the page is back.
	const auto tell_kept = [this] {
		QJsonArray urls;
		for (const QString &u : m_pictures->kept_fresh(4000))
			if (!u.startsWith(QLatin1String("hydra-photo:")))
				urls.append(u);
		m_host->command(QStringLiteral("have"), QJsonObject{ { QStringLiteral("urls"), urls } });
	};
	connect(m_app, &messenger_app::page_started, this, tell_kept);
	// A reloaded capture forgets what it was recording; said again.
	connect(m_app, &messenger_app::page_started, this, [this] {
		if (!m_structure_thread.isEmpty())
			say_structure();
		say_photos();
	});
	// A page already running when the window opens has said hello before.
	if (m_host->current() == site_app_host::state::reading)
		QTimer::singleShot(0, this, tell_kept);
	connect(m_app, &messenger_app::looks_changed, this, [this](const QString &thread) {
		if (thread == m_thread)
			show_head();
	});
	auto *outer = new QVBoxLayout(this);
	m_status = new QLabel(this);
	m_status->setWordWrap(true);
	auto *status_row = new QHBoxLayout;
	status_row->addWidget(m_status, 1);
	auto *push = new QPushButton(tr("Facebook &Push..."), this);
	push->setObjectName(QStringLiteral("messenger_push"));
	push->setFlat(true);
	push->setToolTip(tr("Hear of a message the moment it is sent, with no Facebook page open: turns on "
	                    "Hydra's push service, lets facebook.com show notifications, and opens Facebook's "
	                    "notification settings, where its own push for this browser is switched on"));
	connect(push, &QPushButton::clicked, this, &messenger_window::turn_on_push);
	status_row->addWidget(push);
	outer->addLayout(status_row);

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
	// A group is named by its members, and a name like markup stays words.
	m_title->setTextFormat(Qt::PlainText);
	QFont bold = m_title->font();
	bold.setBold(true);
	if (bold.pointSizeF() > 0)
		bold.setPointSizeF(bold.pointSizeF() * 1.2);
	m_title->setFont(bold);
	head->setContentsMargins(6, 4, 6, 4);
	// The conversation's picture, its name and whether they are active, as
	// the app's own header (holder, 2026-12-12).
	m_face = new QLabel(right);
	m_face->setFixedSize(k_face_h, k_face_h);
	head->addWidget(m_face);
	auto *names = new QVBoxLayout;
	names->setSpacing(0);
	names->addWidget(m_title);
	m_presence = new QLabel(right);
	m_presence->setEnabled(false);
	m_presence->hide();
	names->addWidget(m_presence);
	head->addLayout(names, 1);
	// **Seen only when the person says so** (holder, 2026-12-14: "I do
	// not want you to mark them seen, instead put a button 'Mark as seen'
	// at the top of that chat"). Shown while the open conversation is
	// unread on Facebook (#messenger-mark-seen).
	m_mark_seen = new QPushButton(QStringLiteral("Mark as &Seen"), right);
	m_mark_seen->setToolTip(QStringLiteral("Tell Facebook you have seen this conversation; "
	                                       "reading it here does not"));
	m_mark_seen->hide();
	head->addWidget(m_mark_seen);
	m_open = new QPushButton(QStringLiteral("Open in a &Tab"), right);
	m_open->setFlat(true);
	m_open->setToolTip(QStringLiteral("Reply, call or see photos on Messenger's own page"));
	head->addWidget(m_open);
	rv->addLayout(head);
	m_lines = new QListView(right);
	m_model = new messenger_lines(m_lines);
	m_model->set_art([this](const QUrl &url) { return m_pictures->get(url); });
	m_model->set_faces([this](const QString &sender) {
		const QUrl at = m_faces.value(sender);
		return at.isEmpty() ? QImage() : m_pictures->get(at);
	});
	m_lines->setModel(m_model);
	m_lines->setUniformItemSizes(false);
	m_lines->viewport()->installEventFilter(this);
	m_lines->setAccessibleName(QStringLiteral("Messages"));
	m_lines->setItemDelegate(new messenger_cards::line_delegate(m_lines));
	m_lines->setSelectionMode(QAbstractItemView::NoSelection);
	m_lines->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
	m_lines->setFrameShape(QFrame::NoFrame);
	// Sizes depend on the width: laid out again when it changes.
	m_lines->setResizeMode(QListView::Adjust);
	// **A message's links open** (holder, 2026-12-14): a click on a line
	// with one link opens it, with several a menu of them; the same menu
	// on the context click. **And its photos and videos** (holder,
	// 2026-12-15: "we can't click on photos to see full size, nor on videos
	// to watch them"): a line with photos opens them large, a video plays
	// in a tab; where a line has more than one of these, a menu.
	m_lines->setContextMenuPolicy(Qt::CustomContextMenu);
	qtkit_menu_on_hold(m_lines->viewport());   // a touchscreen's right click
	const auto line_menu = [this](const QModelIndex &index, const QPoint &at, bool one_opens) {
		if (!index.isValid())
			return;
		QList<QPair<QString, std::function<void()>>> acts;
		const QDir dir(m_app->photo_folder());
		const QStringList photo_files = index.data(messenger_cards::photo_files_role).toStringList();
		const QString key = index.data(messenger_cards::line_key_role).toString();
		const bool shows_photos = !index.data(messenger_cards::photos_role).isNull();
		if (!photo_files.isEmpty() || shows_photos) {
			const QString thread = m_thread;
			acts << qMakePair(tr("View photos"), std::function<void()>([this, dir, photo_files, thread, key] {
				QList<QImage> pictures;
				for (const QString &f : photo_files) {
					const QImage image(dir.filePath(f));
					if (!image.isNull())
						pictures << image;
				}
				if (pictures.isEmpty())
					pictures = m_app->photos(thread, key);
				qInfo("messenger: showing %lld photo(s) of a line of %s (%lld on disk)",
				      qint64(pictures.size()), qPrintable(thread), qint64(photo_files.size()));
				show_photos(this, pictures, tr("Photos"));
			}));
		}
		const QStringList videos = index.data(messenger_cards::video_files_role).toStringList();
		for (int i = 0; i < videos.size(); ++i) {
			const QUrl file = QUrl::fromLocalFile(dir.filePath(videos.at(i)));
			acts << qMakePair(videos.size() == 1 ? tr("Play the video") : tr("Play video %1").arg(i + 1),
			                  std::function<void()>([this, file] {
				                  qInfo("messenger: playing a kept video, %s", qPrintable(file.fileName()));
				                  emit open_link(file);
			                  }));
		}
		QList<QUrl> links = messenger_cards::links_in(index.data(messenger_cards::text_role).toString());
		for (const QString &held : index.data(messenger_cards::links_role).toStringList())
			if (!links.contains(QUrl(held)))
				links << QUrl(held);
		for (const QUrl &u : std::as_const(links)) {
			QString shown = u.toDisplayString();
			if (shown.size() > 80)
				shown = shown.left(77) + QStringLiteral("…");
			acts << qMakePair(messenger_cards::facebook_video(u) ? tr("Watch %1").arg(shown) : tr("Open %1").arg(shown),
			                  std::function<void()>([this, u] { emit open_link(u); }));
		}
		if (acts.isEmpty())
			return;
		if (one_opens && acts.size() == 1) {
			acts.first().second();
			return;
		}
		QMenu menu(this);
		for (const auto &a : std::as_const(acts)) {
			QAction *act = menu.addAction(a.first);
			const std::function<void()> run = a.second;
			connect(act, &QAction::triggered, this, [run] { run(); });
		}
		menu.exec(at);
	};
	connect(m_lines, &QListView::clicked, this, [line_menu](const QModelIndex &index) {
		line_menu(index, QCursor::pos(), true);
	});
	connect(m_lines, &QWidget::customContextMenuRequested, this, [this, line_menu](const QPoint &pos) {
		line_menu(m_lines->indexAt(pos), m_lines->viewport()->mapToGlobal(pos), false);
	});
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
	connect(m_app, &messenger_app::photo, this, [this](const QString &thread, const QString &line) {
		const QList<QImage> pics = m_app->photos(thread, line);
		for (int i = 0; i < pics.size(); ++i)
			m_pictures->put(photo_key(thread, line, i), pics.at(i));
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
	// **Older lines come by scrolling up, not by a button** (holder,
	// 2026-12-12; #messenger-history): near the top, the page is asked for
	// more, again each time they arrive while the person is still there,
	// waiting longer after each ask that brought nothing (below). Back at the
	// bottom, the page is sent to its newest.
	m_older_wait = new QTimer(this);
	m_older_wait->setSingleShot(true);
	m_older_wait->setInterval(k_older_wait_ms);
	connect(m_older_wait, &QTimer::timeout, this, [this] {
		// **Nothing yet is not the start** (holder, 2026-12-13: "cannot
		// scroll back all the way"). Three asks unanswered in 2.5 s each used
		// to end a conversation's history for good, and a slow page answers
		// later than that. Now an ask that brought nothing only waits longer
		// before the next -- 4, 8, 16 seconds -- while the person stays at
		// the top, and anything arriving starts the waits over.
		const int came = m_model->rowCount() - m_older_rows;
		if (came <= 0)
			m_older_misses = qMin(m_older_misses + 1, k_older_misses);
		else
			m_older_misses = 0;
		m_older_wait->setInterval(k_older_wait_ms << m_older_misses);
		qInfo("messenger: older lines of %s: %d came in %d s; %s; %s",
		      qPrintable(m_thread), came, int(m_older_wait->interval() / 1000),
		      qPrintable(m_app->kept_summary(m_thread)),
		      near_top() ? "still at the top, asking again" : "no longer at the top");
		if (near_top())
			want_older();
		else if (m_lines->verticalScrollBar()->value() == m_lines->verticalScrollBar()->maximum())
			back_to_newest();
	});
	connect(m_lines->verticalScrollBar(), &QScrollBar::valueChanged, this, [this] {
		if (near_top())
			want_older();
		else if (m_lines->verticalScrollBar()->value() == m_lines->verticalScrollBar()->maximum())
			back_to_newest();
	});
	connect(m_open, &QPushButton::clicked, this, [this] {
		emit open_in_tab(m_thread.isEmpty() ? m_app->start_url() : m_app->address(m_thread));
	});
	// A picture arrived: the list's rows carry theirs as data, so are made
	// again; the lines ask for theirs when drawn.
	connect(m_pictures, &site_pictures::arrived, this, [this](const QUrl &url) {
		refresh_threads();
		m_lines->viewport()->update();
		if (url == m_app->looks_of(m_thread).background)
			show_background();
	});
	connect(m_store, &message_store::threads_changed, this, [this](const QString &site) {
		if (site == m_app->id()) {
			refresh_threads();
			show_mark_seen();
		}
	});
	connect(m_mark_seen, &QPushButton::clicked, this, &messenger_window::mark_seen);
	m_mark_wait = new QTimer(this);
	m_mark_wait->setSingleShot(true);
	m_mark_wait->setInterval(k_mark_wait_ms);
	connect(m_mark_wait, &QTimer::timeout, this, [this] {
		// Still unread on the list: Facebook did not take it from a page
		// nobody sees. Its own page in a tab, looked at, does.
		if (!m_store->thread(m_app->id(), m_marking).unread)
			return;
		qInfo("messenger: %s still unread after Mark as Seen", qPrintable(m_marking));
		if (m_marking == m_thread) {
			m_mark_seen->setEnabled(true);
			m_mark_seen->setText(QStringLiteral("Not taken: mark it in a &Tab"));
		}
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
	// The background is drawn to the conversation's size.
	if (m_lines && watched == m_lines->viewport() && e->type() == QEvent::Resize &&
	    !m_app->looks_of(m_thread).background.isEmpty())
		QTimer::singleShot(0, this, &messenger_window::show_background);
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
	// A person's picture by their name, from their conversation with the
	// person reading: what a group's lines are drawn beside too.
	m_faces.clear();
	for (const site_thread &t : m_store->threads(m_app->id()))
		if (!t.picture.isEmpty() && !t.title.isEmpty())
			m_faces.insert(t.title, QUrl(t.picture));
	show_head();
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
		item->setData(messenger_cards::active_role, t.active);
		if (!t.picture.isEmpty()) {
			const QImage pic = m_pictures->get(QUrl(t.picture));
			if (!pic.isNull())
				item->setData(messenger_cards::picture_role, pic);
		}
		if (t.id == m_thread)
			m_threads->setCurrentItem(item);
	}
}

void messenger_window::record_structure_next() {
	m_structure_armed = true;
}

void messenger_window::show_mark_seen() {
	const bool unread = !m_thread.isEmpty() && m_store->thread(m_app->id(), m_thread).unread;
	m_mark_seen->setVisible(unread);
	if (!unread || m_marking != m_thread) {
		m_mark_seen->setEnabled(true);
		m_mark_seen->setText(QStringLiteral("Mark as &Seen"));
		if (!unread && m_marking == m_thread && !m_marking.isEmpty()) {
			qInfo("messenger: %s marked seen", qPrintable(m_marking));
			m_marking.clear();
		}
	}
}

// The page is told, in its own world, that it is seen and in front: what
// Facebook waits for before it marks a conversation seen, and what a page
// nobody looks at never says. Only for the conversation open on it, and
// only for a few seconds, so what arrives later is not marked by it.
void messenger_window::mark_seen() {
	if (m_thread.isEmpty())
		return;
	// The second press, after Facebook did not take the first: the
	// conversation's own page, which marks it as any browser does.
	if (m_marking == m_thread && !m_mark_wait->isActive() &&
	    m_store->thread(m_app->id(), m_thread).unread) {
		emit open_in_tab(m_app->address(m_thread));
		return;
	}
	web_view_backend *v = m_host->view();
	if (!v)
		return;
	m_marking = m_thread;
	m_mark_seen->setEnabled(false);
	m_mark_seen->setText(QStringLiteral("Marking…"));
	qInfo("messenger: marking %s seen", qPrintable(m_thread));
	const QString thread = m_thread;
	v->run_page_probe(QString::fromUtf8(k_seen_source).arg(m_thread, QString::number(k_seen_for_ms)),
	                  [thread](const QString &said) {
		qInfo("messenger: the page, told %s is seen: %s", qPrintable(thread), qPrintable(said));
	});
	m_host->command(QStringLiteral("newest"));
	// The list read again once the page has had its seconds: a row that
	// only loses its bold changes no element, and the capture watches
	// elements.
	QTimer::singleShot(k_seen_for_ms / 2, this, [this] { m_host->command(QStringLiteral("scan")); });
	QTimer::singleShot(k_seen_for_ms + 1000, this, [this] { m_host->command(QStringLiteral("scan")); });
	m_mark_wait->start();
}

void messenger_window::say_photos() {
	if (m_thread.isEmpty())
		return;
	m_host->command(QStringLiteral("photos_full"),
	                QJsonObject{ { QStringLiteral("thread"), m_thread },
	                             { QStringLiteral("kept"), m_app->full_photos_kept(m_thread) } });
}

void messenger_window::say_structure() {
	if (m_structure_thread.isEmpty())
		qInfo("messenger: shape recording off");
	else
		qInfo("messenger: recording the shape of %s", qPrintable(m_structure_thread));
	m_host->command(QStringLiteral("structure"),
	                QJsonObject{ { QStringLiteral("thread"), m_structure_thread } });
}

messenger_window::~messenger_window() {
	m_host->command(QStringLiteral("photos_full"), QJsonObject{ { QStringLiteral("thread"), QString() } });
	if (!m_structure_thread.isEmpty()) {
		m_structure_thread.clear();
		say_structure();
	}
}

void messenger_window::choose(const QString &thread) {
	if (thread == m_thread)
		return;
	m_thread = thread;
	show_mark_seen();
	// The one armed for, or none: leaving it ends the recording.
	if (m_structure_armed) {
		m_structure_armed = false;
		m_structure_thread = thread;
		say_structure();
	} else if (!m_structure_thread.isEmpty()) {
		m_structure_thread.clear();
		say_structure();
	}
	qInfo("messenger: opened %s (%s)", qPrintable(thread), qPrintable(m_app->kept_summary(thread)));
	const site_thread t = m_store->thread(m_app->id(), thread);
	m_title->setText(t.title.isEmpty() ? thread : t.title);
	show_head();
	m_host->command(QStringLiteral("open"),
	                QJsonObject{ { QStringLiteral("thread"), thread },
	                             { QStringLiteral("e2ee"), m_app->encrypted(thread) } });
	// **Its photos at full size, to disk, as it is looked at** (the
	// 0.72-018 trial: none were written, since only `--read` asked for
	// them; holder, 2026-12-14: "else fetch everything"). Those already
	// written are named, so the page does not encode them again.
	say_photos();
	m_left = false;
	m_older_misses = 0;
	m_older_asked = false;
	m_older_wait->stop();
	m_older_wait->setInterval(k_older_wait_ms);
	m_model->clear();
	refresh_lines();
	// Chosen while the window is not the active one (a suite, a
	// notification's click before activation): the wait starts now.
	apply_away();
}

void messenger_window::refresh_lines() {
	QScrollBar *bar = m_lines->verticalScrollBar();
	const bool at_bottom = m_model->rowCount() == 0 || bar->value() >= bar->maximum() - 4;
	// **Kept in place while older lines arrive above** (#messenger-history):
	// the row at the top of the view and how far into it the view is, found
	// again after the insert.
	QString anchor;
	int anchor_off = 0;
	if (!at_bottom) {
		QModelIndex top = m_lines->indexAt(QPoint(4, 1));
		// Not the heading above the first line, which stays first whatever
		// arrives: held by it, older lines would go in below the view.
		if (top.isValid() && m_model->key(top.row()) == QLatin1String("top"))
			top = m_model->index(top.row() + 1);
		if (top.isValid()) {
			anchor = m_model->key(top.row());
			anchor_off = m_lines->visualRect(top).top();
		}
	}
	set_sending(m_sending);
	m_open->setEnabled(true);
	if (m_thread.isEmpty()) {
		m_model->clear();
		return;
	}
	const QString thread = m_thread;
	// **Where the history starts, as Facebook shows it** (holder,
	// 2026-12-14): the page's opening card when it drew one; otherwise what
	// is known, never a first line that looks like the beginning.
	{
		const site_thread head = m_store->thread(m_app->id(), thread);
		if (head.start && !head.opening.isEmpty())
			m_model->set_top(head.opening.join(QLatin1Char('\n')));
		else if (head.start)
			m_model->set_top(QStringLiteral("The start of the conversation, as far as Hydra could read it"));
		else
			m_model->set_top(QStringLiteral("Older messages not loaded \u2014 scroll up for more"));
	}
	const int changed = m_model->set_lines(
	  m_store->lines(m_app->id(), thread),
	  [this, thread](const QString &line) {
		  QList<QImage> pics = m_app->photos(thread, line);
		  // Kept from an earlier run, until the page sends them again.
		  if (pics.isEmpty())
			  for (int i = 0;; ++i) {
				  const QImage kept = m_pictures->get(photo_key(thread, line, i));
				  if (kept.isNull())
					  break;
				  pics << kept;
			  }
		  return pics;
	  },
	  m_store->thread(m_app->id(), thread).title);
	if (!changed)
		return;
	if (at_bottom) {
		m_lines->scrollToBottom();
		// A conversation shorter than the window: more is asked for at once,
		// as scrolling up would.
		if (near_top())
			want_older();
	} else if (!anchor.isEmpty()) {
		const int row = m_model->row_of(anchor);
		if (row >= 0) {
			m_lines->doItemsLayout();
			const QRect r = m_lines->visualRect(m_model->index(row));
			bar->setValue(bar->value() + r.top() - anchor_off);
		}
	}
}

bool messenger_window::near_top() const {
	const QScrollBar *bar = m_lines->verticalScrollBar();
	return !m_thread.isEmpty() && m_model->rowCount() > 0 &&
	       bar->value() <= m_lines->viewport()->height() / 2;
}

void messenger_window::want_older() {
	if (m_older_wait->isActive() || m_thread.isEmpty())
		return;
	m_older_rows = m_model->rowCount();
	m_older_asked = true;
	qInfo("messenger: asking the page for older lines of %s (%s)", qPrintable(m_thread),
	      qPrintable(m_app->kept_summary(m_thread)));
	m_host->command(QStringLiteral("older"));
	m_older_wait->start();
}

void messenger_window::back_to_newest() {
	// The page was scrolled back for older lines; at its newest again it
	// draws what arrives, which is what reads it (#messenger-history).
	if (!m_older_asked || m_older_wait->isActive())
		return;
	m_older_asked = false;
	qInfo("messenger: back at the newest of %s", qPrintable(m_thread));
	m_host->command(QStringLiteral("newest"));
}

void messenger_window::show_head() {
	if (!m_face)
		return;
	const site_thread t = m_store->thread(m_app->id(), m_thread);
	m_face->setVisible(!m_thread.isEmpty());
	// What the conversation's own header said, else the list's dot.
	const messenger_app::looks look = m_app->looks_of(m_thread);
	const QString presence = !look.presence.isEmpty() ? look.presence
	                         : t.active                ? QStringLiteral("Active now")
	                                                   : QString();
	m_presence->setVisible(!m_thread.isEmpty() && !presence.isEmpty());
	m_presence->setText(presence);
	show_theme();
	if (m_thread.isEmpty())
		return;
	const qreal dpr = devicePixelRatioF();
	QPixmap face(QSize(k_face_h, k_face_h) * dpr);
	face.setDevicePixelRatio(dpr);
	face.fill(Qt::transparent);
	QPainter p(&face);
	p.setFont(font());
	const QImage pic = t.picture.isEmpty() ? QImage() : m_pictures->get(QUrl(t.picture));
	messenger_cards::draw_avatar(&p, QRect(1, 1, k_face_h - 2, k_face_h - 2),
	                             t.title.isEmpty() ? m_thread : t.title, pic, t.active, palette());
	p.end();
	m_face->setPixmap(face);
}


void messenger_window::show_theme() {
	// **One's own bubbles in the conversation's theme colour**, where it
	// has one of its own; the default theme keeps the window's look
	// (holder, 2026-12-12: "It looks great, don't change that").
	const QColor theme = m_app->looks_of(m_thread).colour;
	QPalette pal = palette();
	if (theme.isValid() && theme != messenger_app::default_colour())
		pal.setColor(QPalette::Highlight, theme);
	m_lines->setPalette(pal);
	show_background();
}

void messenger_window::show_background() {
	// **The theme's background picture**, filling the conversation and
	// washed toward the window's own base so the bubbles stay readable.
	const QUrl at = m_app->looks_of(m_thread).background;
	const QImage pic = at.isEmpty() ? QImage() : m_pictures->get(at);
	// Drawn through the view's Window role, so Base stays the colour every
	// bubble is mixed from: a picture in Base turned them black (2026-12-12).
	QPalette pal = m_lines->palette();
	const QColor base = palette().color(QPalette::Base);
	pal.setBrush(QPalette::Base, base);
	if (pic.isNull() || m_lines->viewport()->size().isEmpty()) {
		m_lines->viewport()->setBackgroundRole(QPalette::Base);
	} else {
		const QSize size = m_lines->viewport()->size();
		QImage fill = pic.scaled(size, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation)
		                .copy(QRect(QPoint(0, 0), size));
		QPainter wash(&fill);
		QColor veil = base;
		veil.setAlphaF(0.55f);
		wash.fillRect(fill.rect(), veil);
		wash.end();
		pal.setBrush(QPalette::Window, QBrush(QPixmap::fromImage(fill)));
		m_lines->viewport()->setBackgroundRole(QPalette::Window);
	}
	m_lines->setPalette(pal);
}

QUrl messenger_window::photo_key(const QString &thread, const QString &line, int n) {
	// Never fetched: site_pictures asks only the image servers.
	QUrl u;
	u.setScheme(QStringLiteral("hydra-photo"));
	u.setPath(thread + QLatin1Char('/') + line + QLatin1Char('/') + QString::number(n));
	return u;
}
