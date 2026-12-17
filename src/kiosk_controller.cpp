#include "kiosk_controller.h"
#include "web_view_backend.h"
#include "web_view_factory.h"
#ifdef Q_OS_ANDROID
#include "android_intents.h"
#endif

#include <QApplication>
#include <QDebug>
#include <QEvent>
#include <QGraphicsProxyWidget>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QScreen>
#include <QTimer>
#include <QTransform>
#include <QWidget>

#include <algorithm>

namespace {

// Place `inner` inside `outer` per alignment. Sizes larger than `outer` get
// negative offsets, which is exactly what produces the crop: child widgets are
// clipped to their parent's bounds, so the overflow simply is not drawn, and
// input still maps correctly (architecture doc sec 8.1).
QRect aligned_rect(const QSize &inner, const QSize &outer, Qt::Alignment a) {
	int x = (outer.width() - inner.width()) / 2;
	int y = (outer.height() - inner.height()) / 2;
	if (a & Qt::AlignLeft)    x = 0;
	if (a & Qt::AlignRight)   x = outer.width() - inner.width();
	if (a & Qt::AlignTop)     y = 0;
	if (a & Qt::AlignBottom)  y = outer.height() - inner.height();
	return QRect(QPoint(x, y), inner);
}

}  // namespace

kiosk_controller::kiosk_controller(QObject *parent) : QObject(parent) {
	m_idle_timer = new QTimer(this);
	m_idle_timer->setSingleShot(true);
	connect(m_idle_timer, &QTimer::timeout, this, [this] {
		// The single most-used real kiosk feature: walk back to the home URL
		// after inactivity (sec 8.3).
		//
		// **Walking back used to be all it did.** Pages load into the
		// factory's persistent profile, so the last person's cookies and
		// logins stayed on disk for whoever touched the screen next; the
		// navigation reset and the session did not. Idle is precisely the
		// moment a session ends -- it is the only signal a kiosk gets that
		// somebody has walked away -- so it is where the forgetting belongs.
		//
		// The navigation is issued first and the clear runs beside it. An
		// unattended screen must not sit on a stranger's page while a cookie
		// store empties, and what is being deleted is what was there before
		// this navigation started.
		if (m_view && m_config.home.isValid())
			m_view->load(m_config.home);
		forget_session("idle");
	});
}

kiosk_controller::~kiosk_controller() {
	if (active())
		exit();
}

void kiosk_controller::set_config(const kiosk_config &c) {
	m_config = c;
	if (active()) {
		reset_idle_timer();
		set_cursor_hidden(m_config.hide_cursor);
		relayout();
	}
}

bool kiosk_controller::enter(web_view_backend *view, QWidget *restore_to) {
	if (active() || !view)
		return false;

	m_view       = view;
	m_restore_to = restore_to;

	// A frameless fullscreen top-level of our own. Nothing to strip, and it
	// gives the crop path a container to clip against.
	m_stage = new QWidget(nullptr, Qt::Window | Qt::FramelessWindowHint);
	m_stage->setWindowTitle("Hydra — kiosk");
	m_stage->setContextMenuPolicy(Qt::NoContextMenu);
	m_stage->setAutoFillBackground(true);
	m_stage->installEventFilter(this);
	// **And on the application, for the way out.** A key goes to the focused
	// widget -- the page -- and reached the stage only if the page let it go,
	// so a page that took Esc for itself left nobody a way out; measured with
	// a page consuming the key, reported from a fullscreen video. Esc and F11
	// are taken here, for any widget in the stage, before the page sees them.
	qApp->installEventFilter(this);

	QWidget *w = view->widget();
	w->setParent(m_stage);
	w->setContextMenuPolicy(Qt::NoContextMenu);
	w->show();

	// Scrollbars off; the rest of the page policy is untouched. From what the
	// view has: a fresh set here turned scripts on for a site they are off for
	// and popups off for one allowed them.
	view_settings s = view->applied_settings();
	s.scrollbars = false;
	view->apply_settings(s);

	if (m_config.watchdog) {
		connect(view, &web_view_backend::render_process_gone, this, [this] {
			// Self-heal: an unattended screen must not stay dead (sec 8.3).
			if (m_view)
				m_view->load(m_config.home.isValid() ? m_config.home : m_view->url());
		});
	}

	// **A link that opens a window of its own opens here**, since the visitor
	// has no other: the shell makes tabs, and is hidden, so it did nothing.
	// Only a click's; a page opening windows by itself still gets none.
	connect(view, &web_view_backend::new_window_requested, this,
	        [this](const QUrl &url, bool user_initiated, bool, web_view_backend **adopt) {
		if (!user_initiated || !m_view || (adopt && *adopt) || !url.isValid())
			return;
		qInfo("kiosk: a link to a new window opens in the one there is");
		// After the engine is done asking.
		QMetaObject::invokeMethod(this, [this, url] {
			if (m_view)
				m_view->load(url);
		}, Qt::QueuedConnection);
	});

	if (m_config.home.isEmpty())
		m_config.home = view->url();
	else if (m_config.home != view->url())
		view->load(m_config.home);   // where it starts, as Settings says

	// **Before the screen goes public, not after.** Whoever set the kiosk up
	// was signed in to their own accounts a moment ago, in the same profile
	// the kiosk is about to present, and handing that to the first passer-by
	// is the same leak as leaving the last visitor's session for the next one.
	forget_session("entering");

	// The screen's size given, and not only asked for: filling the screen is
	// the window manager's to do, and a bare kiosk runs without one, where the
	// page was 100 by 30 pixels in a corner.
	if (const QScreen *on = restore_to && restore_to->window()->screen() ? restore_to->window()->screen()
	                                                                     : QGuiApplication::primaryScreen())
		m_stage->setGeometry(on->geometry());
	m_stage->showFullScreen();
#ifdef Q_OS_ANDROID
	// **A locked kiosk is pinned** (sec 19.5): Esc and Back already cannot
	// leave it, and Home and Recents can unless the screen is pinned.
	if (!m_config.allow_escape) {
		android_intents::set_pinned(true);
		m_pinned = true;
	}
#endif
	set_cursor_hidden(m_config.hide_cursor);
	reset_idle_timer();
	relayout();

	emit entered();
	return true;
}

