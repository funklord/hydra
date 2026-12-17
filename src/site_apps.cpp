#include "site_apps.h"

#include "data_dirs.h"
#include "feed_app.h"
#include "feed_judge.h"
#include "feed_window.h"
#include "main_window.h"
#include "media_detector.h"
#include "message_store.h"
#include "messenger_app.h"
#include "messenger_cards.h"
#include "messenger_download.h"
#include "messenger_fetch.h"
#include "messenger_watch.h"
#include "messenger_window.h"
#include "ai_job.h"
#include "ai.h"
#include "player_launcher.h"
#include "settings_dialog.h"
#include "settings_ui.h"
#include "site_app.h"
#include "site_apps_window.h"
#include "remote_images.h"
#include "site_pictures.h"
#include "web_view_factory.h"
#include "qtkit/qtkit_desktop_notifier.h"

#include <QAction>
#include <QCheckBox>
#include <QDir>
#include <QMenu>
#include <QStatusBar>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

using namespace settings_ui;

// The site apps (Kconfig SITE_APPS): everything the window did for Messenger
// and the feed, moved here whole. What this needs of the window -- the view
// factory, the status bar, the AI queue, the players, a tab opened -- it
// reaches as a friend.

site_apps::site_apps(main_window *window) : QObject(window), m_window(window) {
	m_messages  = new message_store(this);
	// **A test never reaches Facebook** (project.md #messenger-quiet): this
	// machine can be named instead, and nothing else can.
	QUrl base(QStringLiteral("https://www.facebook.com/"));
	const QUrl instead(qEnvironmentVariable("HYDRA_SITE_APPS_BASE"));
	if (instead.host() == QLatin1String("127.0.0.1")) {
		qInfo("site apps: reading %s in place of Facebook", qPrintable(instead.toString()));
		base = instead;
	}
	m_messenger = new messenger_app(m_messages, base, this);
	m_feed      = new feed_app(m_messages, base, this);
	// Messenger read with its window closed, when chosen
	// (#site-app-background): after the first window is up and its tabs have
	// started, so Facebook's page is not what the start waits on.
	QTimer::singleShot(10000, this, &site_apps::apply_messenger_background);
}

void site_apps::add_menu(QMenu *tools_menu) {
#ifndef Q_OS_ANDROID
	// **Not on Android yet.** There the native WebView is shown whenever its
	// placeholder widget counts as visible, and the site app's page is shown
	// off screen while it works -- so on a phone it would appear over the
	// browser. A hidden-page holder for Android is that phase's first step
	// (project.md, *Site apps*).
	QAction *msgr = tools_menu->addAction(tr("M&essenger…"), this, &site_apps::open_messenger);
	msgr->setStatusTip(tr("Your Messenger conversations, without Facebook's page"));
	QAction *feed = tools_menu->addAction(tr("Faceboo&k Feed…"), this, &site_apps::open_feed);
	feed->setStatusTip(tr("Facebook's feed, newest first and without ads, without Facebook's page"));
#else
	Q_UNUSED(tools_menu);
#endif
}

void site_apps::settings_changed() {
	// Whether Messenger's page may go in the background.
	if (m_messenger_window) {
		m_messenger_window->set_let_wait(settings_store::messenger_let_wait());
		m_messenger_window->set_sending(settings_store::messenger_sending());
	}
	// And whether it is watched with its window closed, and announced
	// (which also sets whether an unsent message keeps its earlier text).
	apply_messenger_background();
	if (m_feed_window)
		m_feed_window->set_acting(settings_store::feed_acting());
}

