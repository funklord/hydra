#include "kiosk.h"

#include "kiosk_controller.h"
#include "kiosk_mode.h"
#include "main_window.h"
#include "settings_dialog.h"
#include "settings_ui.h"
#include "web_view_backend.h"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStatusBar>
#include <QVBoxLayout>

using namespace settings_ui;

// Kiosk mode's whole footprint in the window (Kconfig KIOSK). The window
// knows only the boundary in kiosk.h; what this needs of the window's
// insides -- its stack of pages, its placeholder, its page fullscreen -- it
// reaches as a friend, rather than the window growing a public surface that
// exists for one component.

kiosk_mode::kiosk_mode(main_window *window, QMenu *view_menu)
    : QObject(window), m_window(window) {
	m_action = view_menu->addAction(tr("&Kiosk Mode"), QKeySequence(Qt::Key_F11),
	                                this, &kiosk_mode::toggle);
	m_action->setObjectName("kiosk_action");
	m_action->setCheckable(true);
	refresh_tip();
}

bool kiosk_mode::active() const {
	return m_controller && m_controller->active();
}

web_view_backend *kiosk_mode::view() const {
	return m_controller ? m_controller->view() : nullptr;
}

void kiosk_mode::leave() {
	if (active()) {
		qInfo("kiosk: leaving, for the window's teardown or final save");
		m_controller->exit();
	}
}

// Keeps the menu entry's status tip honest about how to get out. **It said
// "Esc returns" unconditionally**, and both Esc and F11 are gated on the saved
// `allow_escape` -- whose own settings row warns that turning it off may leave
// "no way out except ending the process". The menu was promising the opposite
// of that, in the status bar, at the moment somebody was deciding whether to
// press it.
void kiosk_mode::refresh_tip() {
	// Read rather than remembered: the setting can change in the dialog while
	// this window is open, and a second copy of it here would be a second
	// thing to keep right.
	m_action->setStatusTip(
	    settings_store::kiosk().allow_escape
	      ? tr("Fullscreen chrome-less presentation; Esc returns")
	      : tr("Fullscreen chrome-less presentation — Esc is "
	           "turned off for this screen, so there may be no "
	           "way out except ending the process"));
}

void kiosk_mode::build_controller() {
	m_controller = new kiosk_controller(this);
	// Forgetting between kiosk sessions is profile-wide work, and the
	// factory is what owns the profile. Without this the controller can
	// only warn that it was asked to forget and had nothing to ask.
	m_controller->set_view_factory(m_window->m_factory);
	connect(m_controller, &kiosk_controller::session_forgotten, m_window,
	        &main_window::forget_shell_caches);
	// Coming back from kiosk: put the view on screen again and resync the
	// menu check, which also covers Esc exiting without going through here.
	connect(m_controller, &kiosk_controller::left, this, &kiosk_mode::came_back);
}

void kiosk_mode::came_back() {
	// **Not `m_controller->view()`, which is already null here.** `exit()`
	// clears its view before emitting this, so asking the controller what
	// came back always answered nothing and the whole restore below was
	// skipped: the widget never became a stack page again, so the shown tab
	// and the selected row disagreed.
	//
	// So this remembers what it handed over. It is the only side that still
	// knows.
	web_view_backend *back = m_handed;
	m_handed = nullptr;
	main_window *w = m_window;
	if (back) {
		// **addWidget, not the setParent() `exit()` already did.**
		// Re-parenting to a QStackedWidget makes a widget its child and not
		// one of its pages, so `currentWidget()` can never return it and
		// `current_view()` cannot see it.
		w->m_stack->addWidget(back->widget());
		qInfo("kiosk: left; the page is back in the window");
	} else {
		qInfo("kiosk: left with no page to give back");
	}
	m_action->setChecked(false);
	w->show();
	// The view that came back, not `current_view()` -- that reads the
	// stack's current widget, so asking it here sets the current widget to
	// itself and changes nothing.
	if (back)
		w->m_stack->setCurrentWidget(back->widget());
	else if (web_view_backend *v = w->current_view())
		w->m_stack->setCurrentWidget(v->widget());
	w->sync_page_context();
	w->update_navigation();
	w->update_status();
}