// Empty the shared profile's browsing stores, if this kiosk was configured to.
//
// **The shared profile, cleared, rather than a profile of kiosk's own** -- the
// choice is recorded here because the other one is the obvious idea. A separate
// off-the-record profile would forget by construction and cost nothing to the
// rest of the browser, and it is wrong for what this class is: kiosk borrows a
// view the shell already has, with that tab's history and the tree entry behind
// it (`enter()` takes a `web_view_backend *` and hands it back), and a home of
// "blank = whatever tab you were on" only means anything if it is that tab.
// Giving kiosk its own profile means giving it its own view, which means the
// presented page is not the tab any more -- a different feature with the same
// name, and one that would have to answer for a second profile's lifetime
// against `main()`'s declaration order.
//
// What it costs instead is honesty about the deletion being real and shared,
// which is why `clear_between_sessions` defaults to off and says so on the
// settings page.
void kiosk_controller::forget_session(const char *why) {
	if (!m_config.clear_between_sessions)
		return;

	// **Above the factory guard, not below it.** The shell holds caches no
	// backend knows about -- the per-session permission answers most of all --
	// and dropping those needs nothing but this object. Putting the
	// announcement after the guard would mean a kiosk configured to forget but
	// handed no factory keeps the last person's camera answer *as well as*
	// their cookies, which is the misconfiguration made worse rather than
	// merely unhelped.
	//
	// It also goes before the backend is asked rather than in its callback: a
	// store can answer `unconfirmed` or never answer at all, and forgetting
	// must not depend on one being talkative.
	emit session_forgotten();

	if (!m_factory) {
		// Configured to forget with nothing able to do it. Loud, because the
		// whole point of the setting is that somebody is relying on it.
		qWarning("kiosk: asked to clear browsing data on %s, but no view "
		          "factory was supplied -- nothing was cleared", why);
		return;
	}

	// Visited links go too: on a public screen the purple-link trail is a
	// readable list of where the last person went, and it is the cheapest of
	// the three to drop.
	web_view_factory::browsing_data what;
	what.cookies       = true;
	what.cache         = true;
	what.visited_links = true;

	const QString when = QString::fromUtf8(why);
	m_factory->clear_browsing_data(what, [when](
	    const web_view_factory::clear_report &r) {
		// Nobody is watching a kiosk, so the report goes to the log. It is
		// still worth making: an operator who suspects the screen is not
		// forgetting has something to read, and a refusal or an unconfirmed
		// store is exactly what they would be looking for.
		qInfo("kiosk: cleared on %s -- cookies removed %d",
		       qUtf8Printable(when), r.cookies_removed);
		for (const QString &note : r.notes)
			qInfo("kiosk: %s", qUtf8Printable(note));
	});
}