void site_apps::forget() {
	// What the site apps read is a browsing record too, and the most private
	// one this browser keeps.
	m_messages->forget_all();
	// And the pictures fetched for them: whose faces were in the list
	// (#messenger-pictures). The directory is named, and only its files go.
	site_pictures::forget_disk(site_pictures::disk_dir());
	// And the photos written for another program (#site-app-export): the
	// directory is named and constant, and is Hydra's own.
	const QString photos = messenger_app::photo_dir();
	if (!photos.isEmpty() && photos.endsWith(QLatin1String("/site-app-photos"))) {
		qInfo("site apps: clearing the photos written for other programs in %s",
		      qPrintable(photos));
		QDir(photos).removeRecursively();
	}
}

bool site_apps::open_for(const QUrl &origin) {
	const QString host = origin.host().toLower();
	const auto under = [&host](const char *domain) {
		const QString d = QString::fromLatin1(domain);
		return host == d || host.endsWith(QLatin1Char('.') + d);
	};
	if (!under("facebook.com") && !under("messenger.com"))
		return false;
	qInfo("site apps: a notification from %s clicked; opening Messenger", qPrintable(host));
	open_messenger();
	return true;
}

// **Messenger, natively** (project.md, *Site apps*). The hidden page is
// started when the window opens and, unless the person chose to have it read
// with the window closed (#site-app-background), stopped when it closes: a
// page Facebook's size held for a window nobody has open is the memory the
// holder asked to be rid of. What was read stays in the store until a clear.
void site_apps::make_messenger() {
	if (m_messenger_host)
		return;
	keep_store(QStringLiteral("Messenger"));
	m_messenger_host = new site_app_host(m_window->m_factory, m_messenger, this);
	m_messenger_watch = new messenger_watch(m_messenger_host, m_messenger, m_messages, this);
	m_messenger_watch->set_notify(settings_store::messenger_notify());
	m_messenger_watch->set_looking([this] {
		return m_messenger_window && m_messenger_window->isActiveWindow();
	});
	// **A sign-in is the person's, and is not waited for by loading the page
	// again and again** (#messenger-quiet).
	connect(m_messenger_host, &site_app_host::state_changed, this, [this](site_app_host::state s) {
		if (s != site_app_host::state::needs_you || m_messenger_window)
			return;
		qInfo("messenger: Facebook wants a sign-in or a check; not read in the background "
		      "until Messenger has been opened");
		m_signed_out = true;
		// Not from inside the host's own signal.
		QMetaObject::invokeMethod(this, [this] {
			if (m_signed_out && !m_messenger_window)
				m_messenger_host->stop();
		}, Qt::QueuedConnection);
	});
	// One reading at a time, whoever asks: another program (`--read`) or
	// the background download (#messenger-download).
	m_messenger_fetch = new messenger_fetch(m_messenger_host, m_messenger, m_messages, this);
	m_messenger_fetch->pace().keep_in(QDir(data_dirs::data()).filePath(QStringLiteral("messenger-asks")));
	connect(m_messenger_fetch, &messenger_fetch::finished, this, [this] {
		QString why;
		m_messages->save_to_disk(&why);
		// The page as the settings leave it: on the list and away when
		// read in the background, stopped otherwise.
		apply_messenger_background();
		// Before the background's next, which takes a rest first.
		if (!m_next_read.thread.isEmpty())
			QTimer::singleShot(0, this, &site_apps::begin_next_read);
	});
	m_messenger_download = new messenger_download(m_messenger_host, m_messenger, m_messages,
	                                              m_messenger_fetch, this);
	// Not let go while it reads: a look's plan would throw the page away.
	connect(m_messenger_download, &messenger_download::busy_changed, this, [this](bool busy) {
		if (busy)
			m_messenger_host->set_away({});
		else if (!m_messenger_window && settings_store::messenger_background())
			m_messenger_host->set_away(settings_store::push_messages() ? messenger_app::k_watch_pushed
			                                                           : messenger_app::k_watch);
	});
	// The notifier outlives the window, so a notification still up after
	// the window closed opens it again when clicked.
	m_messenger_notifier = new qtkit_desktop_notifier(QStringLiteral("Hydra"),
	                                                  QStringLiteral("se.vibes.hydra"), this);
	connect(m_messenger_notifier, &qtkit_desktop_notifier::acted, this,
	        [this](const QString &thread, const QString &action) {
		if (action != QLatin1String("default"))
			return;
		open_messenger();
		if (m_messenger_window)
			m_messenger_window->show_thread(thread);
	});
	connect(m_messenger_watch, &messenger_watch::arrived, m_messenger_notifier,
	        [this](const QString &thread, const QString &name, const QString &line) {
		// As Facebook's own notification does: who, and what they wrote, as
		// the list shows it (#site-app-notify).
		qtkit_notification n;
		n.summary = name.left(100);
		n.body = line.isEmpty() ? QStringLiteral("New message on Messenger") : line.left(300);
		n.actions = QStringList{ QStringLiteral("default"), QStringLiteral("Open") };
		n.category = QStringLiteral("im.received");
		m_messenger_notifier->show(thread, n);
	});
	// Read with no window open, the list is kept as it is read, as the
	// window's own autosave keeps its lines.
	auto *autosave = new QTimer(this);
	autosave->setSingleShot(true);
	autosave->setInterval(60000);
	connect(autosave, &QTimer::timeout, this, [this] {
		if (m_messages && !m_messenger_window)
			m_messages->save_to_disk();
	});
	connect(m_messages, &message_store::threads_changed, autosave, [this, autosave] {
		if (!m_messenger_window && !autosave->isActive())
			autosave->start();
	});
}