void kiosk_mode::toggle() {
	main_window *w = m_window;
	// F11 also ends a page's own fullscreen, which is the key people reach
	// for; it is not kiosk mode and never was entered through it.
	if (w->m_fs_in_place) {
		qInfo("kiosk: F11 during a page's fullscreen ends that instead");
		m_action->setChecked(false);
		w->leave_page_fullscreen(true);
		return;
	}
	if (!m_controller)
		build_controller();

	if (m_controller->active()) {
		qInfo("kiosk: leaving on request");
		m_controller->exit();
		return;
	}

	w->close_beside(/*keep_active=*/true);   // one page fills the screen
	web_view_backend *v = w->current_view();
	if (!v) {
		qInfo("kiosk: not entered, no open tab to show");
		w->m_status->showMessage(tr("Kiosk mode needs an open tab"), 4000);
		m_action->setChecked(false);
		return;
	}

	// Saved settings, not the controller's compiled-in defaults: this is the
	// whole difference between the kiosk page existing and mattering.
	kiosk_config c = settings_store::kiosk();
	// A configured home wins, because someone who set one meant it for exactly
	// this. With none, the tab you were on is the sensible thing to show and is
	// what it has always done.
	if (!c.home.isValid() || c.home.toString().isEmpty())
		c.home = v->url();
	m_controller->set_config(c);

	// **The placeholder in front first, then the page out.** Taking the
	// current page out of the stack makes the stack show another, so another
	// tab's page was shown, and hidden again a moment later when the window
	// went: on Android its WebView put up and taken down (hydra.view trace,
	// emulator, 2026-12-12), and a page shown is a page whose paused media
	// may play again.
	w->m_stack->setCurrentWidget(w->m_placeholder);
	w->m_stack->removeWidget(v->widget());   // the controller takes it from here
	m_handed = v;                            // the only record of what to restore
	if (m_controller->enter(v, w->m_stack)) {
		qInfo("kiosk: entered, home %s, escape %s",
		      qPrintable(c.home.toString()), c.allow_escape ? "allowed" : "locked");
		m_action->setChecked(true);
		w->hide();                           // the stage is its own fullscreen window
	} else {
		qWarning("kiosk: the stage refused the page; it stays in the window");
		m_handed = nullptr;
		w->m_stack->addWidget(v->widget());
		w->m_stack->setCurrentWidget(v->widget());
		m_action->setChecked(false);
	}
}

kiosk_mode *kiosk_attach(main_window *window, QMenu *view_menu) {
	return new kiosk_mode(window, view_menu);
}

bool kiosk_active(const kiosk_mode *kiosk) {
	return kiosk && kiosk->active();
}

bool kiosk_presents(const kiosk_mode *kiosk, const web_view_backend *view) {
	return kiosk && kiosk->active() && kiosk->view() == view;
}

void kiosk_leave(kiosk_mode *kiosk) {
	if (kiosk)
		kiosk->leave();
}

bool kiosk_back(kiosk_mode *kiosk) {
	if (!kiosk_active(kiosk))
		return false;
	if (settings_store::kiosk().allow_escape) {
		qInfo("kiosk: Back leaves");
		kiosk->toggle();
	} else {
		qInfo("kiosk: Back taken and ignored, the kiosk is locked");
	}
	return true;
}

void kiosk_settings_changed(kiosk_mode *kiosk) {
	if (kiosk)
		kiosk->refresh_tip();
}