void kiosk_controller::exit() {
	if (!active())
		return;
	qApp->removeEventFilter(this);

	m_idle_timer->stop();
	set_cursor_hidden(false);
#ifdef Q_OS_ANDROID
	if (m_pinned)
		android_intents::set_pinned(false);
#endif
	m_pinned = false;

	if (m_view) {
		disconnect(m_view, &web_view_backend::render_process_gone, this, nullptr);
		disconnect(m_view, &web_view_backend::new_window_requested, this, nullptr);
		m_view->set_zoom_factor(1.0);

		view_settings s = m_view->applied_settings();
		s.scrollbars = true;
		m_view->apply_settings(s);

		// Ask for the widget *after* the scene has let go of it rather than
		// before. A QGraphicsProxyWidget owns what it embeds, so a release
		// that did not happen leaves the scene free to delete the page -- and
		// a pointer captured above that point is then written through by the
		// `setParent` below, which is a crash in the middle of handing a tab
		// back rather than a tab that fails to come back. Re-reading through
		// the QPointer costs nothing and makes the order of these two lines
		// stop mattering: if the page is gone, this misses it and says so by
		// not restoring, instead of taking the process with it.
		teardown_geometric();
		QWidget *w = m_view ? m_view->widget() : nullptr;
		if (w) {
			w->setParent(m_restore_to);   // null parent is fine: it just detaches
			w->setContextMenuPolicy(Qt::DefaultContextMenu);
		}
	}

	if (m_stage) {
		m_stage->removeEventFilter(this);
		m_stage->deleteLater();
	}
	m_stage      = nullptr;
	m_view       = nullptr;
	m_restore_to = nullptr;

	// The other end of the same fence. Entering protects the public from the
	// operator's session; leaving protects the operator from the public's, and
	// stops a stranger's cookies sitting on the disk of a machine that has gone
	// back to being somebody's browser.
	forget_session("leaving");

	emit left();
}

void kiosk_controller::teardown_geometric() {
	if (!m_proxy)
		return;
	// Take the widget back off the scene before anything owning it is deleted.
	m_proxy->setWidget(nullptr);
	delete m_gview;   // owns nothing else we need
	delete m_scene;
	m_gview = nullptr;
	m_scene = nullptr;
	m_proxy = nullptr;
}

void kiosk_controller::relayout() {
	if (!active() || !m_view)
		return;

	QWidget *w = m_view->widget();
	const QSize stage = m_stage->size();
	const QSize design = m_config.design_size.isValid() ? m_config.design_size : stage;
	if (design.isEmpty() || stage.isEmpty())
		return;

	const double sx = double(stage.width())  / design.width();
	const double sy = double(stage.height()) / design.height();

	switch (m_config.scale) {
	case scale_mode::reflow: {
		// One factor, viewport fills the stage, the page reflows into it.
		double z = 1.0;
		switch (m_config.fit) {
			case fit_mode::contain: z = std::min(sx, sy); break;
			case fit_mode::cover:   z = std::max(sx, sy); break;
			case fit_mode::actual:  z = 1.0;              break;
			case fit_mode::stretch:
				// A single zoom factor cannot scale axes independently; cover
				// is the closest honest approximation. Use geometric scale if
				// genuine stretch matters.
				z = std::max(sx, sy);
				break;
		}
		m_view->set_zoom_factor(z);
		w->setGeometry(QRect(QPoint(0, 0), stage));
		break;
	}
	case scale_mode::none: {
		// Crop via clip: native size, positioned, overflow clipped by the
		// stage. No transform anywhere, which is why this path is the robust
		// one (sec 8.1).
		m_view->set_zoom_factor(1.0);
		w->setGeometry(aligned_rect(design, stage, m_config.alignment));
		break;
	}
	case scale_mode::geometric: {
		// Render at the design size and transform the pixels. Exact layout, no
		// reflow -- and the historically fragile path (sec 8.3).
		m_view->set_zoom_factor(1.0);
		if (!m_scene) {
			m_scene = new QGraphicsScene;
			m_gview = new QGraphicsView(m_scene, m_stage);
			m_gview->setFrameShape(QFrame::NoFrame);
			m_gview->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
			m_gview->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
			m_gview->setContextMenuPolicy(Qt::NoContextMenu);
			// QGraphicsProxyWidget only embeds a top-level widget: with a
			// parent still set, setWidget() refuses and warns, and the scene
			// silently stays empty. Detach first.
			w->setParent(nullptr);
			m_proxy = m_scene->addWidget(w);
			if (!m_proxy) {
				// Embedding failed; fall back rather than present a blank
				// screen (sec 8.3 -- this path is the fragile one).
				w->setParent(m_stage);
				w->show();
				m_config.scale = scale_mode::reflow;
				delete m_gview; delete m_scene;
				m_gview = nullptr; m_scene = nullptr;
				relayout();
				return;
			}
			m_gview->show();
		}
		w->resize(design);
		m_gview->setGeometry(QRect(QPoint(0, 0), stage));

		double tx = sx, ty = sy;
		switch (m_config.fit) {
			case fit_mode::contain: tx = ty = std::min(sx, sy); break;
			case fit_mode::cover:   tx = ty = std::max(sx, sy); break;
			case fit_mode::actual:  tx = ty = 1.0;              break;
			case fit_mode::stretch: break;   // per-axis, as asked
		}
		m_proxy->setTransform(QTransform::fromScale(tx, ty));
		m_scene->setSceneRect(m_proxy->sceneBoundingRect());
		m_gview->setAlignment(m_config.alignment);
		break;
	}
	}
}