void site_apps::apply_messenger_background() {
	// Whether an unsent or edited message keeps its earlier text. Set here
	// so it holds whether the reading is the window's or the background
	// watch's, and from the first start, not only after the dialog.
	if (m_messages)
		m_messages->set_keep_replaced(QStringLiteral("messenger"),
		                              settings_store::messenger_keep_unsent());
	if (m_messenger_watch)
		m_messenger_watch->set_notify(settings_store::messenger_notify());
	// The download only while nobody else has the page.
	if (m_messenger_download)
		m_messenger_download->set_on(!m_messenger_window && settings_store::messenger_background());
	if (m_messenger_window)
		return;   // the window has the page; its closing asks again
	if (!settings_store::messenger_background()) {
		if (m_messenger_host)
			m_messenger_host->stop();
		return;
	}
	make_messenger();
	// **Only for somebody who uses it** (#messenger-quiet): with no
	// conversation ever read, Messenger has not been opened here, and the
	// page would be Facebook's sign-in, loaded every few minutes for nobody.
	if (m_messages->threads(m_messenger->id()).isEmpty()) {
		qInfo("messenger: not read in the background: no conversation has been read yet; "
		      "opening Messenger once starts it");
		return;
	}
	// Signed out: not asked again until the person has been there.
	if (m_signed_out)
		return;
	m_messenger_host->start();
	// On the list, never in a conversation: opening one marks it seen for
	// the sender (#site-app-unread), and nobody is reading.
	m_messenger_host->command(QStringLiteral("list"));
	m_messenger_host->set_away(settings_store::push_messages() ? messenger_app::k_watch_pushed
	                                                           : messenger_app::k_watch);
}

// As apply_messenger_background decides it: chosen, used at some time, and not
// found signed out. Messenger's own window open reads it too.
bool site_apps::watching() const {
	if (m_messenger_window)
		return true;
	return settings_store::messenger_background() && m_messenger_host && !m_signed_out &&
	       m_messenger_host->current() != site_app_host::state::stopped;
}

