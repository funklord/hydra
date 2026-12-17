#pragma once

// QPointer needs its target types complete wherever this header is included,
// so these are real includes rather than forward declarations.
#include "kiosk_config.h"
#include "web_view_backend.h"

#include <QObject>
#include <QPointer>
#include <QSize>
#include <QUrl>
#include <QWidget>
#include <Qt>

class QTimer;
class QGraphicsScene;
class QGraphicsView;
class QGraphicsProxyWidget;
class web_view_factory;

// Kiosk mode: a presentation mode plus a policy preset, not a new engine
// (architecture doc sec 8).
//
// The view's widget is reparented into a frameless fullscreen stage of our own
// for the duration, which is what makes "strip all chrome" free -- the stage has
// none to strip -- and gives crop-via-clip somewhere to clip against. On exit the
// widget goes back where it came from.
//
// How scale and fit combine, since not every pair is meaningful:
//
//   reflow    + contain/cover/actual : one zoom factor, viewport fills the
//                                      stage, page reflows. Nothing overflows,
//                                      so alignment does not apply.
//   reflow    + stretch              : not representable -- a single zoom factor
//                                      cannot scale axes independently. Falls
//                                      back to cover and says so.
//   none      + any                  : viewport is the design size, positioned
//                                      by alignment, overflow clipped by the
//                                      stage. This is the robust crop path.
//   geometric + any                  : exact per-axis transform, including
//                                      stretch. Historically fragile -- see
//                                      sec 8.3; may render black on some GPUs, so
//                                      it stays opt-in and wants testing on the
//                                      target hardware.
class kiosk_controller : public QObject {
	Q_OBJECT
public:
	explicit kiosk_controller(QObject *parent = nullptr);
	~kiosk_controller() override;

	const kiosk_config &config() const { return m_config; }
	void set_config(const kiosk_config &c);

	// Where `clear_between_sessions` sends its work. The controller never
	// makes a view -- it borrows one -- so the factory is here only because
	// the stores it clears are profile-wide and the factory is the one thing
	// in the shell that owns them (architecture doc sec 19.2 keeps the engine
	// type out of this header).
	//
	// **Without it, clearing says so instead of pretending.** A kiosk
	// configured to forget and quietly not forgetting is worse than one that
	// never claimed to.
	void set_view_factory(web_view_factory *factory) { m_factory = factory; }

	bool active() const { return m_stage != nullptr; }
	web_view_backend *view() const { return m_view; }

	// Takes the view's widget for the duration. `restore_to` is where the
	// widget is handed back on exit; nullptr means "just reparent to nothing".
	bool enter(web_view_backend *view, QWidget *restore_to);
	void exit();

signals:
	void entered();
	void left();
	// **Fired every time a session is actually forgotten, which is three
	// moments and only one of them is `left`.** `forget_session` runs on
	// entering, on the idle timer and on leaving; the idle one is the moment
	// an unattended screen actually resets between two people, and nothing
	// could hear it. The shell holds caches no backend knows about -- the
	// per-session permission answers above all -- and this is how it is told
	// to drop them.
	void session_forgotten();

protected:
	bool eventFilter(QObject *obj, QEvent *e) override;

private:
	void relayout();
	void reset_idle_timer();
	void set_cursor_hidden(bool hidden);
	bool on_stage(const QWidget *w) const;
	void teardown_geometric();
	// `why` names the moment -- entering, idle, leaving -- so a log line from
	// an unattended screen says which of the three fired.
	void forget_session(const char *why);

	kiosk_config m_config;
	web_view_factory *m_factory = nullptr;   // injected, not owned
	// QPointer throughout: teardown can be driven by the shell being destroyed
	// while a session is live, in which case the widgets we borrowed may
	// already be gone by the time exit() runs.
	QPointer<web_view_backend> m_view;
	QPointer<QWidget>          m_stage;
	QPointer<QWidget>          m_restore_to;
	QTimer                    *m_idle_timer = nullptr;
	// Whether this session pinned the screen, so leaving unpins only then.
	bool m_pinned = false;
	bool m_cursor_hidden = false;   // ours to give back, and only then

	// Geometric-scale path only.
	QGraphicsScene       *m_scene = nullptr;
	QGraphicsView        *m_gview = nullptr;
	QGraphicsProxyWidget *m_proxy = nullptr;
};