void kiosk_controller::reset_idle_timer() {
	if (m_config.idle_reset_seconds > 0)
		m_idle_timer->start(m_config.idle_reset_seconds * 1000);
	else
		m_idle_timer->stop();
}

void kiosk_controller::set_cursor_hidden(bool hidden) {
	// **Over everything, not on the stage.** The engine sets the pointer its
	// page asks for on a widget of its own, above the stage's, so a hidden one
	// was back as soon as it moved over the page.
	if (hidden == m_cursor_hidden)
		return;
	m_cursor_hidden = hidden;
	if (hidden)
		QGuiApplication::setOverrideCursor(Qt::BlankCursor);
	else
		QGuiApplication::restoreOverrideCursor();
}

static bool is_input(QEvent::Type t) {
	switch (t) {
		case QEvent::KeyPress: case QEvent::KeyRelease: case QEvent::ShortcutOverride:
		case QEvent::InputMethod:
		case QEvent::MouseButtonPress: case QEvent::MouseButtonRelease: case QEvent::MouseButtonDblClick:
		case QEvent::MouseMove: case QEvent::Wheel: case QEvent::ContextMenu:
		case QEvent::TouchBegin: case QEvent::TouchUpdate: case QEvent::TouchEnd: case QEvent::NativeGesture:
		case QEvent::TabletPress: case QEvent::TabletMove: case QEvent::TabletRelease:
		case QEvent::DragEnter: case QEvent::DragMove: case QEvent::Drop:
			return true;
		default:
			return false;
	}
}

// In the stage, or in a window opened from it: a page's list of choices is one.
bool kiosk_controller::on_stage(const QWidget *w) const {
	for (; w; w = w->parentWidget())
		if (w == m_stage)
			return true;
	return false;
}

bool kiosk_controller::eventFilter(QObject *obj, QEvent *e) {
	// The application-wide half: Esc and F11, for anything in the stage, before
	// whatever has the focus can keep them.
	if (obj != m_stage) {
		const bool act = is_input(e->type());
		if (!act || !m_stage || !on_stage(qobject_cast<QWidget *>(obj)))
			return QObject::eventFilter(obj, e);
		if (e->type() == QEvent::KeyPress && m_config.allow_escape) {
			const int k = static_cast<QKeyEvent *>(e)->key();
			if (k == Qt::Key_Escape || k == Qt::Key_F11) {
				exit();
				return true;
			}
		}
		// **Somebody is at the page.** The engine's own widget takes what it
		// is given, so none of this reached the stage, and a visitor who was
		// clicking and scrolling was sent home in the middle of it (measured,
		// 2026-12-17). Not counted where input is off: it is not used then.
		if (m_config.disable_input)
			return true;
		reset_idle_timer();
		return QObject::eventFilter(obj, e);
	}

	switch (e->type()) {
		case QEvent::Resize:
			relayout();
			break;
		case QEvent::KeyPress: {
			// **F11 as well as Esc, because the stage is a window of its own.**
			// F11 is the shell's action and the shell is hidden while this is
			// up, so the key it is bound to reaches nothing at all -- the way
			// in stopped being the way out. Handled here, where the key
			// actually arrives.
			// F here and not above: this half sees a key only once the page
			// has let it go, so a player's own F and a letter typed into a
			// field are left to the page.
			const auto *ke = static_cast<QKeyEvent *>(e);
			const int k = ke->key();
			const bool f = m_config.exit_on_f && k == Qt::Key_F &&
			               !(ke->modifiers() & ~Qt::KeypadModifier);
			const bool leaving = k == Qt::Key_Escape || k == Qt::Key_F11 || f;
			if (m_config.allow_escape && leaving) {
				exit();
				return true;
			}
			if (!m_config.disable_input)
				reset_idle_timer();
			break;
		}
		case QEvent::MouseMove:
		case QEvent::MouseButtonPress:
			if (!m_config.disable_input)
				reset_idle_timer();
			break;
		// Back in front: the keys go to the page again, so Esc reaches the
		// application's filter above from a widget in the stage.
		case QEvent::WindowActivate:
			if (m_view && m_view->widget())
				m_view->widget()->setFocus(Qt::ActiveWindowFocusReason);
			break;
		default:
			break;
	}
	return QObject::eventFilter(obj, e);
}