void site_apps::notified(const QUrl &origin) {
	const QString host = origin.host().toLower();
	const auto under = [&host](const char *domain) {
		const QString d = QString::fromLatin1(domain);
		return host == d || host.endsWith(QLatin1Char('.') + d);
	};
	if (!under("facebook.com") && !under("messenger.com"))
		return;
	// The window has the live page, which reads what arrives as it comes.
	if (m_messenger_window) {
		qDebug("messenger: Facebook's notification arrived; the open window reads it live");
		return;
	}
	if (!settings_store::messenger_background() || !m_messenger_host) {
		qInfo("messenger: Facebook's notification arrived; not looking, background reading is off");
		return;
	}
	if (m_messenger_fetch && m_messenger_fetch->status().startsWith(QLatin1String("reading"))) {
		qDebug("messenger: Facebook's notification arrived; a reading is under way, it will see it");
		return;
	}
	qInfo("messenger: Facebook's notification arrived; looking now");
	m_signed_out = false;   // it comes only to a browser that is signed in
	if (m_messenger_download)
		m_messenger_download->new_look();
	m_messenger_host->start();
	m_messenger_host->retry();
}

void site_apps::open_messenger() {
	if (m_messenger_window) {
		m_messenger_window->show();
		m_messenger_window->raise();
		m_messenger_window->activateWindow();
		return;
	}
	make_messenger();
	m_signed_out = false;
	// The window takes the page: a background reading ends here, so the
	// conversation is not switched under the person.
	m_messenger_download->set_on(false);
	m_messenger_fetch->cancel(QStringLiteral("the Messenger window opened"));
	m_messenger_host->start();
	m_messenger_host->retry();
	auto *w = new messenger_window(m_messenger_host, m_messenger, m_messages, m_window);
	w->setAttribute(Qt::WA_DeleteOnClose);
	connect(w, &messenger_window::open_in_tab, this, [this](const QUrl &url) {
		page_wanted();
		m_window->open_url(url);
	});
	connect(w, &messenger_window::open_link, this, [this](const QUrl &url) {
		page_wanted();
		m_window->open_url(url);
		// A Facebook video: Find Media opens over its tab and looks it up
		// with yt-dlp, which is where it is watched (#messenger-links).
		if (messenger_cards::facebook_video(url))
			m_window->open_media();
	});
	connect(w, &messenger_window::turn_on_push, this, [this] {
		page_wanted();
		m_window->turn_on_facebook_push();
	});
	keep_store_with(w, QStringLiteral("Messenger"));
	m_messenger_window = w;
	// Queued, so the window is gone -- `m_messenger_window` null -- by the
	// time the background is asked about.
	connect(w, &QObject::destroyed, this, &site_apps::apply_messenger_background,
	        Qt::QueuedConnection);
	w->set_let_wait(settings_store::messenger_let_wait());
	w->set_sending(settings_store::messenger_sending());
	if (m_structure_next) {
		m_structure_next = false;
		w->record_structure_next();
	}
	connect(w, &messenger_window::seen, m_messenger_notifier, &qtkit_desktop_notifier::withdraw_all);
	w->show();
}

// A page asked for in one of these windows opens in Hydra's, which may be away
// in the tray (#tray): there it would load, and play, with nothing to see.
void site_apps::page_wanted() {
	if (m_window->in_tray())
		m_window->come_back();
}