namespace {

// The settings page (Settings > Kiosk): what kiosk mode shows and how.
class kiosk_page : public QWidget {
	Q_DECLARE_TR_FUNCTIONS(kiosk_page)
public:
	kiosk_page();
	void load(const kiosk_config &c);
	kiosk_config chosen() const;

private:
	QLineEdit *m_home   = nullptr;
	QSpinBox  *m_w      = nullptr;
	QSpinBox  *m_h      = nullptr;
	QComboBox *m_scale  = nullptr;
	QComboBox *m_fit    = nullptr;
	QComboBox *m_align  = nullptr;
	QCheckBox *m_cursor = nullptr;
	QSpinBox  *m_idle   = nullptr;
	QCheckBox *m_dog    = nullptr;
	QCheckBox *m_escape = nullptr;
	QCheckBox *m_clear  = nullptr;
	QCheckBox *m_no_input = nullptr;
};

kiosk_page::kiosk_page() {
	setObjectName("page_kiosk");
	auto *v = new QVBoxLayout(this);
	auto *intro = new QLabel(
	  tr("Kiosk mode (View → Kiosk Mode, F11) shows one page fullscreen with no "
	  "browser controls, for a screen left showing it — a display, a shop "
	  "counter. This is what it shows and how."), this);
	intro->setWordWrap(true);
	v->addWidget(intro);

	v->addWidget(section_heading(tr("What it shows"), this));

	m_home = new QLineEdit(this);
	m_home->setObjectName("kiosk_home");
	m_home->setPlaceholderText(tr("Empty: the tab you were on"));
	v->addWidget(settings_row(
	  tr("Home page"),
	  tr("Where kiosk mode starts, and where it returns to when left alone."),
	  m_home, this, /*wide=*/true));

	m_idle = new QSpinBox(this);
	m_idle->setRange(0, 86400);
	m_idle->setSuffix(tr(" s"));
	m_idle->setSpecialValueText(tr("never"));
	v->addWidget(settings_row(
	  tr("Return home when idle"),
	  tr("How long an abandoned session sits before it walks back to the home "
	  "page. Never means never."),
	  m_idle, this));

	v->addWidget(section_heading(tr("How it is scaled"), this));

	m_scale = new QComboBox(this);
	// Short names, so the choice shows whole in its box; what each does is
	// the description under it (2026-12-11: "Reflow -- one zoom factor, th"
	// was all a new user saw).
	m_scale->addItem(tr("Reflow"), int(scale_mode::reflow));
	m_scale->addItem(tr("None (cropped)"), int(scale_mode::none));
	m_scale->addItem(tr("Geometric"), int(scale_mode::geometric));
	m_scale->setObjectName("kiosk_scale");
	// **A combo's minimum width is its longest item**, and the longest here
	// was "Geometric -- exact transform (test on the target GPU)" until the
	// items took short names (2026-12-11). That one line made this page 439
	// pixels wide at minimum, which is why the settings
	// window would not fit a phone and why its text came out clipped -- the
	// page overflowed the scroll area it sits in and had to be scrolled
	// sideways to read.
	//
	// Costs the desktop nothing: this is a `wide` row, so the control is given
	// a share of the width by the layout's stretch rather than by its own size
	// hint. Lowering the hint changes what it will *accept*, not what it gets.
	// Kept with the short names, against a long one coming back: twelve
	// characters show what is selected, and the description says what each
	// one does.
	m_scale->setSizeAdjustPolicy(
	  QComboBox::AdjustToMinimumContentsLengthWithIcon);
	m_scale->setMinimumContentsLength(12);
	v->addWidget(settings_row(
	  tr("Scaling"),
	  tr("Reflow re-lays the page out at a zoom factor and is the robust choice. "
	  "None shows it at its own size, cropped to the screen. Geometric transforms the pixels exactly, and is the one that has "
	  "historically rendered black on some GPUs — try it on the hardware you "
	  "will deploy on."),
	  m_scale, this, /*wide=*/true));

	m_fit = new QComboBox(this);
	m_fit->addItem(tr("Contain"), int(fit_mode::contain));
	m_fit->addItem(tr("Cover"), int(fit_mode::cover));
	m_fit->addItem(tr("Stretch"), int(fit_mode::stretch));
	m_fit->addItem(tr("Actual size"), int(fit_mode::actual));
	m_fit->setObjectName("kiosk_fit");
	v->addWidget(settings_row(
	  tr("Fit"),
	  tr("How the design size meets the screen — the same words CSS uses. Not "
	  "every pair means something: reflow cannot stretch, because one zoom "
	  "factor cannot scale the axes independently, so it approximates with "
	  "cover rather than pretending."),
	  m_fit, this));

	// **It means something under two of the three scaling modes, and not the
	// default one.** This comment used to say it "only means anything under
	// Cover" and cite `aligned_rect` as the proof that the controller honoured
	// it -- and `aligned_rect` is called from the `scale_mode::none` branch,
	// which has nothing to do with Cover. Read rather than recalled:
	//
	//     scale_mode::none       aligned_rect(design, stage, alignment)
	//     scale_mode::geometric  m_gview->setAlignment(alignment)
	//     scale_mode::reflow     never reads alignment at all
	//
	// So the question it answers -- keep the top of a poster, keep the bottom
	// of a departure board -- is a real one, and it is asked of the crop modes
	// rather than of `fit`. Under Reflow the viewport is the whole stage and
	// the page is laid out into it by the engine, so there is no design
	// rectangle to place.
	//
	// Nine positions rather than two combos: it is one decision, and a grid of
	// names is how every tool that has this setting spells it.
	m_align = new QComboBox(this);
	m_align->setObjectName("kiosk_align");
	struct { const char *name; int h; int v; } spots[] = {
		{ QT_TR_NOOP("Top left"),      0, 0 }, { QT_TR_NOOP("Top"),     1, 0 }, { QT_TR_NOOP("Top right"),     2, 0 },
		{ QT_TR_NOOP("Left"),          0, 1 }, { QT_TR_NOOP("Centre"),  1, 1 }, { QT_TR_NOOP("Right"),         2, 1 },
		{ QT_TR_NOOP("Bottom left"),   0, 2 }, { QT_TR_NOOP("Bottom"),  1, 2 }, { QT_TR_NOOP("Bottom right"),  2, 2 },
	};
	for (const auto &sp : spots)
		m_align->addItem(tr(sp.name), sp.h * 3 + sp.v);
	v->addWidget(settings_row(
	  tr("Anchor"),
	  tr("Where the design sits on a screen it does not fill, and which edges go "
	  "when it is larger than the screen. Applies to the two scaling modes "
	  "that place a design rectangle — No scaling and Geometric. Reflow lays "
	  "the page into the whole screen, so there is nothing to anchor."),
	  m_align, this));

	m_w = new QSpinBox(this);
	m_w->setRange(0, 16384);
	m_w->setSpecialValueText(tr("screen"));
	m_h = new QSpinBox(this);
	m_h->setRange(0, 16384);
	m_h->setSpecialValueText(tr("screen"));
	auto *size_pair = new QWidget(this);
	auto *sh = new QHBoxLayout(size_pair);
	sh->setContentsMargins(0, 0, 0, 0);
	sh->addWidget(m_w);
	sh->addWidget(new QLabel("×", size_pair));
	sh->addWidget(m_h);
	v->addWidget(settings_row(
	  tr("Design size"),
	  tr("The size the page was built for. Leave both on \"screen\" to use "
	  "whatever display it ends up on."),
	  size_pair, this));

	v->addWidget(section_heading(tr("Running unattended"), this));

	m_cursor = new QCheckBox(this);
	v->addWidget(settings_row(tr("Hide the mouse pointer"),
	                           tr("There is usually no mouse on a kiosk, and a "
	                           "stationary cursor on a display looks like a "
	                           "fault."), m_cursor, this));
	m_dog = new QCheckBox(this);
	v->addWidget(settings_row(tr("Reload if the page's process dies"),
	                           tr("A renderer crash leaves a blank screen that "
	                           "nobody is there to notice."), m_dog, this));
	m_escape = new QCheckBox(this);
	m_escape->setObjectName("kiosk_escape");
	v->addWidget(settings_row(
	  tr("Esc leaves kiosk mode"),
	  tr("Turning this off locks the screen down: Esc and F11 will not leave, and "
	  "on a machine with no keyboard shortcut left there may be no way out "
	  "except ending the process. It is here because unattended displays need "
	  "it — not because it is a normal thing to switch on."),
	  m_escape, this));

	m_no_input = new QCheckBox(this);
	m_no_input->setObjectName("kiosk_no_input");
	v->addWidget(settings_row(
	  tr("Only to look at"),
	  tr("Clicks, touches, keys and scrolling do not reach the page: for a sign or a departure board, where a passing "
	     "hand should change nothing. Esc still leaves, unless that is turned off above."),
	  m_no_input, this));

	m_clear = new QCheckBox(this);
	m_clear->setObjectName("kiosk_clear");
	v->addWidget(settings_row(
	  tr("Forget the session between visitors"),
	  tr("Kiosk shows a tab from the ordinary browser, in the ordinary profile, "
	  "so without this the last person's cookies and logins are still there "
	  "for the next one — returning to the home page resets the navigation "
	  "and nothing else. Switching it on clears cookies, cached files and "
	  "visited links when kiosk starts, each time it returns home after "
	  "being left alone, and when it is left. Those are Hydra's own cookies, "
	  "not a copy: your logins go too, which is why it is off unless you ask "
	  "for it. It does not apply when a page asks for fullscreen."),
	  m_clear, this));

	v->addStretch(1);
	load(settings_store::kiosk());
}

void kiosk_page::load(const kiosk_config &c) {
	put_value(m_home, c.home.toString());
	m_w->setValue(c.design_size.isValid() ? c.design_size.width() : 0);
	m_h->setValue(c.design_size.isValid() ? c.design_size.height() : 0);
	m_scale->setCurrentIndex(m_scale->findData(int(c.scale)));
	m_fit->setCurrentIndex(m_fit->findData(int(c.fit)));
	const int h_align = c.alignment.testFlag(Qt::AlignLeft) ? 0
	                   : c.alignment.testFlag(Qt::AlignRight) ? 2 : 1;
	const int v_align = c.alignment.testFlag(Qt::AlignTop) ? 0
	                   : c.alignment.testFlag(Qt::AlignBottom) ? 2 : 1;
	m_align->setCurrentIndex(m_align->findData(h_align * 3 + v_align));
	m_cursor->setChecked(c.hide_cursor);
	m_idle->setValue(c.idle_reset_seconds);
	m_dog->setChecked(c.watchdog);
	m_escape->setChecked(c.allow_escape);
	m_no_input->setChecked(c.disable_input);
	m_clear->setChecked(c.clear_between_sessions);
}

kiosk_config kiosk_page::chosen() const {
	kiosk_config c;
	c.home = QUrl(m_home->text().trimmed());
	if (m_w->value() > 0 && m_h->value() > 0)
		c.design_size = QSize(m_w->value(), m_h->value());
	c.scale = static_cast<scale_mode>(m_scale->currentData().toInt());
	c.fit = static_cast<fit_mode>(m_fit->currentData().toInt());
	const int packed = m_align->currentData().toInt();
	static const Qt::Alignment hs[] = { Qt::AlignLeft, Qt::AlignHCenter,
	                                     Qt::AlignRight };
	static const Qt::Alignment vs[] = { Qt::AlignTop, Qt::AlignVCenter,
	                                     Qt::AlignBottom };
	c.alignment = hs[qBound(0, packed / 3, 2)] | vs[qBound(0, packed % 3, 2)];
	c.hide_cursor = m_cursor->isChecked();
	c.idle_reset_seconds = m_idle->value();
	c.watchdog = m_dog->isChecked();
	c.allow_escape = m_escape->isChecked();
	c.disable_input = m_no_input->isChecked();
	c.clear_between_sessions = m_clear->isChecked();
	return c;
}

}  // namespace

QWidget *kiosk_settings_page() {
	return new kiosk_page;
}

void kiosk_settings_apply(QWidget *page) {
	if (auto *k = dynamic_cast<kiosk_page *>(page))
		settings_store::set_kiosk(k->chosen());
}

void kiosk_settings_defaults(QWidget *page) {
	// The struct's own initialisers are the defaults -- the alignment's
	// centre included, so restoring the page leaves no control at whatever it
	// happened to hold.
	if (auto *k = dynamic_cast<kiosk_page *>(page))
		k->load(kiosk_config());
}