// **The feed, natively** (project.md, *Site apps*, #site-app-feed-live): the
// same hidden-page mechanism as Messenger, on Facebook's newest-first feed
// addresses, with every story the page's data marks as paid for left out.
// Started with its window and stopped with it, for the same reason.
void site_apps::open_feed() {
	if (m_feed_window) {
		m_feed_window->show();
		m_feed_window->raise();
		m_feed_window->activateWindow();
		return;
	}
	if (!m_feed_host)
		m_feed_host = new site_app_host(m_window->m_factory, m_feed, this);
	keep_store(QStringLiteral("Feed"));
	m_feed_host->start();
	auto *w = new feed_window(m_feed_host, m_feed, m_messages, m_window);
	// Judging waits its turn with the other background AI work (#ai-jobs).
	w->judge()->set_queue(m_window->m_ai_jobs);
	w->setAttribute(Qt::WA_DeleteOnClose);
	connect(w, &feed_window::open_in_tab, this, [this](const QUrl &url) {
		page_wanted();
		m_window->open_url(url);
		// A post's link to a Facebook video: watched through Find Media.
		if (messenger_cards::facebook_video(url))
			m_window->open_media();
	});
	// A story's video by the person's own player, as Watch hands one over.
	connect(w, &feed_window::play_video, this, [this](const QUrl &file, const QUrl &page) {
		media_item item;
		item.kind = media_kind::direct;
		item.url = file;
		item.page = page;
		item.site_host = page.host();
		item.label = QStringLiteral("Facebook video");
		QString error;
		if (!m_window->m_players || !m_window->m_players->play(item, &error))
			m_window->m_status->showMessage(QStringLiteral("Could not play the video: %1").arg(error), 8000);
	});
	connect(w, &QObject::destroyed, this, [this] {
		if (m_feed_host)
			m_feed_host->stop();
	});
	w->images()->set_user_agent(m_window->m_factory->user_agent());
	w->set_acting(settings_store::feed_acting());
	// **A local model of its own, or none** (#feed-judge): the routine model,
	// asked in the background; one that is not on this machine is refused
	// by the judge itself, whatever the AI setting says for other jobs.
	// Through the AI component (Kconfig AI): none at all in a build without
	// it, and the judge says so.
	ai_routine_local(w, [w](ai_provider *local) { w->set_ai(local); });
	keep_store_with(w, QStringLiteral("Feed"));
	m_feed_window = w;
	w->show();
}

// What earlier sessions kept, before a page starts adding to it. The store is
// plaintext now (#site-app-plaintext); only a one-time migration of a sealing
// build's file needs the keyring, and if it cannot answer the status says so.
bool site_apps::save(QString *why) {
	if (!m_messages || !m_messages_loaded)
		return true;
	return m_messages->save_to_disk(why);
}

QString site_apps::read(const QString &thread, int older, bool structure, bool again) {
	if (m_messenger_window)
		return QStringLiteral("refused: the Messenger window is open, and its page is the person's. What it shows is "
		                      "kept as it is shown: scroll the conversation back there over what is missing, or close "
		                      "the window and ask again");
	make_messenger();
	m_signed_out = false;   // asked for: it will find out
	m_next_read.failed.clear();
	if (m_messenger_download->busy()) {
		qInfo("messenger: reading %s waits for the background's %s to end", qPrintable(thread),
		      qPrintable(m_messenger_fetch->thread()));
		m_next_read.thread    = thread;
		m_next_read.older     = older;
		m_next_read.structure = structure;
		m_next_read.again     = again;
		m_next_read.asked.start();
		return QStringLiteral("reading");
	}
	// Not away while reading: a look's plan would throw the page away.
	m_messenger_host->set_away({});
	QString why;
	if (!m_messenger_fetch->start(thread, older, &why, structure, QStringLiteral("on request"), again)) {
		// The page as the settings leave it, unless it is being read.
		if (!m_messenger_fetch->status().startsWith(QLatin1String("reading")))
			apply_messenger_background();
		return QStringLiteral("refused: ") + why;
	}
	m_messenger_fetch->still_wanted();
	return QStringLiteral("reading");
}

QString site_apps::structure_next() {
	if (m_messenger_window)
		m_messenger_window->record_structure_next();
	else
		m_structure_next = true;
	return QStringLiteral("armed");
}

void site_apps::begin_next_read() {
	const auto next = m_next_read;
	m_next_read.thread.clear();
	if (next.thread.isEmpty())
		return;
	if (next.asked.elapsed() > 2 * messenger_fetch::k_wanted_ms) {
		qInfo("messenger: reading %s not begun: nobody asks about it any more", qPrintable(next.thread));
		return;
	}
	const QString said = read(next.thread, next.older, next.structure, next.again);
	if (said != QLatin1String("reading")) {
		m_next_read.failed = said;
		m_next_read.asked.start();
	}
}

QString site_apps::read_status(const QString &thread) {
	if (m_next_read.thread == thread && !thread.isEmpty()) {
		m_next_read.asked.start();
		return QStringLiteral("reading 0 shown 0 asks 0 after %1 s of the background's").arg(m_messenger_fetch->seconds());
	}
	if (!m_next_read.failed.isEmpty()) {
		const QString why = m_next_read.failed;
		m_next_read.failed.clear();
		return why;
	}
	if (!m_messenger_fetch || m_messenger_fetch->thread() != thread)
		return QStringLiteral("failed: not being read");
	m_messenger_fetch->still_wanted();
	return m_messenger_fetch->status();
}

void site_apps::read_cancel(const QString &thread) {
	if (m_next_read.thread == thread)
		m_next_read.thread.clear();
	if (m_messenger_fetch && m_messenger_fetch->thread() == thread)
		m_messenger_fetch->cancel(QStringLiteral("whoever asked for it gave up"));
}

void site_apps::keep_store(const QString &what) {
	m_messages_loaded = true;
	QString why;
	if (!m_messages->load_from_disk(&why))
		m_window->m_status->showMessage(what + QStringLiteral(": what was read before is not loaded. ") + why,
		                      8000);
}

// **Kept as it is read, not only on close**: a crash otherwise loses a whole
// session of reading, and reading a site back is the slow part. At most once
// a minute, and only while a site app's window is open; and once more when
// it closes.
void site_apps::keep_store_with(QWidget *w, const QString &what) {
	connect(w, &QObject::destroyed, this, [this, what] {
		QString why;
		if (m_messages && !m_messages->save_to_disk(&why))
			m_window->m_status->showMessage(what + QStringLiteral(": what was read is not kept. ") + why,
			                      8000);
	});
	auto *autosave = new QTimer(w);
	autosave->setSingleShot(true);
	autosave->setInterval(60000);
	connect(autosave, &QTimer::timeout, this, [this] {
		if (m_messages)
			m_messages->save_to_disk();
	});
	connect(m_messages, &message_store::lines_changed, autosave, [autosave] {
		if (!autosave->isActive())
			autosave->start();
	});
}


site_apps *site_apps_attach(main_window *window) {
	return new site_apps(window);
}

void site_apps_add_menu(site_apps *apps, QMenu *tools_menu) {
	if (apps)
		apps->add_menu(tools_menu);
}

void site_apps_settings_changed(site_apps *apps) {
	if (apps)
		apps->settings_changed();
}

void site_apps_forget(site_apps *apps) {
	if (apps)
		apps->forget();
}

void site_apps_notified(site_apps *apps, const QUrl &origin) {
	if (apps)
		apps->notified(origin);
}

bool site_apps_open_for(site_apps *apps, const QUrl &origin) {
	return apps && apps->open_for(origin);
}

bool site_apps_save(site_apps *apps, QString *why) {
	return !apps || apps->save(why);
}

QString site_apps_read(site_apps *apps, const QString &thread, int older, bool structure, bool again) {
	return apps ? apps->read(thread, older, structure, again) : QStringLiteral("refused: no site apps");
}

QString site_apps_structure_next(site_apps *apps) {
	return apps ? apps->structure_next() : QStringLiteral("refused: no site apps");
}

bool site_apps_watching(const site_apps *apps) { return apps && apps->watching(); }
void site_apps_open_messenger(site_apps *apps) {
	if (apps)
		apps->open_messenger();
}
QString site_apps_read_status(site_apps *apps, const QString &thread) {
	return apps ? apps->read_status(thread) : QStringLiteral("failed: no site apps");
}

QWidget *site_apps_settings_rows(QWidget *page, site_apps_boxes *b) {
	const auto tr = [](const char *text) { return site_apps::tr(text); };
	auto *rows = new QWidget(page);
	auto *v = new QVBoxLayout(rows);
	v->setContentsMargins(0, 0, 0, 0);
	b->messenger_wait = new QCheckBox(rows);
	b->messenger_wait->setObjectName("messenger_let_wait");
	v->addWidget(settings_row(
	  tr("Let Messenger messages wait in the background"),
	  tr("Tools → Messenger keeps Facebook's own page running behind its window, "
	  "and that page costs nearly a gigabyte. On, once the window has been in "
	  "the background for ten minutes the page is let go, and loaded again "
	  "every five minutes to look for new messages — so a message can show "
	  "up to five minutes late. Coming back to the window loads it at once."),
	  b->messenger_wait, rows));

	b->messenger_notify = new QCheckBox(rows);
	b->messenger_notify->setObjectName("messenger_notify");
	v->addWidget(settings_row(
	  tr("Tell me when a Messenger message comes in"),
	  tr("When nobody is reading the Tools → Messenger window, a "
	  "new message puts up a desktop notification with the name of the "
	  "conversation and its last line, as Messenger's list shows them. "
	  "Nothing is marked read. Clicking it opens the conversation. Your "
	  "desktop may show notifications over other windows or on the lock "
	  "screen, where anyone at the screen can read them."),
	  b->messenger_notify, rows));

	b->messenger_background = new QCheckBox(rows);
	b->messenger_background->setObjectName("messenger_background");
	v->addWidget(settings_row(
	  tr("Keep reading Messenger when its window is closed"),
	  tr("From when Hydra starts, whether or not Tools → Messenger has been "
	  "opened, Facebook's page is loaded to read its list of conversations "
	  "-- at once when Facebook's own notification arrives (Privacy), "
	  "otherwise every five minutes, or every half hour with those "
	  "notifications on -- and let go again, so a new message can be told "
	  "to you (the setting above). A conversation with new lines is opened "
	  "and its lines, photos and videos kept. Reading here marks nothing "
	  "seen on Facebook; the Messenger window's Mark as Seen does. Between "
	  "looks the page costs no memory."),
	  b->messenger_background, rows));

	b->messenger_send = new QCheckBox(rows);
	b->messenger_send->setObjectName("messenger_sending");
	v->addWidget(settings_row(
	  tr("Reply from the Messenger window (not yet tried)"),
	  tr("Puts a reply box under the open conversation. What you write is typed "
	  "into Messenger's own page, which encrypts and sends it, and the window "
	  "says Sent only once the message shows in the conversation. It has been "
	  "tried against a stand-in for Messenger and not yet against the real "
	  "one, so check the conversation in a tab the first few times."),
	  b->messenger_send, rows));

	b->messenger_keep_unsent = new QCheckBox(rows);
	b->messenger_keep_unsent->setObjectName("messenger_keep_unsent");
	v->addWidget(settings_row(
	  tr("Keep Messenger messages that are later unsent or edited"),
	  tr("When a message Hydra has already read is unsent or edited on Messenger, "
	  "keep the earlier wording and show it under the message in the window, "
	  "marked as earlier text. It only keeps what Hydra had already read — a "
	  "message in a conversation you opened here, or the last line of a "
	  "conversation — so one sent and unsent while Hydra was not watching is "
	  "never kept. The kept text is held with the rest of Messenger's data, "
	  "in Hydra's profile, and Clear browsing data removes it."),
	  b->messenger_keep_unsent, rows));

	b->feed_act = new QCheckBox(rows);
	b->feed_act->setObjectName("feed_acting");
	v->addWidget(settings_row(
	  tr("Like and comment from the Facebook Feed window (not yet tried)"),
	  tr("Adds Like and Comment to a story's right-click menu. The hidden page "
	  "goes to the story, presses Facebook's own Like or writes in its own "
	  "comment box, and the window says it is done only once Facebook's page "
	  "has sent it. Tried against a stand-in and not yet against Facebook."),
	  b->feed_act, rows));
	return rows;
}

void site_apps_read_cancel(site_apps *apps, const QString &thread) {
	if (apps)
		apps->read_cancel(thread);
}
