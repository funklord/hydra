// Turning the phone, and opening the fold (architecture doc sec 8 / sec 19).
//
// Both reach the app as one thing: a window that changed shape. Nothing else
// happens. `android/AndroidManifest.xml` declares
// `orientation|uiMode|screenLayout|screenSize|smallestScreenSize|density` and
// more in `configChanges`, so Android RESIZES the window instead of destroying
// and recreating the activity -- there is no save, no restore, and nothing is
// serialised, because nothing is torn down. That is what keeps a rotation from
// costing the user anything, and it is also why the only signal is a resize
// that something has to be listening for.
//
// **That sentence was a claim about a file nothing here opens, and every
// check below rested on it.** Delete `orientation` from the manifest and
// Android recreates the activity; this file resizes a desktop window and
// passes exactly as it does now. `make style` runs `tool/manifest_check.py`,
// which fails when any of the four the design needs is missing -- so the
// premise is checked where it lives rather than asserted here in prose.
//
// `main_window::update_layout_mode` is that listener, and until this file
// nothing in the tree exercised it. The branch it takes reparents `m_sidebar`
// out of the splitter and onto the window, shows `m_drawer_action`, and
// rewrites the empty-page text -- three things one edit away from silently
// regressing, on a code path no suite ran.
//
// WHAT THIS ASSERTS, AND WHY IT IS NOT THE OBVIOUS THING. It asserts the
// widget POINTERS across the shapes, not the values in them. A sidebar that
// was destroyed and rebuilt would look identical from the outside and would
// have thrown away the tree's selection, its scroll position and every open
// branch. Values survive a rebuild that restores them; pointers do not.
//
// It also asserts that the drawer mode actually CHANGES, so a resize that
// never reached the window fails here rather than reporting cheerfully that
// nothing was lost.
//
// The sizes are a foldable's, in logical pixels: 360x800 and 800x360 folded,
// 674x841 and 841x674 open. A desktop window dragged between those sizes is
// the same event, which is why none of this needs a device.
#include <functional>
#include "downloads_dialog.h"
#include "cosmetic_filters.h"
#include "ai.h"
#include "main_window.h"
#include "ytdlp_updater.h"
#include "media_dialog.h"
#include "player_launcher.h"
#include "engine_download_source.h"
#include "downloads_dialog.h"
#include "qtkit/qtkit_desktop_notifier.h"
#include "memory_pressure.h"
#include "torrent_download_source.h"
#include "session_mirror.h"
#include "settings_dialog.h"
#include <QFocusEvent>
#include "address_input.h"
#include "find_bar.h"
#include "filter_dialog.h"
#include <QPlainTextEdit>
#include "filter_signals.h"
#include "filter_list.h"
#include "ai_provider.h"
#include "site_rules.h"
#include "kiosk_controller.h"
#include "kiosk_mode.h"
#include "tab_tree_view.h"
#include "tab_tree_model.h"
#include "download_manager.h"
#include "fake_download_source.h"
#include "node.h"
#include "tree_sort_proxy.h"
#include "policy_engine.h"
#include "site_policy_dialog.h"

#include <QComboBox>
#include <QPointer>
#include <QStackedWidget>
#include <QTemporaryDir>
#include <QStandardItemModel>
#include "consent_blocker.h"
#include "network_rules.h"
#include "consent_dialog.h"
#include "annoyance_log.h"
#include "autofill_controller.h"
#include "element_picker.h"
#include "antiadblock_watch.h"
#include "extractor_signals.h"
#include "media_detector.h"
#include "mse_tap.h"
#include "state_store.h"
#include "request_filter.h"
#include "web_view_backend.h"
#include "web_view_factory.h"
#include "local_proxy.h"

#include <QAction>
#include <QApplication>
#include <QDateTime>
#include <QNetworkCookie>
#include <QSettings>
#include <QMouseEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QImage>
#include <cmath>
#include <QScrollBar>
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QCheckBox>
#include <QMessageBox>
#include <QPushButton>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QEventLoop>
#include <QFile>
#include <QLabel>
#include <QHash>
#include <QTest>
#include <QHeaderView>
#include <QToolBar>
#include <QWidgetAction>
#include <QMenu>
#include <QToolButton>
#include <QSignalSpy>
#include <QLayout>
#include <QListWidget>
#include <QLineEdit>
#include <QDialog>
#include <QSplitter>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTimer>
#include <cstdio>
#include <csignal>
#include <sys/resource.h>
#include <unistd.h>   // geteuid, for the check root cannot fail

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const QString &w) {
	if (ok) { ++g_pass; std::printf("  ok    %s\n", qPrintable(w)); }
	else    { ++g_fail; std::printf("  FAIL  %s\n", qPrintable(w)); }
}
static void section(const char *n) { std::printf("\n== %s ==\n", n); }
// Counts the Show events a widget gets: a page put on screen.
class show_count : public QObject {
public:
	int shows = 0;
	bool eventFilter(QObject *, QEvent *e) override {
		if (e->type() == QEvent::Show)
			++shows;
		return false;
	}
};

static void spin(int ms) {
	QEventLoop l;
	QTimer::singleShot(ms, &l, &QEventLoop::quit);
	l.exec();
}

// A view that is only a widget. Copied from `test_kiosk.cpp` rather than
// shared: the two files want the double for opposite reasons -- kiosk borrows
// the widget and must give it back, this one never opens a tab at all -- and a
// header holding both would have to grow whichever of them changed first.
// A provider that answers on the next turn of the event loop and really stops
// when told to. **The guard matters more than the counter**: a stub that keeps
// answering after `cancel` would let the check below pass for a dialog that
// cancels and for one that does not.
// **No `Q_OBJECT`, deliberately.** It declares no signal of its own -- it
// emits `ai_provider`'s -- so it needs no metaobject, and asking for one in a
// test source that nothing mocs is an undefined vtable at link time.
class stub_ai : public ai_provider {
public:
	// A rule that really parses, so a stale reply shows up as a *row*
	// rather than as a status line -- a positive observable, since "the
	// status did not change" is far too easy to satisfy by accident.
	QString reply = "||ads.example.com^";
	int cancelled = 0;
	QString name() const override { return "Stub"; }
	bool available() const override { return true; }
	bool is_external() const override { return false; }
	void send(const QString &, const QString &) override {
		m_live = true;
		QTimer::singleShot(0, this, [this] {
			if (m_live)
				emit finished(reply);
		});
	}
	void cancel() override {
		++cancelled;
		m_live = false;
	}

private:
	bool m_live = false;
};

// Where captured qWarning output lands. File scope because
// `qInstallMessageHandler` takes a function pointer, which a capturing
// lambda cannot become.
static QStringList g_captured;

class fake_view : public web_view_backend {
public:
	explicit fake_view(QWidget *parent = nullptr) : web_view_backend(nullptr) {
		m_widget = new QLabel("page", parent);
		setParent(m_widget);
	}
	// Whether the page has somewhere to go back to; the base says always.
	bool history = true;
	bool can_go_back() const override { return history; }

	QWidget *widget() override { return m_widget; }
	QUrl url() const override { return m_url; }
	void load(const QUrl &u) override { m_url = u; }

	// Announce a navigation the way a real backend does. A signal cannot be
	// emitted from outside its class, so the fake offers the door.
	void navigated_to(const QUrl &u) { m_url = u; emit url_changed(u); }
	// And the end of that load, which is what queues the tab's history.
	void finished_loading(bool ok = true) { emit load_finished(ok); }
	// The same door for a window request. Returns whatever the shell offered
	// to adopt, which is null when it declined to make one.
	web_view_backend *asked_new_window(const QUrl &u, bool user_initiated,
	                                    bool background = false) {
		web_view_backend *adopt = nullptr;
		emit new_window_requested(u, user_initiated, background, &adopt);
		return adopt;
	}
	void back() override {}
	void forward() override {}
	// **Counted, where `reload_bypass_cache` below has always been.** The note
	// there distinguishes the two and only the cache-bypassing one was
	// observable, so every claim in the shell that rests on a plain reload --
	// and the ads escape hatch rests on one -- had nothing checking it.
	int  reloads = 0;
	void reload() override { ++reloads; }
	// Recorded, for the reason the others are: proves the shell asked for a
	// cache-bypassing reload specifically, not a plain one.
	int  reload_bypassed = 0;
	void reload_bypass_cache() override { ++reload_bypassed; }
	// Recorded rather than dropped, so a test can ask what the shell actually
	// derived from the policy. It was discarded here, which meant nothing in
	// the suite could see `apply_policy`'s output at all.
	view_settings last_settings;
	int settings_applied = 0;
	void apply_settings(const view_settings &s) override {
		last_settings = s;
		++settings_applied;
	}
	// **Kept, not dropped**, for the reason the note under `last_settings`
	// gives about a no-op setter: a shell that installs a decider nothing can
	// reach is a shell whose permission answers no test can ask about, and
	// "refused silently" is exactly the failure that path exists to prevent.
	permission_decider perm_decider;
	void set_permission_decider(permission_decider fn) override {
		perm_decider = std::move(fn);
	}
	void set_capture_chooser(capture_chooser) override {}
	// Recorded and answered, for the reason `last_settings` is: a no-op setter
	// with a base-class getter means the shell can be asked what it decided
	// and always hear 1.0, so a zoom carried into the wrong tab is invisible.
	double zoom = 1.0;
	void   set_zoom_factor(double f) override { zoom = f; }
	double zoom_factor() const override { return zoom; }
	// Recorded, for the same reason `last_settings` is: a no-op injector means
	// the shell can arm and disarm a page script and the suite cannot see
	// either. Replace-by-name here mirrors what both real backends do, so what
	// the test reads is the set a page would end up running.
	QStringList scripts;
	void inject_script(const QString &n, const QString &, bool) override {
		if (!scripts.contains(n)) scripts << n;
	}
	void inject_main_world_script(const QString &n, const QString &) override {
		if (!scripts.contains(n)) scripts << n;
	}
	// Counted as well as applied, because with no scriptlets loaded an
	// injection pass only REMOVES -- and removing a name that was never
	// added leaves `scripts` identical, so the pass is invisible. The count
	// is what makes "did the reload run" answerable at all.
	int  script_removals = 0;
	void remove_script(const QString &n) override {
		++script_removals;
		scripts.removeAll(n);
	}
	// Recorded, for the reason `scripts` is: a no-op setter meant nothing in
	// the suite could ask which object a view was handed, and the fault this
	// caught was every view being handed the same one.
	QHash<QString, QObject *> bridges;
	void set_script_bridge(QObject *o, const QString &n) override {
		bridges.insert(n, o);
	}
	// **Both halves controllable, and both defaulting to what they used to
	// return.** A backend that cannot restore answers false, which is what
	// this fake has always said -- and until the caller read that answer,
	// nothing could tell a refused blob from a restored one.
	QByteArray m_state_blob;
	QByteArray save_state() const override { return m_state_blob; }
	bool       m_restore_ok = false;
	QByteArray restored_with;
	bool restore_state(const QByteArray &b) override {
		restored_with = b;
		return m_restore_ok;
	}
	// Recorded, for the reason the others are: the base find_text discards its
	// arguments, so nothing could see whether the bar's Match case flag reaches
	// the backend.
	QString last_find;
	bool    last_find_case = false;
	void find_text(const QString &t, bool, bool, bool case_sensitive) override {
		last_find = t;
		last_find_case = case_sensitive;
		emit find_result(0, 0);
	}
	// Recorded and answered, for the reason the others are: a no-op setter
	// with the base getter means the shell can mute a tab and the suite
	// hears the base-class false, so a toggle that never reaches the view
	// looks exactly like one that works. can_mute is true so the action is
	// live, matching a desktop backend.
	bool muted = false;
	void set_muted(bool m) override { muted = m; }
	bool is_muted() const override { return muted; }
	bool can_mute() const override { return true; }

	// Recorded for the same reason the others are: a no-op save over the
	// base-class can_save_page false would let a menu entry that never
	// reaches the view look exactly like one that works.
	int  saved = 0;
	void save_page() override { ++saved; }
	bool can_save_page() const override { return true; }

	// Reader mode's two calls: the extractor's answer is whatever the test
	// sets, and what the window shows is recorded rather than rendered.
	QString probe_answer;
	void run_probe(const QString &, std::function<void(const QString &)> done) override {
		done(probe_answer);
	}
	QString shown_html;
	QUrl    shown_base;
	int     shows = 0;
	void show_html(const QString &h, const QUrl &b) override {
		shown_html = h;
		shown_base = b;
		++shows;
	}
	bool can_show_html() const override { return true; }

	QLabel *m_widget = nullptr;
	QUrl    m_url;
};

// The seam sec 19.2 exists for: the shell holds the interface, so a suite can
// build the whole window without an engine behind it.
// An updater that brings a newer yt-dlp, or says there is none, with no
// network: what a failed lookup does with either is what is under test.
class failing_updater : public ytdlp_updater {
public:
	using ytdlp_updater::ytdlp_updater;
	bool brings_one = false, may_check = true;
	int asked = 0;
	bool check_after_failure() override {
		++asked;
		if (may_check)
			QTimer::singleShot(50, this, [this] { emit finished(true, brings_one, "a suite's answer"); });
		return may_check;
	}
};

class fake_factory : public web_view_factory {
public:
	// **Armed on the factory, not the view.** `open_node` builds the view and
	// offers it the blob in one call, so a test cannot reach the view in
	// between -- the answer has to be decided before it exists.
	bool restore_ok = false;
	QList<fake_view *> views;
	bool push = false;   // what the window last said about push (#web-push)
	void set_push_enabled(bool on) override { push = on; }
	bool push_enabled() const override { return push; }
	web_view_backend *create_view(QWidget *parent) override {
		++made;
		auto *v = new fake_view(parent);
		v->m_restore_ok = restore_ok;
		views << v;
		// **Only the views still alive.** The window builds one view in its
		// constructor and drops it (the warm-up that keeps X from unmapping
		// the window on the first tab), and a list that kept it had every
		// loop over `views` reading a freed object -- ASan found the reload
		// check summing a counter out of freed memory.
		QObject::connect(v, &QObject::destroyed, [this, v] { views.removeAll(v); });
		return v;
	}
	void set_external_url_handler(external_url_handler) override {}
	// **Kept rather than discarded, so a test can drive a download.** The
	// base took the handler and dropped it, which meant nothing in the suite
	// could reach the shell's reporting -- and the thing worth asserting
	// there is what it says when a transfer FAILS, which no offline run
	// produces on its own.
	download_note note;
	void set_download_handler(download_note fn) override { note = fn; }
	// Kept in the old shape, so the four cases below read as they did. An id
	// of zero is deliberate there: those cases are about the status line, and
	// a note the shell cannot key a job on is exactly what they want.
	void note_download(const QUrl &u, const QString &path, bool finished,
	                    bool ok, const QString &why) {
		engine_download d;
		d.url = u; d.path = path; d.finished = finished; d.ok = ok; d.why = why;
		note_download(d);
	}
	void note_download(const engine_download &d) { if (note) note(d); }
	// What a Cancel in the downloads window reaches, recorded rather than
	// performed: there is no engine here to stop.
	QList<quint64> cancelled;
	bool cancel_engine_download(quint64 id) override {
		cancelled << id;
		return true;
	}
	void clear_browsing_data(const browsing_data &, clear_note done) override {
		if (done) done(clear_report{});
	}
	// A backend that can say what it sends. The base returns empty, which is
	// how a backend says it cannot -- and the empty case is asserted below,
	// because that is the one that must not be turned into a guess.
	QString user_agent() const override { return ua; }
	// The same shape for the cookies, and the same reason: the base returns
	// empty, which is how a backend says it cannot observe them, and that case
	// is asserted too. `last_asked` is kept because *which url* the shell asks
	// about is the part a wrong wiring would get wrong silently -- cookies for
	// the wrong page are worse than none.
	QString cookie_header_for(const QUrl &u) const override {
		last_asked = u;
		return cookies;
	}
	void forget_cookies() override { cookies.clear(); ++forgotten; }
	// What the jar holds for a site, whole, as yt-dlp is handed them.
	QList<QNetworkCookie> jar;
	QList<QNetworkCookie> cookies_for(const QUrl &u) const override {
		return u.host() == "www.youtube.com" ? jar : QList<QNetworkCookie>();
	}

	QString ua;
	QString cookies;
	mutable QUrl last_asked;
	int forgotten = 0;
	int made = 0;
};

// **The view a node has NOW, or nothing.** A `fake_view *` captured before
// another tab is activated points at a deleted object the moment the
// live-view cap evicts it -- and a raw pointer is not null afterwards, so
// every `if (v)` guard below it passes and the dereference faults. Measured:
// with the cap at 1, activating a second tab leaves `m_views_by_id` holding
// one entry and the first pointer dangling, and this suite segfaulted twice
// over, at the two places that hold two views at once.
//
// The cap is a user setting, bounded `qBound(1, n, 64)`, so 1 is a value
// somebody can choose -- which is what made an unexercised configuration a
// crash rather than a curiosity. Re-reading the map at the point of use is
// what makes the guards below mean what they say.
static fake_view *live_view(main_window &w, node *n) {
	return n ? static_cast<fake_view *>(w.m_views_by_id.value(n->id, nullptr))
	          : nullptr;
}


// Driving one engine download to the point of a Cancel, which needs a window,
// the factory it was built with, and somewhere to put the file.
static void web_view_download_cancel_case(main_window &w, fake_factory &factory,
                                           const QString &dir) {
	web_view_factory::engine_download d;
	d.id    = 99;
	d.url   = QUrl("http://x/big.bin");
	d.path  = QDir(dir).filePath("big.bin");
	d.total = 1000;
	factory.note_download(d);
	spin(80);
	const QList<download_job> jobs = w.m_downloads->jobs();
	const int job = jobs.isEmpty() ? 0 : jobs.last().id;
	check(job != 0, "a second engine download is adopted");
	check(factory.cancelled.isEmpty(), "and nothing has been cancelled yet");

	w.m_downloads->cancel(job);
	spin(80);
	check(factory.cancelled.size() == 1 && factory.cancelled.first() == 99,
	       QString("Cancel reaches the engine, by the engine's own id (%1)")
	           .arg(factory.cancelled.isEmpty()
	                    ? QStringLiteral("none")
	                    : QString::number(factory.cancelled.first())));
}

int main(int argc, char **argv) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	QApplication app(argc, argv);

	policy_engine  policy;
	request_filter filter(&policy);
	fake_factory   factory;

	main_window w(&factory, &policy, &filter);

	// **Android hands a window its size; it does not ask.** A desktop Qt
	// window refuses to go below its layout's minimum, so without this the
	// window stays at whatever its contents demand and every assertion below
	// is about a desktop pretending to be a phone. Found the hard way in
	// bbq-predictor, where the first version of the equivalent test turned a
	// window that was still 1662 pixels wide and passed.
	if (w.layout()) w.layout()->setSizeConstraint(QLayout::SetNoConstraint);
	w.setMinimumSize(0, 0);

	w.resize(360, 800);
	w.show();
	spin(120);

	section("what a clear actually clears");
	{
		// **The caches no backend can reach.** `clear_browsing_data` covers
		// cookies, the cache and visited links, and goes straight from the
		// settings page or from kiosk mode to the view factory -- so these
		// two, which live on the window, survived every clear there was.
		//
		// `m_session_permissions` is the one that matters: it holds answers
		// given by somebody who chose *not* to have them remembered, and a
		// hit in it skips the prompt. On a public screen that meant the next
		// person inherited the last person's camera.
		w.m_session_permissions.insert("example.test\ncamera", true);
		// An automatic allowance and the note that it was made, as the
		// antiadblock path leaves them: the note alone is not the state that
		// changed behaviour.
		w.m_antiadblock_fixed.insert("example.test");
		policy.set_setting("example.test", policy::feature::ads,
		                    policy::setting::allow);
		// And one the person set themselves, which forgetting must not touch.
		policy.set_setting("chosen.test", policy::feature::ads,
		                    policy::setting::block);
		check(!w.m_session_permissions.isEmpty() && !w.m_antiadblock_fixed.isEmpty(),
		      "a session answer and a fixed host are cached");
		// **Driven through the wiring, not by calling the slot.** The slot is
		// private and stays private -- widening it for a test would be
		// testing the easy half, and the wiring is where the defect was:
		// both clear paths went straight to the view factory and nothing
		// told the window anything. Kiosk mode builds the controller and
		// makes the connection; emitting its signal is what the idle timer,
		// entering and leaving all do.
		// Through the menu action, which is how a person reaches it and needs
		// no access this test has no business having.
		if (w.m_kiosk)
			w.m_kiosk->action()->trigger();
		spin(80);
		check(w.m_kiosk && w.m_kiosk->controller(), "kiosk mode built its controller");
		if (w.m_kiosk && w.m_kiosk->controller())
			emit w.m_kiosk->controller()->session_forgotten();
		spin(20);
		check(w.m_session_permissions.isEmpty(),
		      "forgetting drops the session permission answers");
		check(w.m_antiadblock_fixed.isEmpty(),
		      "and the record of which hosts were found running detection");
		check(policy.setting_for("example.test", policy::feature::ads) ==
		       policy::setting::unset,
		      "and the allowance itself, which is what changed behaviour");
		check(policy.setting_for("chosen.test", policy::feature::ads) ==
		       policy::setting::block,
		      "while a rule the person set themselves is left alone");
		if (w.m_kiosk)
			w.m_kiosk->action()->trigger();
		spin(80);
	}

	section("what a screen reader would be told these controls are");
	{
		// **Names, because Qt has no useful default for these.** A toolbar
		// button takes its accessible name from the action's text, and a bare
		// QLineEdit or QTreeView has none at all -- so before this the drawer
		// button announced as a hamburger glyph, U+2630, and the address bar
		// and the tab
		// tree announced as an unnamed edit box and an unnamed tree.
		//
		// Asserted rather than trusted: the whole gap was invisible for as
		// long as it existed because nothing here ever asked.
		check(w.m_address && w.m_address->accessibleName() == "Address",
		      QString("the address bar is named (\"%1\")")
		          .arg(w.m_address ? w.m_address->accessibleName() : "none"));
		check(w.m_address && !w.m_address->accessibleDescription().isEmpty(),
		      "and says what it is for, which a name alone does not");
		check(w.m_tree && w.m_tree->accessibleName() == "Tab tree",
		      QString("the tab tree is named (\"%1\")")
		          .arg(w.m_tree ? w.m_tree->accessibleName() : "none"));
		// The drawer button carries its name as the action's text, which is
		// where Qt looks and which the icon-only toolbar never draws.
		check(w.m_drawer_action && w.m_drawer_action->text() == "Tab tree",
		      QString("the drawer button is named rather than a glyph (\"%1\")")
		          .arg(w.m_drawer_action ? w.m_drawer_action->text() : "none"));

		// **And the same question asked of the population, not of a list.**
		//
		// The four checks above name four controls, so no assertion in them
		// can fail about a fifth -- and two had appeared: the sidebar's search
		// box and its sort dropdown, which announced as an unnamed edit box
		// and an unnamed combo box. `project.md` said "exactly three did not",
		// measured once, and nothing re-derived it.
		//
		// This derives its list instead. It is the check that keeps working
		// when somebody adds a control, and the four above are what pin the
		// exact words; neither does the other's job.
		QStringList nameless;
		for (QWidget *c : w.findChildren<QWidget *>()) {
			if (!c->isVisible() || c->focusPolicy() == Qt::NoFocus)
				continue;
			if (c->accessibleName().isEmpty())
				nameless << QString("%1(%2)")
				              .arg(c->metaObject()->className())
				              .arg(c->objectName().isEmpty() ? QString("-")
				                                              : c->objectName());
		}
		check(nameless.isEmpty(),
		      QString("every focusable control in the window says what it is "
		               "(%1)")
		        .arg(nameless.isEmpty() ? QString("none unnamed")
		                                 : nameless.join(", ")));

		// **The same question for actions, which is where a menu entry
		// lives.** A toolbar button takes its accessible name from its
		// action's text, so an action with no text is a control that
		// announces as nothing -- which is what the drawer button was.
		//
		// Seven actions in this window have no text and all seven are Qt's,
		// established rather than assumed before this check was written:
		// three are `_q_qlineeditclearaction`, the clear cross Qt puts inside
		// a QLineEdit; two are the overflow buttons, identified by their
		// associated widgets `qt_menubar_ext_button` and
		// `qt_toolbar_ext_button`; and the last two belong to the QToolBar
		// itself, one of them its `toggleViewAction`, textless because the
		// bar has no `windowTitle`.
		//
		// **That one is inert rather than a blank menu row**, which was the
		// worry: `QMainWindow::createPopupMenu` is what would show it, and
		// this window is a `QWidget`, so nothing renders it at all.
		//
		// They are skipped by what they ARE and not by a list of exceptions,
		// so an action of ours that loses its text is caught rather than
		// accumulating beside them.
		//
		// **The first version of this skipped every action whose parent is a
		// QToolBar, which is most of ours.** It reported "none wordless" with
		// the drawer button's text deliberately removed -- a check that
		// excluded the population it was written to cover, and could only
		// ever have said that. The sabotage below is what found it, which is
		// the whole reason for running one on a check that has just been
		// added.
		QStringList wordless;
		for (QAction *a : w.findChildren<QAction *>()) {
			if (a->isSeparator() || !a->text().isEmpty())
				continue;
			if (a->objectName().startsWith("_q_"))
				continue;
			// A widget put on a toolbar arrives as a `QWidgetAction`, which
			// has no label of its own and wants none -- the address bar is
			// one.
			if (qobject_cast<QWidgetAction *>(a))
				continue;
			bool qts = false;
			for (QObject *o : a->associatedObjects())
				if (o->objectName().startsWith("qt_"))
					qts = true;
			for (QToolBar *b : w.findChildren<QToolBar *>())
				if (a == b->toggleViewAction())
					qts = true;
			if (qts)
				continue;
			wordless << QString("%1 in %2")
			              .arg(a->objectName().isEmpty() ? QString("(unnamed)")
			                                              : a->objectName())
			              .arg(a->parent() ? a->parent()->metaObject()
			                                   ->className()
			                                : "none");
		}
		check(wordless.isEmpty(),
		      QString("and every action of ours carries text for it (%1)")
		        .arg(wordless.isEmpty() ? QString("none wordless")
		                                 : wordless.join(", ")));
	}

	section("a narrow window puts the sidebar in a drawer");

	check(w.width() == 360,
	      QString("the window took the size it was given (%1 wide)").arg(w.width()));
	check(w.m_drawer_mode,
	      "360 is below the 620 threshold, so the sidebar is an overlay");
	check(w.m_sidebar != nullptr, "there is a sidebar to move");
	check(w.m_drawer_action && w.m_drawer_action->isVisible(),
	      "the button that reveals it is on the toolbar");

	// Everything whose identity must survive a reshape. The sidebar is the
	// one that moves; the rest are what it carries.
	// `auto`, because main_window.h forward-declares the tree, its model and
	// its proxy: the identities are all this file needs and the complete
	// types would only be there to name them.
	QWidget *const sidebar  = w.m_sidebar;
	auto *const model       = w.m_model;
	auto *const proxy       = w.m_proxy;
	auto *const tree        = w.m_tree;
	QSplitter *const split  = w.m_splitter;
	QLineEdit *const search = w.m_search;

	// A piece of state a person would notice losing.
	const QString typed = QStringLiteral("example.org/some/page");
	if (w.m_address) w.m_address->setText(typed);

	section("turning and unfolding, four shapes");

	struct shape {
		int  width;
		int  height;
		bool drawer;
		const char *what;
	};
	const shape shapes[] = {
		{ 800, 360, false, "folded, turned sideways" },
		{ 674, 841, false, "unfolded, held upright" },
		{ 841, 674, false, "unfolded, turned sideways" },
		{ 360, 800, true,  "folded again, back upright" },
	};

	for (const shape &next : shapes) {
		w.resize(next.width, next.height);
		spin(60);

		check(w.m_drawer_mode == next.drawer,
		      QString("%1: %2x%3 wants drawer=%4, the window says %5")
		              .arg(QString::fromUtf8(next.what))
		              .arg(next.width).arg(next.height)
		              .arg(next.drawer).arg(w.m_drawer_mode));

		check(w.m_sidebar == sidebar,
		      QString("%1: the sidebar was reparented, not rebuilt")
		              .arg(QString::fromUtf8(next.what)));
		check(w.m_model == model && w.m_proxy == proxy && w.m_tree == tree,
		      QString("%1: the tree, its model and its proxy are the same objects")
		              .arg(QString::fromUtf8(next.what)));
		check(w.m_splitter == split,
		      QString("%1: the splitter survived").arg(QString::fromUtf8(next.what)));
		check(w.m_search == search,
		      QString("%1: the search field survived").arg(QString::fromUtf8(next.what)));

		check(!w.m_address || w.m_address->text() == typed,
		      QString("%1: the address bar still holds what was typed")
		              .arg(QString::fromUtf8(next.what)));

		// **This asserted the opposite until the button became a toggle.**
		// It was shown only on a window narrow enough to put the tree in a
		// drawer, so on a desktop there was no way to get the pane out of the
		// way -- the splitter could be dragged shut, which is a different
		// offer and does not come back. It is shown at every width now, and
		// what changes with the mode is what it is checked to.
		check(w.m_drawer_action && w.m_drawer_action->isVisible(),
		      QString("%1: the tab-tree button is there at this size")
		              .arg(QString::fromUtf8(next.what)));
		check(w.m_drawer_action
		              && w.m_drawer_action->isChecked() != next.drawer,
		      QString("%1: and is checked when the tree is showing (drawer=%2, "
		               "checked=%3)")
		              .arg(QString::fromUtf8(next.what)).arg(next.drawer)
		              .arg(w.m_drawer_action && w.m_drawer_action->isChecked()));

		// Whichever mode it is in, the sidebar has to be somewhere the window
		// can show it: in the splitter when wide, on the window when narrow.
		QWidget *const parent = sidebar->parentWidget();
		check(next.drawer ? parent == &w : parent == split,
		      QString("%1: the sidebar is parented where that mode keeps it")
		              .arg(QString::fromUtf8(next.what)));
	}

	section("the menu's keys are real keys, and no two are the same");

	// **A standard sequence can be empty, and the call that asks for one
	// reads as though it worked.** `QKeySequence::Quit` and
	// `::Preferences` are defined for macOS only; on this platform both
	// resolve to `""`, so Quit and Settings were built with what looked like
	// shortcuts and had none -- measured, `shortcut=""` on both, and no
	// accelerator in the menu. Nothing warns: it compiles, the item works by
	// mouse, and the key simply does not exist.
	//
	// The named ones are asserted because that is the fault that happened.
	// The clash check below is the one that keeps working: it derives its
	// list, so a future duplicate -- which would leave one of the two dead --
	// is caught without anybody adding a case for it.
	{
		main_window w2(&factory, &policy, &filter);
		w2.resize(1100, 720);
		w2.show();
		spin(200);

		QHash<QString, QStringList> by_key;
		int with = 0;
		for (QAction *a : w2.findChildren<QAction *>()) {
			if (a->shortcut().isEmpty())
				continue;
			++with;
			by_key[a->shortcut().toString()]
			  << (a->text().isEmpty() ? a->objectName()
			                           : a->text().remove('&'));
		}

		auto named = [&](const QString &text) {
			for (QAction *a : w2.findChildren<QAction *>())
				if (a->text().remove('&') == text)
					return a->shortcut().toString();
			return QString("(no such action)");
		};
		check(!named("Quit").isEmpty(),
		       QString("Quit has a key (%1)").arg(named("Quit")));
		check(!named("Settings…").isEmpty(),
		       QString("and so does Settings (%1)").arg(named("Settings…")));

		QStringList clashes;
		for (auto it = by_key.constBegin(); it != by_key.constEnd(); ++it)
			if (it.value().size() > 1)
				clashes << QString("%1: %2").arg(it.key())
				                             .arg(it.value().join(" and "));
		clashes.sort();
		check(clashes.isEmpty(),
		       QString("and no two actions answer to the same key (%1 keys, "
		                "%2)")
		         .arg(with)
		         .arg(clashes.isEmpty() ? QString("none shared")
		                                 : clashes.join("; ")));
	}

	section("Help lists the keys, read from the menus");
	{
		// **Help held only About** (2026-12-11, the walk as a new user), so
		// the keys were learnable only by opening every menu. The list is
		// read from the menus, so it is checked against them: every action
		// with a key appears, under its menu, with that key.
		main_window w3(&factory, &policy, &filter);
		w3.show();
		spin(100);
		const QList<QStringList> rows = w3.shortcut_rows();
		int keyed = 0;
		QStringList missing;
		for (QMenu *m : w3.findChildren<QMenu *>())
			for (QAction *a : m->actions()) {
				if (a->menu() || a->shortcut().isEmpty())
					continue;
				++keyed;
				const QString keys = a->shortcut().toString(QKeySequence::NativeText);
				bool found = false;
				for (const QStringList &r : rows)
					if (r.value(2).contains(keys))
						found = true;
				if (!found)
					missing << a->text().remove('&');
			}
		check(rows.size() >= 20 && missing.isEmpty(),
		      QString("every key in a menu is listed (%1 rows, %2 keyed actions, "
		              "missing: %3)").arg(rows.size()).arg(keyed)
		                             .arg(missing.isEmpty() ? "none" : missing.join(", ")));
		bool new_tab = false;
		for (const QStringList &r : rows)
			if (r.value(0) == "File" && r.value(1) == "New Tab" && !r.value(2).isEmpty())
				new_tab = true;
		check(new_tab, "under its menu and its name, File: New Tab");
		bool in_help = false;
		for (QMenu *m : w3.findChildren<QMenu *>())
			for (QAction *a : m->actions())
				if (a->text().remove('&') == "Keyboard Shortcuts")
					in_help = true;
		check(in_help, "and Help has the entry that shows them");
		w3.show_shortcuts();
		spin(50);
		QTreeWidget *list = w3.findChild<QTreeWidget *>("shortcut_list");
		check(list && list->topLevelItemCount() > rows.size(),
		      "which opens a list of them, with a heading for each menu");
		if (list)
			list->window()->close();
	}

	section("Edit's tab actions are greyed with nothing selected");
	{
		// **They sat enabled on a first start and did nothing** (2026-12-11,
		// the walk as a new user): Rename, Delete, Duplicate, Copy Address.
		main_window w5(&factory, &policy, &filter);
		w5.show();
		spin(100);
		QAction *ren = nullptr;
		for (QAction *a : w5.findChildren<QAction *>())
			if (a->text() == QString("&Rename…"))
				ren = a;
		if (QItemSelectionModel *s = w5.m_tree->selectionModel())
			s->clearSelection();
		spin(10);
		check(ren && !ren->isEnabled(), "Rename is greyed with nothing selected");
		w5.m_model->add_tab(nullptr, "a tab to rename", "https://example.org/");
		spin(10);
		check(ren && !ren->isEnabled(), "nor when a row arrives unselected");
		const QModelIndex first = w5.m_tree->model()->index(0, 0);
		w5.m_tree->selectionModel()->setCurrentIndex(
		  first, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
		spin(10);
		check(ren && ren->isEnabled(), "and offered once a row is selected");
		w5.m_tree->selectionModel()->clearSelection();
		spin(10);
		check(ren && !ren->isEnabled(), "and greyed again when it is not");
	}

	section("Site Controls drops from the shield");
	{
		// **It opened from the address bar's left end**, the far side of the
		// window from the shield that was pressed (2026-12-11, the walk).
		// Inside the offscreen screen (800x600), so that keeping the panel
		// on the screen does not move it for its own reasons.
		main_window w4(&factory, &policy, &filter);
		w4.setGeometry(0, 0, 780, 580);
		w4.show();
		spin(150);
		for (QAction *a : w4.findChildren<QAction *>())
			if (a->text() == "Shield")
				a->trigger();      // the toolbar's own action, as a click is
		spin(50);
		QWidget *panel = w4.m_policy_dialog;
		QWidget *shield = w4.m_shield_button;
		const int panel_right = panel ? panel->geometry().right() : -1;
		const int shield_right = shield
		  ? shield->mapToGlobal(QPoint(shield->width(), 0)).x() - 1 : -2;
		check(panel && shield && panel->isVisible() &&
		      qAbs(panel_right - shield_right) <= 2,
		      QString("its right edge is the shield's (%1 against %2)")
		        .arg(panel_right).arg(shield_right));
		if (panel)
			panel->hide();
	}

	section("a tab that had no address takes the one it is showing");

	// **Reported from use: tabs came back as `about:blank`, then later that
	// the properties dialog showed a different url than the tab.** The node's
	// url follows the page now, so a tab created empty takes the address it
	// browses to and keeps taking each next one -- which is what the
	// properties dialog, the tree and session-restore all read. The one
	// exception is a locked node: its url is the lock's pin, set when the lock
	// was applied, and must not move with the page.
	{
		main_window w3(&factory, &policy, &filter);
		w3.resize(900, 600);
		w3.show();
		spin(150);

		auto show = [&](node *n) -> fake_view * {
			const QModelIndex idx =
			  w3.m_proxy->mapFromSource(w3.m_model->index_for_node(n));
			emit w3.m_tree->activated(idx);
			spin(200);
			return static_cast<fake_view *>(
			  w3.m_views_by_id.value(n->id, nullptr));
		};

		node *blank = w3.m_model->add_tab(nullptr, "a new tab", QString());
		check(blank && blank->url.isEmpty(), "a tab opened with no address");
		if (fake_view *v = blank ? show(blank) : nullptr) {
			v->navigated_to(QUrl("https://filled.example/page"));
			spin(150);
			check(blank->url == "https://filled.example/page",
			       QString("takes the address it navigates to (%1)")
			         .arg(blank->url.isEmpty() ? QString("(still empty)")
			                                    : blank->url));
		}

		// **A non-locked address follows the page.** This is the fix for the
		// reported mismatch: an address already set, on a tab that is not
		// locked, moves with the tab rather than freezing where it began.
		node *roam = w3.m_model->add_tab(nullptr, "a roaming tab",
		                                  "https://roam.example/first");
		if (fake_view *v = roam ? show(roam) : nullptr) {
			v->navigated_to(QUrl("https://roam.example/second"));
			spin(150);
			check(roam->url == "https://roam.example/second",
			       QString("a non-locked tab's url follows the page (%1)")
			         .arg(roam->url));
		}

		// **The pin case, which is what stays put.** A locked node's url is
		// its pin; browsing must not move it. `set_locked` writes the pin, and
		// the page going elsewhere leaves it exactly there.
		node *pinned = w3.m_model->add_tab(nullptr, "a locked tab",
		                                    "https://pinned.example/keep");
		w3.m_model->set_locked(pinned, true, "https://pinned.example/keep");
		if (fake_view *v = pinned ? show(pinned) : nullptr) {
			v->navigated_to(QUrl("https://elsewhere.example/moved"));
			spin(150);
			check(pinned->url == "https://pinned.example/keep",
			       QString("a locked tab keeps its pin (%1)").arg(pinned->url));
		}

		// **`about:blank` is not recorded.** A warm view reports it first,
		// before the real page; recording it would put the transient blank in
		// the node in place of the page about to load, so it is skipped and
		// the real address that follows is what lands.
		node *warm = w3.m_model->add_tab(nullptr, "a warm tab", QString());
		if (fake_view *v = warm ? show(warm) : nullptr) {
			v->navigated_to(QUrl("about:blank"));
			spin(150);
			check(warm->url.isEmpty(),
			       QString("about:blank does not count as an address (%1)")
			         .arg(warm->url.isEmpty() ? QString("still empty")
			                                   : warm->url));
			v->navigated_to(QUrl("https://real.example/after"));
			spin(150);
			check(warm->url == "https://real.example/after",
			       QString("so the real one still lands after it (%1)")
			         .arg(warm->url));
		}

		// **Nor Android's name for the same page.** Some WebViews report the
		// blank page as `chrome://blank`; recorded, it was the tab's address
		// on restart, and shown, it became the front of the next address
		// pasted into the bar -- "chrome://blankhttps://..." (from the phone).
		node *android_blank = w3.m_model->add_tab(nullptr, "another new tab", QString());
		if (fake_view *v = android_blank ? show(android_blank) : nullptr) {
			v->navigated_to(QUrl("chrome://blank"));
			spin(150);
			check(android_blank->url.isEmpty(),
			      QString("chrome://blank is not recorded either (%1)").arg(android_blank->url));
			check(w3.m_address && w3.m_address->text().isEmpty(),
			      QString("and the bar shows nothing for it (%1)")
			        .arg(w3.m_address ? w3.m_address->text() : QString()));
		}

		// **Editing the address in properties loads it.** The other half of
		// the mismatch: the stored url follows the page, so changing it by hand
		// must move the page rather than leave the view where it was and the
		// two disagreeing again. Driven through the real modal dialog -- a timer
		// fills the Address field and accepts while `exec()` runs -- so the
		// whole chain is exercised: the dialog's emit, and the shell's load in
		// answer. A direct emit would test only the second half.
		node *edited = w3.m_model->add_tab(nullptr, "an edited tab",
		                                    "https://before.example/x");
		int opened_at = -1, opened_len = -1;
		if (fake_view *v = edited ? show(edited) : nullptr) {
			QTimer::singleShot(120, [&opened_at, &opened_len] {
				auto *dlg = qobject_cast<QDialog *>(
				  QApplication::activeModalWidget());
				if (!dlg)
					return;
				if (auto *ln = dlg->findChild<QLineEdit *>("properties_url")) {
					// **Where the field opens, read before anything types in
					// it.** Qt leaves the cursor at the end of the text it is
					// given -- the constructor form as much as `setText` -- and
					// the widget scrolls to keep the cursor in view, so a url
					// longer than the box opens showing its query string
					// rather than its host. Read here because this is the only
					// moment the dialog exists: it runs modally, and the
					// caller below it has already returned by the time exec
					// gives control back.
					opened_at  = ln->cursorPosition();
					opened_len = int(ln->text().size());
					ln->setText("https://after.example/y");
				}
				dlg->accept();
			});
			w3.m_tree->edit_properties(edited);
			spin(150);
			check(v->url() == QUrl("https://after.example/y"),
			       QString("editing the Address in properties loads it (%1)")
			         .arg(v->url().toString()));
			check(edited->url == "https://after.example/y",
			       QString("and the stored url matches what was typed (%1)")
			         .arg(edited->url));
			// The length is asserted with it, because a cursor at 0 in an
			// empty box says nothing about a long value.
			check(opened_len > 0 && opened_at == 0,
			       QString("and the Address opens showing its start "
			                "(cursor %1 of %2)").arg(opened_at).arg(opened_len));
		}
	}

	section("every tab as one list, and keeping a sorted order (sec 5.2)");
	{
		main_window m(&factory, &policy, &filter);
		m.show();
		spin(200);
		// The loose tab first, so the title sort (folders first) differs from
		// the tree's own order and Keep has something to keep.
		node *outer = m.m_model->add_tab(nullptr, "outer page", "https://outer.example/");
		node *folder = m.m_model->add_folder(nullptr, "Deep");
		node *inner = m.m_model->add_tab(folder, "inner page", "https://inner.example/");
		inner->last_seen = QDateTime::currentDateTime().addSecs(60);
		m.m_model->refresh_node(inner);
		m.m_tree->collapseAll();

		m.m_sort_box->setCurrentIndex(4);
		spin(50);
		check(m.m_flat->isVisibleTo(&m) && !m.m_tree->isVisibleTo(&m),
		      "the flat sort shows the list in the tree's place");
		const QModelIndex top = m.m_flat->model()->index(0, 0);
		check(top.data(tab_tree_model::title_role).toString() == "inner page",
		      QString("a tab inside a closed folder is first when seen last (%1)")
		          .arg(top.data(tab_tree_model::title_role).toString()));
		emit m.m_flat->activated(top);
		spin(120);
		check(m.m_views_by_id.contains(inner->id),
		      "and picking it opens that tab");
		// The list follows the page as the tree does: a tab opened from
		// elsewhere is the row highlighted here.
		emit m.m_tree->activated(m.m_proxy->mapFromSource(m.m_model->index_for_node(outer)));
		spin(120);
		check(m.m_flat->currentIndex().data(tab_tree_model::title_role).toString() ==
		          "outer page",
		      QString("a tab opened elsewhere is the list's current row (%1)")
		          .arg(m.m_flat->currentIndex().data(tab_tree_model::title_role).toString()));
		check(!m.m_keep_order->isVisibleTo(&m), "Keep is not offered for the flat list");

		// **The tree's own menu, on the row right-clicked in the list.** A
		// right-click there did nothing, so closing, locking or deleting a
		// tab found in the list meant switching back to the tree to find it
		// again. The menu is modal, so it is answered from inside: Loc&k by
		// its mnemonic, on the row that is not the current tab.
		{
			QModelIndex at;
			for (int r = 0; r < m.m_flat->model()->rowCount(); ++r) {
				const QModelIndex i = m.m_flat->model()->index(r, 0);
				if (i.data(tab_tree_model::title_role).toString() == "inner page")
					at = i;
			}
			QStringList items;
			QTimer::singleShot(100, [&] {
				auto *popup = qobject_cast<QMenu *>(QApplication::activePopupWidget());
				if (!popup)
					return;
				for (QAction *a : popup->actions())
					if (!a->isSeparator())
						items << a->text();
				QTest::keyClick(popup, Qt::Key_K);
			});
			check(m.m_flat->contextMenuPolicy() == Qt::CustomContextMenu && at.isValid(),
			      "the list asks for a menu of its own");
			emit m.m_flat->customContextMenuRequested(m.m_flat->visualRect(at).center());
			spin(50);
			check(items.contains("&Delete") && items.contains("&Copy Address"),
			      QString("a right-click in the list offers the tree's menu (%1)")
			          .arg(items.join('|')));
			check(inner->locked && !outer->locked,
			      "and what is chosen there acts on the row clicked, not the current tab");
			inner->locked = false;
			m.m_model->refresh_node(inner);
		}

		m.m_sort_box->setCurrentIndex(1);   // title A-Z
		spin(50);
		check(m.m_tree->isVisibleTo(&m) && m.m_keep_order->isVisibleTo(&m),
		      "a title sort brings the tree back and offers Keep");
		m.m_search->setText("outer");
		m.m_keep_order->click();
		check(m.m_sort_box->currentIndex() == 1, "Keep is refused while a search hides rows");
		m.m_search->clear();
		node *root = m.m_model->root();
		const int deep_before = int(root->children.indexOf(folder));
		const int outer_before = int(root->children.indexOf(outer));
		m.m_keep_order->click();
		check(m.m_sort_box->currentIndex() == 0 && m.m_proxy->in_tree_order(),
		      "Keep switches back to tree order");
		check(deep_before > outer_before &&
		          root->children.indexOf(folder) < root->children.indexOf(outer),
		      "the folder moves ahead of the loose tab, as the sort showed it");
		check(m.m_undo_action->isEnabled(), "and Undo Reorganize is offered");
		m.m_undo_action->trigger();
		check(!m.m_undo_action->isEnabled(), "which takes it back");
	}

	section("Ctrl+PageDown steps between open tabs and wraps");
	{
		main_window m(&factory, &policy, &filter);
		m.show();
		spin(200);
		node *t1 = m.m_model->add_tab(nullptr, "one", "https://1.example/");
		node *t2 = m.m_model->add_tab(nullptr, "two", "https://2.example/");
		node *t3 = m.m_model->add_tab(nullptr, "three", "https://3.example/");
		auto open = [&](node *n) {
			const QModelIndex idx =
			  m.m_proxy->mapFromSource(m.m_model->index_for_node(n));
			emit m.m_tree->activated(idx);
			spin(120);
		};
		open(t1);
		open(t2);
		open(t3);   // t3 is the current tab
		check(t1 && t2 && t3, "three tabs opened");
		check(m.activate_adjacent_tab(true) == t1,
		      "next from the last wraps round to the first");
		check(m.activate_adjacent_tab(true) == t2, "then forward to the second");
		check(m.activate_adjacent_tab(false) == t1, "and back to the first");
		check(m.activate_adjacent_tab(false) == t3,
		      "previous from the first wraps round to the last");
	}

	section("find on page can be told to match case");
	{
		main_window m(&factory, &policy, &filter);
		m.show();
		spin(200);
		node *t = m.m_model->add_tab(nullptr, "a page", "https://find.example/");
		fake_view *v = nullptr;
		if (t) {
			const QModelIndex idx =
			  m.m_proxy->mapFromSource(m.m_model->index_for_node(t));
			emit m.m_tree->activated(idx);
			spin(200);
			v = static_cast<fake_view *>(m.m_views_by_id.value(t->id, nullptr));
		}
		find_bar *fb = m.findChild<find_bar *>();
		QLineEdit *in = fb ? fb->findChild<QLineEdit *>("find_input") : nullptr;
		auto *mc = fb ? fb->findChild<QToolButton *>("find_case") : nullptr;
		check(v && fb && in, "a page, a find bar and its field");
		check(mc != nullptr, "and a Match case toggle beside it");
		if (in)
			in->setText("Term");
		spin(120);
		check(v && v->last_find == "Term" && !v->last_find_case,
		       "an ordinary search is case-insensitive");
		if (mc)
			mc->setChecked(true);
		spin(120);
		check(v && v->last_find_case,
		       "turning on Match case re-runs the search case-sensitively");
	}

	section("Mute Tab silences the current tab and its toggle tracks the view");
	{
		main_window m(&factory, &policy, &filter);
		m.show();
		spin(200);
		node *t = m.m_model->add_tab(nullptr, "a loud page",
		                             "https://loud.example/");
		fake_view *v = nullptr;
		if (t) {
			const QModelIndex idx =
			  m.m_proxy->mapFromSource(m.m_model->index_for_node(t));
			emit m.m_tree->activated(idx);
			spin(200);
			v = static_cast<fake_view *>(m.m_views_by_id.value(t->id, nullptr));
		}
		QAction *mute = nullptr;
		for (QAction *a : m.findChildren<QAction *>())
			if (a->text() == "&Mute Tab") { mute = a; break; }
		check(v && mute, "a tab and a Mute Tab action");
		check(mute && mute->isCheckable(), "the action is a checkable toggle");
		check(v && !v->muted && mute && !mute->isChecked(),
		       "a tab starts unmuted, and the toggle shows it");
		m.toggle_mute();
		check(v && v->muted, "Mute Tab silences the tab");
		check(mute && mute->isChecked(), "and the toggle now reads muted");
		check(mute && mute->isEnabled(),
		       "the action is live where the backend can mute");
		m.toggle_mute();
		check(v && !v->muted, "toggling again unmutes it");
		check(mute && !mute->isChecked(), "and the toggle follows it back");
	}

	section("Reader View shows the article in the tab, and leaves when the tab does");
	{
		main_window m(&factory, &policy, &filter);
		m.show();
		spin(200);
		const QUrl page("https://news.example/story");
		node *t = m.m_model->add_tab(nullptr, "a story", page.toString());
		fake_view *v = nullptr;
		if (t) {
			const QModelIndex idx =
			  m.m_proxy->mapFromSource(m.m_model->index_for_node(t));
			emit m.m_tree->activated(idx);
			spin(200);
			v = static_cast<fake_view *>(m.m_views_by_id.value(t->id, nullptr));
		}
		QAction *reader = nullptr;
		for (QAction *a : m.findChildren<QAction *>())
			if (a->text() == "&Reader View") { reader = a; break; }
		check(v && reader && reader->isCheckable() && reader->isEnabled() &&
		        !reader->isChecked(),
		      "a checkable Reader View, live on a web page and not yet on");

		if (v && reader) {
			v->probe_answer = R"({"ok":false,"why":"No article was found on this page."})";
			m.toggle_reader();
			spin(50);
			check(v->shows == 0 && !reader->isChecked() &&
			        m.m_status->currentMessage() == "No article was found on this page.",
			      "no article: nothing shown, and the status bar says why");

			v->probe_answer =
			  R"({"ok":true,"title":"The story","site":"News","html":"<p>The words.</p>",)"
			  R"("words":300})";
			m.toggle_reader();
			spin(50);
			check(v->shows == 1 && v->shown_base == page &&
			        v->shown_html.contains("<h1>The story</h1>") &&
			        v->shown_html.contains("<p>The words.</p>") &&
			        v->shown_html.contains("default-src 'none'"),
			      "an article: the reader document, shown at the page's own address");
			check(reader->isChecked(), "and the toggle reads on");
			v->finished_loading();   // the reader document's own load
			spin(20);
			check(reader->isChecked(), "it stays on through its own load");
			v->finished_loading();   // a link followed, or Back
			spin(20);
			check(!reader->isChecked(), "and goes off with the next one");

			m.toggle_reader();
			spin(50);
			v->finished_loading();
			v->m_url = QUrl("https://news.example/other");
			m.toggle_reader();
			spin(50);
			check(!reader->isChecked() && v->url() == page && v->shows == 2,
			      "toggled off, the page itself is loaded again");

			v->navigated_to(QUrl("about:blank"));
			spin(50);
			check(!reader->isEnabled(), "and there is nothing to read on a page that is not the web");
		}
	}

	section("a window the lists name is refused, even from a click");
	{
		policy_engine pol;
		request_filter popfilter(&pol);
		network_rule r;
		QList<network_rule> rules;
		if (parse_network_rule("||popads.example^$popup", &r, nullptr) == parsed::option)
			rules << r;
		popfilter.set_network_rules(rules);
		main_window m(&factory, &pol, &popfilter);
		m.show();
		spin(200);
		node *page = m.m_model->add_tab(nullptr, "a page", "https://news.example/");
		fake_view *v = nullptr;
		if (page) {
			const QModelIndex idx = m.m_proxy->mapFromSource(m.m_model->index_for_node(page));
			emit m.m_tree->activated(idx);
			spin(200);
			v = static_cast<fake_view *>(m.m_views_by_id.value(page->id, nullptr));
		}
		check(v != nullptr && rules.size() == 1, "a page, and a $popup rule");
		if (v) {
			const int before = page->children.size();
			v->asked_new_window(QUrl("https://popads.example/land"), /*user_initiated=*/true);
			spin(100);
			check(page->children.size() == before,
			      "a click that opens the named address makes no tab");
			check(m.m_status->currentMessage().contains("popads.example"),
			      "and the status bar says what was refused: " + m.m_status->currentMessage());
			v->asked_new_window(QUrl("https://elsewhere.example/"), /*user_initiated=*/true);
			spin(100);
			check(page->children.size() == before + 1, "while any other window still opens");
		}
	}

	section("a background tab's consent action is not announced over the front one");
	{
		main_window m(&factory, &policy, &filter);
		m.show();
		spin(200);
		node *back = m.m_model->add_tab(nullptr, "behind", "https://behind.example/");
		node *front = m.m_model->add_tab(nullptr, "in front", "https://front.example/");
		auto show = [&](node *n) -> fake_view * {
			const QModelIndex idx = m.m_proxy->mapFromSource(m.m_model->index_for_node(n));
			emit m.m_tree->activated(idx);
			spin(200);
			return static_cast<fake_view *>(m.m_views_by_id.value(n->id, nullptr));
		};
		fake_view *vb = back ? show(back) : nullptr;
		fake_view *vf = front ? show(front) : nullptr;
		consent_blocker *cb = vb ? vb->findChild<consent_blocker *>() : nullptr;
		consent_blocker *cf = vf ? vf->findChild<consent_blocker *>() : nullptr;
		check(cb && cf, "each tab has its own consent blocker");
		// Its frames talk by postMessage, which any `message` listener on
		// the page receives: the keys must not name this browser.
		check(!consent_blocker::script_source().contains("__hydra_consent_") &&
		        consent_blocker::script_source().contains("consent_need"),
		      "the consent script's message keys name nobody, and are still there");
		if (cb && cf) {
			m.m_status->clearMessage();
			emit cb->acted("behind.example", "aside");
			check(m.m_status->currentMessage().isEmpty(),
			      "the tab behind says nothing over the one in front");
			emit cf->acted("front.example", "aside");
			check(m.m_status->currentMessage().contains("front.example"),
			      "the tab in front does: " + m.m_status->currentMessage());
		}
	}

	section("Save Page hands the page to the backend, and greys where it cannot");
	{
		main_window m(&factory, &policy, &filter);
		m.show();
		spin(200);
		node *t = m.m_model->add_tab(nullptr, "a page", "https://save.example/");
		fake_view *v = nullptr;
		if (t) {
			const QModelIndex idx =
			  m.m_proxy->mapFromSource(m.m_model->index_for_node(t));
			emit m.m_tree->activated(idx);
			spin(200);
			v = static_cast<fake_view *>(m.m_views_by_id.value(t->id, nullptr));
		}
		QAction *save = nullptr;
		for (QAction *a : m.findChildren<QAction *>())
			if (a->text().remove('&') == "Save Page") { save = a; break; }
		check(v && save, "a tab and a Save Page action");
		check(save && save->isEnabled(),
		       "the action is live where the backend can save");
		check(v && v->saved == 0, "and nothing is saved until asked");
		m.save_page();
		check(v && v->saved == 1, "Save Page hands the page to the backend");
	}

	section("Ctrl+W closes the current tab, lands on a neighbour, reopenable");
	{
		main_window m(&factory, &policy, &filter);
		m.show();
		spin(200);
		node *t1 = m.m_model->add_tab(nullptr, "first", "https://one.example/");
		node *t2 = m.m_model->add_tab(nullptr, "second", "https://two.example/");
		const QString id1 = t1 ? t1->id : QString();
		const QString id2 = t2 ? t2->id : QString();
		if (t1) {
			const QModelIndex idx =
			  m.m_proxy->mapFromSource(m.m_model->index_for_node(t1));
			emit m.m_tree->activated(idx);
			spin(200);
		}
		check(!id1.isEmpty() && !id2.isEmpty(),
		       "two tabs open, the first being viewed");
		check(m.m_views_by_id.value(id1, nullptr) != nullptr,
		       "the viewed tab has a live view");
		QAction *close = nullptr;
		for (QAction *a : m.findChildren<QAction *>())
			if (a->text().remove('&') == "Close Tab") { close = a; break; }
		check(close && close->isEnabled(),
		       "Close Tab is live while a page is shown");
		m.close_current_tab();
		spin(150);
		check(m.m_model->node_by_id(id1) == nullptr,
		       "the tab that was current is gone from the tree");
		check(m.m_views_by_id.value(id1, nullptr) == nullptr,
		       "and its view is torn down");
		check(m.m_model->node_by_id(id2) != nullptr, "the other tab remains");
		check(m.m_model->has_closed(), "the closed tab is remembered");
		node *back = m.m_model->reopen_closed();
		check(back && back->url == QString("https://one.example/"),
		       "so Reopen Closed Tab brings the closed one back");
	}

	section("closing the tab in front brings up the row beside it");
	{
		main_window m(&factory, &policy, &filter);
		m.show();
		spin(200);
		node *a = m.m_model->add_tab(nullptr, "a", "https://a.example/");
		node *folder = m.m_model->add_folder(nullptr, "a folder");
		node *b = m.m_model->add_tab(nullptr, "b", "https://b.example/");
		node *c = m.m_model->add_tab(nullptr, "c", "https://c.example/");
		const QString ida = a->id, idb = b->id, idc = c->id;
		auto shown = [&] {
			for (auto i = m.m_views_by_id.cbegin(); i != m.m_views_by_id.cend(); ++i)
				if (i.value()->widget() == m.m_stack->currentWidget())
					return i.key();
			return QString();
		};
		auto open = [&](node *n) {
			emit m.m_tree->activated(m.m_proxy->mapFromSource(m.m_model->index_for_node(n)));
			spin(100);
		};
		open(b);
		m.close_current_tab();
		spin(150);
		check(shown() == idc, "the row below comes up, though it was never opened");
		m.close_current_tab();
		spin(150);
		check(shown() == ida,
		      "with nothing below, the nearest above, passing over the folder");
		check(m.m_model->node_by_id(folder->id) != nullptr, "and the folder is left alone");

		node *d = m.m_model->add_tab(nullptr, "d", "https://d.example/");
		const QString idd = d->id;
		m.m_tree->confirm_and_remove(d);
		spin(150);
		check(shown() == ida, "deleting a row that is not in front moves nothing");
		check(m.m_model->node_by_id(idd) == nullptr, "though it is deleted");

		node *e = m.m_model->add_tab(nullptr, "e", "https://e.example/");
		open(e);
		m.m_tree->confirm_and_remove(e);
		spin(150);
		check(shown() == ida, "the tree's own delete does the same as Close Tab");

		node *kid = m.m_model->add_tab(folder, "kid", "https://kid.example/");
		open(kid);
		m.m_tree->collapse(m.m_proxy->mapFromSource(m.m_model->index_for_node(folder)));
		m.m_tree->confirm_and_remove(kid);
		spin(150);
		check(shown() == ida, "a tab inside a shut folder still has a neighbour");

		m.m_tree->confirm_and_remove(a);
		spin(150);
		check(shown().isEmpty(), "with no page left, the empty page");
		check(m.m_address->text().isEmpty(),
		      "and the bar no longer names the tab just closed");
	}

	section("the drawer's grip stands clear of a row's X");
	{
		main_window m(&factory, &policy, &filter);
		m.resize(360, 640);
		m.show();
		spin(200);
		for (int i = 0; i < 60; ++i)
			m.m_model->add_tab(nullptr, QString("tab %1").arg(i), "https://x.example/");
		m.m_drawer_action->trigger();
		spin(300);
		QWidget *grip = m.findChild<QWidget *>("drawer_grip");
		QScrollBar *bar = m.m_tree->verticalScrollBar();
		check(grip && bar && bar->isVisible(), "a phone's drawer, with tabs enough to scroll");
		if (grip) {
			const int x_right = m.m_tree->viewport()->mapTo(m.m_sidebar, QPoint(
			    m.m_tree->viewport()->width() - 4 - k_drawer_grip_width, 0)).x();
			check(x_right <= grip->x(),
			      QString("the X ends at %1, the grip starts at %2").arg(x_right).arg(grip->x()));
		}
	}

	section("Reload Ignoring Cache asks the backend to bypass its cache");
	{
		main_window m(&factory, &policy, &filter);
		m.show();
		spin(200);
		node *t = m.m_model->add_tab(nullptr, "a page", "https://fresh.example/");
		fake_view *v = nullptr;
		if (t) {
			const QModelIndex idx =
			  m.m_proxy->mapFromSource(m.m_model->index_for_node(t));
			emit m.m_tree->activated(idx);
			spin(200);
			v = static_cast<fake_view *>(m.m_views_by_id.value(t->id, nullptr));
		}
		QAction *hard = nullptr;
		for (QAction *a : m.findChildren<QAction *>())
			if (a->text() == "Reload &Ignoring Cache") { hard = a; break; }
		check(v && hard, "a tab and a Reload Ignoring Cache action");
		check(hard && hard->isEnabled(), "it is live while a page is shown");
		check(v && v->reload_bypassed == 0, "and nothing is reloaded until asked");
		m.reload_ignoring_cache();
		check(v && v->reload_bypassed == 1,
		       "the shell asks the backend to reload past the cache");
	}

	section("the Edit menu carries a Recently Closed list");
	{
		main_window m(&factory, &policy, &filter);
		m.show();
		spin(150);
		// Found as a QObject to avoid pulling in <QMenu> here; the wiring under
		// test is that the submenu exists in the Edit menu at all.
		check(m.findChild<QObject *>("recently_closed_menu") != nullptr,
		       "a Recently Closed submenu is wired into the menu bar");
	}

	section("scheme_is_insecure marks plain http and nothing else");
	{
		check(scheme_is_insecure(QUrl("http://x.example/")),
		       "plain http is insecure");
		check(scheme_is_insecure(QUrl("HTTP://x.example/")),
		       "and the scheme test ignores case");
		check(!scheme_is_insecure(QUrl("https://x.example/")),
		       "https is not");
		check(!scheme_is_insecure(QUrl("file:///tmp/a.html")),
		       "a local file is not a network load");
		check(!scheme_is_insecure(QUrl("about:blank")), "about: is not");
		check(!scheme_is_insecure(QUrl()), "and an empty url is not");
	}

	section("the address bar warns on a plain-http page and clears on https");
	{
		main_window m(&factory, &policy, &filter);
		m.show();
		spin(200);
		QAction *warn = nullptr;
		for (QAction *a : m.findChildren<QAction *>())
			if (a->objectName() == "insecure_indicator") { warn = a; break; }
		check(warn, "the Not-secure indicator exists");
		check(warn && !warn->isVisible(), "and is hidden with no page open");
		node *t = m.m_model->add_tab(nullptr, "plain", "http://plain.example/");
		fake_view *v = nullptr;
		if (t) {
			const QModelIndex idx =
			  m.m_proxy->mapFromSource(m.m_model->index_for_node(t));
			emit m.m_tree->activated(idx);
			spin(200);
			v = static_cast<fake_view *>(m.m_views_by_id.value(t->id, nullptr));
		}
		check(warn && warn->isVisible(), "a plain-http page raises Not secure");
		if (v)
			v->navigated_to(QUrl("https://safe.example/"));
		spin(150);
		check(warn && !warn->isVisible(),
		       "and moving to https clears it");
	}

	section("the address bar keeps its cursor while the page reports where it is");

	// **Reported from use: "difficulty entering and editing the URL text".**
	// `update_address` guards a half-typed address with `isModified`, and
	// that guard is right -- but it only engages once a key has been pressed.
	// The moment before that is exactly where a person is: they have tapped
	// the bar (which selects it all) or tapped again to place the cursor, and
	// have not yet typed. A page that emits `url_changed` in that moment --
	// and a single-page app emits it constantly -- reaches `setText`, which
	// moves the cursor to the end and drops the selection **even when the
	// text is identical**. So the first keystroke inserts at the end instead
	// of replacing, and a cursor placed to edit jumps away.
	//
	// The bar still follows the page. What it stops doing is throwing away
	// what the person was doing with the field in order to.
	{
		main_window w7(&factory, &policy, &filter);
		w7.resize(900, 600);
		w7.show();
		spin(150);

		auto show7 = [&](node *n) -> fake_view * {
			const QModelIndex idx =
			  w7.m_proxy->mapFromSource(w7.m_model->index_for_node(n));
			emit w7.m_tree->activated(idx);
			spin(200);
			return static_cast<fake_view *>(
			  w7.m_views_by_id.value(n->id, nullptr));
		};

		node *page = w7.m_model->add_tab(nullptr, "a page",
		                                  "https://site.example/one");
		fake_view *v = page ? show7(page) : nullptr;
		check(v != nullptr, "a page is showing");
		QLineEdit *const bar = w7.m_address;
		if (v && bar) {
			bar->setFocus(Qt::MouseFocusReason);
			spin(50);
			bar->deselect();
			bar->setCursorPosition(5);
			v->navigated_to(QUrl("https://site.example/one"));   // unchanged
			spin(100);
			check(bar->cursorPosition() == 5,
			       QString("the same address again leaves the cursor where "
			                "it was (%1)").arg(bar->cursorPosition()));

			bar->selectAll();
			v->navigated_to(QUrl("https://site.example/two"));
			spin(100);
			check(bar->text() == "https://site.example/two",
			       "a new address is still shown");
			check(bar->hasSelectedText() && bar->selectedText() == bar->text(),
			       "with the whole field still selected, so the next "
			       "keystroke replaces it");

			bar->deselect();
			bar->setCursorPosition(8);
			v->navigated_to(QUrl("https://site.example/three"));
			spin(100);
			check(bar->cursorPosition() == 8,
			       QString("and a cursor placed to edit stays put (%1)")
			         .arg(bar->cursorPosition()));

			// **Two controls.** An unfocused bar follows the page exactly as
			// before -- the change is about a field somebody is using, not
			// about the bar reporting navigation. And a half-typed address
			// is still never written over, which is the older guard.
			bar->clearFocus();
			spin(50);
			v->navigated_to(QUrl("https://site.example/four"));
			spin(100);
			check(bar->text() == "https://site.example/four",
			       "while an unfocused bar simply follows the page");

			bar->setFocus(Qt::MouseFocusReason);
			spin(50);
			bar->setText("typed so far");
			bar->setModified(true);
			v->navigated_to(QUrl("https://site.example/five"));
			spin(100);
			check(bar->text() == "typed so far",
			       "and something half-typed is never written over");
		}
	}

	section("each tab's cosmetic rules are its own, not the front tab's");

	// **Reported from use: the same site showed its icons in one tab and not
	// in another.** One `cosmetic_filters` was the bridge for every view, and
	// it took its host from `sync_page_context`, which reads the CURRENT
	// view. So a page loading in a background tab asked for its selectors
	// and was given the front tab's. Which rules a page got depended on what
	// happened to be in front when it loaded, which is exactly a per-tab
	// difference on one site.
	//
	// The page still never names its host -- that is the leak the original
	// design closed and it stays closed -- so the bridge has to be one per
	// view, fed from that view's own navigation.
	{
		main_window w8(&factory, &policy, &filter);
		w8.resize(900, 600);
		w8.show();
		spin(150);

		auto show8 = [&](node *n) -> fake_view * {
			const QModelIndex idx =
			  w8.m_proxy->mapFromSource(w8.m_model->index_for_node(n));
			emit w8.m_tree->activated(idx);
			spin(200);
			return static_cast<fake_view *>(
			  w8.m_views_by_id.value(n->id, nullptr));
		};

		node *a = w8.m_model->add_tab(nullptr, "site a", "https://a.example/");
		fake_view *va = a ? show8(a) : nullptr;
		node *b = w8.m_model->add_tab(nullptr, "site b", "https://b.example/");
		fake_view *vb = b ? show8(b) : nullptr;   // b in front, a behind
		// Re-read: activating b may have evicted a's view, and the pointer
		// taken before that would not be null.
		va = live_view(w8, a);
		vb = live_view(w8, b);
		const bool va_ok = va != nullptr, vb_ok = vb != nullptr;
		if (!va_ok || !vb_ok) {
			std::printf("  --    the live-view cap is below 2, so two tabs cannot be live at once and this section cannot ask its question\n");
		} else {
			check(va && vb, "two tabs, the second one in front");

			const QString name = cosmetic_filters::bridge_name();
			QObject *ba = va ? va->bridges.value(name, nullptr) : nullptr;
			QObject *bb = vb ? vb->bridges.value(name, nullptr) : nullptr;
			check(ba && bb && ba != bb,
			       "each view holds a cosmetic bridge of its own");

			// The tab BEHIND navigates. Its bridge must answer for its own host,
			// and the front tab's must be untouched by it.
			if (va)
				va->navigated_to(QUrl("https://a.example/page"));
			spin(100);
			auto *ca = qobject_cast<cosmetic_filters *>(ba);
			auto *cb = qobject_cast<cosmetic_filters *>(bb);
			const QString sa = ca ? ca->debug_state() : QString("(no bridge)");
			const QString sb = cb ? cb->debug_state() : QString("(no bridge)");
			check(sa.startsWith("host=a.example"),
			       QString("a tab loading behind answers for its own host (%1)")
			         .arg(sa.section(' ', 0, 0)));
			check(sb.startsWith("host=b.example"),
			       QString("while the front tab keeps its own (%1)")
			         .arg(sb.section(' ', 0, 0)));
		}
	}

	section("the window says when nothing is reaching the disk");

	// **A session kept tabs for hours and saved none of them.** Every writer
	// is guarded on `m_tree_path`, which only a successful `load_tree` sets,
	// so a tree that failed to load leaves `save_tree_soon`, `save_view_soon`
	// and the blob flush all no-ops -- silently, with one line on stderr as
	// the only sign.
	//
	// So the status bar says so. The state that matters is the third one:
	// not "a write is due in a moment" but "no write is possible at all",
	// which does not go out on its own and is the one somebody needs to see.
	{
		main_window w2(&factory, &policy, &filter);
		w2.resize(900, 600);
		w2.show();
		spin(200);

		auto *hint = w2.findChild<QToolButton *>("save_hint");
		check(hint != nullptr, "the status bar has somewhere to say it");
		// No `load_tree` here, so this window cannot write anything -- which
		// is exactly the state the report came from.
		check(hint && hint->isVisible(),
		       "and says so while no tree file is open");
		check(hint && hint->text() == "Not saving",
		       QString("in as many words (\"%1\")")
		         .arg(hint ? hint->text() : QString("(none)")));
		check(hint && !hint->toolTip().isEmpty(),
		       "with a tooltip that explains rather than just a word");

		// **And it goes out when there is nothing to say**, which is the
		// assertion that makes the four above worth anything: a hint that is
		// always shown would pass every one of them and tell nobody
		// anything. A window with a tree open and its debounces run out has
		// nothing pending and nothing impossible.
		QTemporaryDir scratch;   // see "a window will not save over a tree"
		const QString dir = scratch.path();
		const QString tree = dir + "/tree.txt";
		{
			QFile t(tree);
			t.open(QIODevice::WriteOnly | QIODevice::Text);
			t.write("- [h1] unopened_tab | A tab | https://example.com/\n");
		}
		main_window saved(&factory, &policy, &filter);
		check(saved.load_tree(tree), "a window that can write its tree");
		saved.resize(900, 600);
		saved.show();
		// Past both debounces -- 1500 ms for the tree, 2500 ms for the view.
		spin(3000);
		auto *ok_hint = saved.findChild<QToolButton *>("save_hint");
		check(ok_hint && !ok_hint->isVisible(),
		       QString("says nothing once the disk has caught up (%1)")
		         .arg(!ok_hint ? QString("no hint")
		                        : ok_hint->isVisible()
		                            ? QString("still showing \"%1\"")
		                                .arg(ok_hint->text())
		                            : QString("hidden")));

		// **Three writers raise the hint, and all three have to lower it.**
		// A finished load queues the tab's history on the longest debounce,
		// 5000 ms, behind the tree's 1500. The tree's write refreshed the
		// hint while the history was still pending, so it showed; the history
		// write never refreshed it, so it went on showing "Saving..." after
		// everything was on disk -- seen in a phone screenshot minutes after
		// the last page load, and true of the desktop alike.
		node *page = saved.m_model->node_by_id("h1");
		if (page) {
			const QModelIndex idx =
			  saved.m_proxy->mapFromSource(saved.m_model->index_for_node(page));
			emit saved.m_tree->activated(idx);
			spin(200);
		}
		auto *v = page ? static_cast<fake_view *>(saved.m_views_by_id.value(page->id, nullptr))
		               : nullptr;
		check(v != nullptr, "the tab has a view to load in");
		if (v) {
			v->navigated_to(QUrl("https://example.com/moved"));
			v->finished_loading();
			spin(2000);   // the tree's write has run; the history's has not
			check(ok_hint && ok_hint->isVisible(),
			       "while the history write is pending, it says so");
			spin(4500);   // past the history's 5000 ms as well
			check(ok_hint && !ok_hint->isVisible(),
			       QString("and goes out once the history is written too (%1)")
			         .arg(ok_hint && ok_hint->isVisible()
			                ? QString("still showing \"%1\"").arg(ok_hint->text())
			                : QString("hidden")));
		}
	}

	section("tapping the address bar selects what is in it");

	// **What every browser does, and this did not.** Measured through the
	// real window: a tap put focus in the field and the cursor at character
	// 30 of a URL with nothing selected, while `Ctrl+L` on the same field
	// selected the lot. Reaching for the bar to go somewhere new meant
	// clearing a long address by hand, on a phone, on a touch keyboard.
	//
	// **Driven by events rather than by `QTest::mouseClick`, because the
	// offscreen platform cannot produce the input this depends on.**
	// Measured: a synthetic click there delivers focus as
	// `Qt::ActiveWindowFocusReason`, never `MouseFocusReason`, so the real
	// gesture is not reproducible here. Widening the widget to accept that
	// reason would have made a click-through test pass and put a defect in
	// the product -- alt-tab back to the window, click the bar, and the whole
	// address selects for a keystroke nobody made.
	//
	// So this asserts the contract the widget actually implements: a
	// mouse-caused focus followed by a release selects; other reasons do not;
	// and a release that already carries a selection keeps it.
	{
		address_line bar;
		bar.setText("https://example.invalid/a/long/path?q=1");
		bar.show();
		spin(80);

		auto press_release = [&](Qt::FocusReason why, bool with_selection) {
			bar.deselect();
			bar.setCursorPosition(0);
			QFocusEvent in(QEvent::FocusIn, why);
			QApplication::sendEvent(&bar, &in);
			// **Cleared after the focus event, before the release.** Qt
			// selects the contents itself on Tab, Backtab and Shortcut focus
			// -- which is exactly why this widget ignores those reasons --
			// so leaving it would measure Qt's selection and call it ours.
			// What is under test is only what the RELEASE does.
			bar.deselect();
			if (with_selection)
				bar.setSelection(3, 5);
			QMouseEvent up(QEvent::MouseButtonRelease, QPointF(20, 8),
			                QPointF(20, 8), Qt::LeftButton, Qt::NoButton,
			                Qt::NoModifier);
			QApplication::sendEvent(&bar, &up);
		};

		press_release(Qt::MouseFocusReason, false);
		check(bar.selectedText() == bar.text(),
		       QString("a click that brings focus selects the whole address "
		                "(%1 of %2 chars)")
		         .arg(bar.selectedText().size()).arg(bar.text().size()));

		// Spent: a second release, with no new focus, must not re-select.
		bar.deselect();
		QMouseEvent again(QEvent::MouseButtonRelease, QPointF(20, 8),
		                   QPointF(20, 8), Qt::LeftButton, Qt::NoButton,
		                   Qt::NoModifier);
		QApplication::sendEvent(&bar, &again);
		check(bar.selectedText().isEmpty(),
		       "a second click leaves the cursor where it was put");

		press_release(Qt::TabFocusReason, false);
		check(bar.selectedText().isEmpty(),
		       "arriving by Tab does not arm it -- Qt already selects there");

		press_release(Qt::ShortcutFocusReason, false);
		check(bar.selectedText().isEmpty(),
		       "nor by Ctrl+L, which selects on its own");

		press_release(Qt::ActiveWindowFocusReason, false);
		check(bar.selectedText().isEmpty(),
		       "nor by the window merely being activated");

		press_release(Qt::MouseFocusReason, true);
		check(bar.selectedText() != bar.text() && !bar.selectedText().isEmpty(),
		       QString("and a drag keeps the part it chose (%1)")
		         .arg(bar.selectedText()));
	}

	section("opening the tab tree shows the tab you are on");

	// **The tree keeps the scroll position it was left at**, which is right
	// while somebody is reading it and wrong the moment it is shown again.
	// Measured with 40 tabs and the current one at #35: opening the drawer
	// put the current row at y=665 in a viewport 493 tall, so a phone showed
	// its tab tree scrolled to somewhere the tab in front of you is not.
	//
	// The fixture scrolls the tree away deliberately. Activating a tab
	// already scrolls to it and closes the drawer, so without that the row
	// would be visible for a reason this section is not about, and the check
	// would pass whatever the code did.
	{
		main_window m(&factory, &policy, &filter);
		m.setGeometry(0, 0, 360, 640);
		m.show();
		spin(250);

		node *deep = nullptr;
		for (int i = 0; i < 40; ++i) {
			node *t = m.m_model->add_tab(nullptr, QString("tab %1").arg(i),
			                              QString("http://t%1.example/").arg(i));
			if (i == 35)
				deep = t;
		}
		spin(200);
		check(deep != nullptr, "forty tabs, and one of them well down the list");
		if (deep) {
			const QModelIndex idx =
			  m.m_proxy->mapFromSource(m.m_model->index_for_node(deep));
			emit m.m_tree->activated(idx);
			spin(300);
			m.m_tree->scrollToTop();
			spin(150);
			check(!m.m_tree->visualRect(idx).intersects(
			         m.m_tree->viewport()->rect()),
			       "scrolled away from it, the way a browsed list is left");

			if (m.m_drawer_action) m.m_drawer_action->trigger();
			spin(400);
			const QRect row = m.m_tree->visualRect(idx);
			check(row.height() > 0
			       && m.m_tree->viewport()->rect().intersects(row),
			       QString("and opening the drawer brings it back into view "
			                "(row y=%1, viewport %2 tall)")
			         .arg(row.y()).arg(m.m_tree->viewport()->height()));

			// **A window widened while the drawer is OPEN must not scroll.**
			// The tree was on screen throughout, so this is a change of
			// presentation rather than the tree being shown, and moving it
			// under somebody who scrolled it a moment ago is the surprise
			// rather than the fix. Asserted first, because a blanket
			// `reveal_current` in the mode switch would pass the case below
			// and quietly fail this one.
			m.m_tree->scrollToTop();
			spin(150);
			const int top_before = m.m_tree->verticalScrollBar()->value();
			m.setGeometry(0, 0, 1100, 720);
			spin(400);
			check(!m.m_drawer_mode, "a wide window leaves drawer mode");
			check(m.m_tree->verticalScrollBar()->value() == top_before,
			       QString("and an open drawer becoming a pane stays where it "
			                "was (%1 then %2)")
			         .arg(top_before)
			         .arg(m.m_tree->verticalScrollBar()->value()));

			// And the other way: shut the tree, go narrow, come back wide.
			// The tree was hidden and is being shown, so it reveals.
			m.setGeometry(0, 0, 360, 640);
			spin(400);
			check(m.m_drawer_mode && !m.m_drawer_open,
			       "narrow again, with the drawer shut");
			m.m_tree->scrollToTop();
			spin(150);
			m.setGeometry(0, 0, 1100, 720);
			spin(400);
			const QRect back = m.m_tree->visualRect(idx);
			check(back.height() > 0
			       && m.m_tree->viewport()->rect().intersects(back),
			       QString("a shut drawer becoming a pane shows the current "
			                "tab (row y=%1, viewport %2 tall)")
			         .arg(back.y()).arg(m.m_tree->viewport()->height()));
		}
	}

	section("a shut drawer is out of the keyboard's way, and can be opened by it");

	// **Two halves of one gap: the tab tree could not be opened from the
	// keyboard, and could be tabbed into while shut.**
	//
	// Measured on a 360-wide window before the fix. The toolbar button is
	// `NoFocus` under this style, so Tab never lands on it -- the chain was
	// tree, search, sort, address and round again, with the toolbar not in it
	// -- and the action carried no shortcut and appeared in no menu. The tab
	// tree, which is what this browser is, could be opened only with a
	// pointer.
	//
	// The same chain shows the other half: `tab_tree_view` was in it with the
	// drawer SHUT, because closing moves the sidebar to `-w` and leaves it
	// visible. One Tab from the address bar landed in a tree 295 pixels off
	// the left edge.
	//
	// That is the focus handover in the section below arriving by the other
	// road -- the handover covers the moment the drawer closes, this covers
	// every moment after it.
	{
		main_window m(&factory, &policy, &filter);
		m.setGeometry(0, 0, 360, 640);
		m.show();
		spin(250);
		check(m.m_drawer_mode, "360 pixels puts the window in drawer mode");

		check(m.m_drawer_action
		       && !m.m_drawer_action->shortcut().isEmpty(),
		       QString("the tab tree has a shortcut (%1)")
		         .arg(m.m_drawer_action
		                ? m.m_drawer_action->shortcut().toString() : "none"));

		// In a menu as well, because a shortcut nobody can discover is only
		// half an answer. The SAME action, so the two cannot disagree.
		bool in_menu = false;
		for (QMenu *mm : m.findChildren<QMenu *>())
			if (mm->actions().contains(m.m_drawer_action))
				in_menu = true;
		check(in_menu, "and is in a menu, where somebody can find it");

		// **That it is set is not that it works.** A QAction's shortcut is
		// `Qt::WindowShortcut` by default, which fires only for an action
		// reachable from the active window -- and this window is a QWidget,
		// not a QMainWindow, so the usual assumptions about where a toolbar
		// lives do not apply. Asserting the key sequence and stopping there
		// would pin the string and leave the feature untested.
		const bool was_open = m.m_drawer_open;
		QTest::keySequence(&m, QKeySequence("Ctrl+B"));
		spin(400);
		check(m.m_drawer_open != was_open,
		       QString("and pressing it actually opens the drawer (%1 -> %2)")
		         .arg(was_open ? "open" : "shut")
		         .arg(m.m_drawer_open ? "open" : "shut"));
		if (m.m_drawer_open)
			m.m_drawer_action->trigger();   // back to shut for what follows
		spin(400);

		// Shut: nothing of the sidebar is reachable by Tab.
		if (m.m_address) m.m_address->setFocus();
		spin(80);
		QStringList chain;
		bool in_sidebar = false;
		for (int i = 0; i < 12; ++i) {
			QTest::keyClick(QApplication::focusWidget(), Qt::Key_Tab);
			spin(20);
			QWidget *f = QApplication::focusWidget();
			if (!f) break;
			chain << f->metaObject()->className();
			if (m.m_sidebar->isAncestorOf(f)) in_sidebar = true;
		}
		check(!in_sidebar,
		       QString("a shut drawer is not in the tab chain (%1)")
		         .arg(chain.isEmpty() ? QString("nothing focusable")
		                               : chain.mid(0, 4).join(" -> ")));

		// Open: it is reachable again, or the fix has cost what it protects.
		if (m.m_drawer_action) m.m_drawer_action->trigger();
		spin(400);
		check(m.m_sidebar->isEnabled(),
		       "and an open one is back in it");

		// **The mirror: what the open drawer covers must leave the chain
		// too.** Measured with both open, Tab walked out of the drawer and
		// into the find input and its three buttons, every one of them behind
		// it -- the same fault as a shut drawer staying reachable, with the
		// covered widget on screen and the cover over it. The drawer is
		// treated as modal everywhere else here, so the keyboard leaving it
		// for something it stands in front of contradicts the rest.
		find_bar *fb = m.findChild<find_bar *>();
		check(fb != nullptr, "the window has a find bar to be covered");
		if (fb) {
			fb->show();
			spin(120);
			check(!fb->isEnabled(),
			       "which the open drawer takes out of the keyboard's reach");
			m.m_drawer_action->trigger();
			spin(400);
			check(fb->isEnabled(),
			       "and hands back when the drawer shuts");

			// **A page first, because `open_find` refuses without one** --
			// "Open a page first, there is nothing to search yet" -- and the
			// drawer close sits after that guard, correctly: with nothing to
			// search, dismissing the drawer would be gratuitous. The first
			// version of this section asserted against an empty window and
			// failed for that reason rather than for the behaviour.
			node *page = m.m_model->add_tab(nullptr, "a page",
			                                 "http://find.example/");
			check(page != nullptr, "a page to search");
			if (page) {
				const QModelIndex pidx =
				  m.m_proxy->mapFromSource(m.m_model->index_for_node(page));
				emit m.m_tree->activated(pidx);
				spin(200);
			}

			// **Ctrl+F with the drawer open used to do nothing visible.**
			// The bar is disabled while the drawer covers it, so `begin()`
			// showed an inert bar behind the drawer with nowhere for focus
			// to land. Searching the page means wanting to see the page, so
			// the drawer gets out of the way -- the same rule picking a tab
			// already follows.
			m.m_drawer_action->trigger();
			spin(400);
			check(m.m_drawer_open, "with the drawer open again");
			// Through the menu action, which is the door a person uses --
			// and which tests that it is still wired to this.
			QAction *find_act = nullptr;
			for (QAction *a : m.findChildren<QAction *>())
				if (a->text() == "Find on &Page")
					find_act = a;
			check(find_act != nullptr, "and Find on Page is on the menu");
			if (find_act)
				find_act->trigger();
			spin(300);
			check(!m.m_drawer_open,
			       "asking to find on the page closes the drawer");
			check(fb->isEnabled(),
			       "and leaves a find bar somebody can actually type in");

			// **Widening out of drawer mode with the drawer open.** That path
			// assigns `m_drawer_open` directly rather than calling
			// `set_drawer_open` -- `m_drawer_mode` is already false by then,
			// so it would return at the guard -- and so it restored the
			// sidebar by hand while knowing nothing about the find bar.
			// Measured before the fix: sidebar enabled, find bar still
			// disabled, `Ctrl+F` dead for the rest of the session with
			// nothing on screen to say why.
			//
			// The ordinary gesture, too: open the tab tree on a phone, then
			// turn it landscape.
			m.m_drawer_action->trigger();
			spin(400);
			check(m.m_drawer_open, "with the drawer open once more");
			check(!fb->isEnabled(), "and the find bar under it again");
			m.setGeometry(0, 0, 1100, 720);
			spin(400);
			check(!m.m_drawer_mode, "a wide window leaves drawer mode");
			check(fb->isEnabled(),
			       "and the find bar comes back with the drawer gone");
		}
	}

	section("the drawer takes the keyboard with it, both ways");

	// **The drawer covers the find bar, and focus did not know.**
	// `set_drawer_open` already syncs two consumers of its state -- the
	// toolbar toggle and the page's obscured flag -- and its own comment
	// names the family: two consumers and only the obvious one wired.
	// Keyboard focus was the third. Measured on a 360-wide phone:
	//
	//     open    drawer 0,61 295x557 over the find bar at 0,587 360x31,
	//             and `find_input` kept focus
	//     close   sidebar at x=-295, fully off screen, focus still in it
	//
	// The second is the ordinary path: picking a tab is what closes the
	// drawer, so every tab chosen on a phone left the keyboard on a tree
	// nobody can see.
	//
	// Asserted as "which side of the sidebar boundary is focus on", not as a
	// named widget, because what matters is that the keyboard is not pointed
	// at something the user cannot see -- and the widget that should hold it
	// differs between the two directions.
	{
		main_window m(&factory, &policy, &filter);
		m.setGeometry(0, 0, 360, 640);
		m.show();
		spin(200);

		check(m.m_drawer_mode, "360 pixels puts the window in drawer mode");

		find_bar *fb = m.findChild<find_bar *>();
		QLineEdit *in = fb ? fb->findChild<QLineEdit *>("find_input") : nullptr;
		check(in != nullptr, "and the find bar is there to be covered");
		if (fb) fb->show();
		if (in) in->setFocus();
		spin(150);
		check(in && in->hasFocus(), "with the search field holding the keyboard");

		if (m.m_drawer_action) m.m_drawer_action->trigger();
		spin(400);

		// The overlap is what makes the focus question matter, so it is
		// asserted rather than assumed -- a drawer that stopped covering the
		// find bar would make this section pass for the wrong reason.
		const QRect drawer(m.m_sidebar->mapTo(&m, QPoint(0, 0)),
		                    m.m_sidebar->size());
		const QRect field = in ? QRect(in->mapTo(&m, QPoint(0, 0)), in->size())
		                        : QRect();
		check(drawer.intersects(field),
		       "the open drawer does stand in front of that field");

		QWidget *f = QApplication::focusWidget();
		check(f && m.m_sidebar->isAncestorOf(f),
		       QString("so opening moves the keyboard into the drawer (%1)")
		         .arg(f ? f->metaObject()->className() : "none"));

		if (m.m_drawer_action) m.m_drawer_action->trigger();
		spin(400);
		const QRect gone(m.m_sidebar->mapTo(&m, QPoint(0, 0)),
		                  m.m_sidebar->size());
		check(gone.right() < 0,
		       QString("closing takes the sidebar off the screen (right edge "
		                "at %1)").arg(gone.right()));
		f = QApplication::focusWidget();
		check(!f || !m.m_sidebar->isAncestorOf(f),
		       QString("and the keyboard does not go with it (%1)")
		         .arg(f ? f->metaObject()->className() : "none"));
	}

	section("the settings lists keep their rows when the font grows");

	// **A pixel height is a row count that stops being one.** Both numbers
	// here were row counts at this machine's font -- 140 is exactly eight
	// rows (8 x 17 + 4) and 120 is a header plus five -- and neither survived
	// a font that is not this one. Measured before the change:
	//
	//     scale  font   exceptions (min 120)   results (max 140)
	//       1.0    17   header + 5 rows        8 rows
	//       1.5    24   header + 3 rows        5 rows
	//       2.0    33   header + 2 rows        4 rows
	//
	// Backwards, since somebody who has made the text bigger has not asked
	// for a shorter list -- and Android and every desktop accessibility
	// setting are that case.
	//
	// So the assertion is the ROW COUNT at two font sizes, not the pixels at
	// either. Pinning 120 and 140 is what was wrong; pinning 114 and 140
	// would be the same mistake with fresher numbers.
	{
		// **The dialog changes application state, and the section that
		// measures colours is 500 lines below this one.**
		//
		// Constructing and rejecting a `settings_dialog` applies a colour
		// scheme through `theme::active()` -- that is its job, and `reject()`
		// putting the stored one back is a behaviour this file tests
		// elsewhere. The cost is global: the first version of this section
		// left the application in the stored scheme, and the drawer handle's
		// contrast check further down went from 3.95:1 to **1.37:1** without
		// anything near it changing. It read as a regression in the handle.
		//
		// So the palette and the theme choice are saved and put back, the
		// same as the font. A section that reaches for a real dialog borrows
		// whatever that dialog touches.
		auto rows_at = [&](double scale, int *exc, int *res) {
			const QFont was = QApplication::font();
			const QPalette was_palette = QApplication::palette();
			const theme::choice was_choice =
			  theme::active() ? theme::active()->current()
			                   : theme::choice::system;
			QFont f = was;
			f.setPointSizeF(f.pointSizeF() * scale);
			QApplication::setFont(f);

			main_window w(&factory, &policy, &filter);
			settings_dialog dlg(w.m_players, w.m_downloads, w.m_torrents,
			                     w.m_ai, w.m_policy,
			                     w.m_filters, w.m_filters_path, w.m_consent,
			                     w.m_site_rules_path, &w, w.m_factory,
			                     w.m_annoyances);
			dlg.show();
			spin(200);

			QTreeWidget *ex = dlg.findChild<QTreeWidget *>("site_exceptions");
			QListWidget *rs = dlg.findChild<QListWidget *>("settings_results");
			const int fh = dlg.fontMetrics().height();
			*exc = (ex && fh) ? (ex->minimumHeight()
			                      - ex->header()->sizeHint().height()) / fh
			                   : -1;
			*res = (rs && fh) ? rs->maximumHeight() / fh : -1;
			dlg.reject();
			QApplication::setFont(was);
			if (theme::active())
				theme::active()->set_choice(was_choice);
			QApplication::setPalette(was_palette);
		};

		int e1 = 0, r1 = 0, e2 = 0, r2 = 0;
		rows_at(1.0, &e1, &r1);
		rows_at(2.0, &e2, &r2);

		check(e1 >= 5 && e2 >= 5,
		       QString("the exceptions list keeps five rows at both font "
		                "sizes (%1 then %2)").arg(e1).arg(e2));
		check(r1 >= 8 && r2 >= 8,
		       QString("and the results list keeps eight (%1 then %2)")
		         .arg(r1).arg(r2));
	}

	section("the find bar spends its width on the field, not on a round number");

	// **The same fault as the address bar, one row down.** `find_bar` gives
	// its input the leftover space (`addWidget(m_input, 1)`), so every fixed
	// width beside it comes out of what a person types into. On a 320-wide
	// phone that left the search box at 90 px, and 90 px of that row was a
	// label showing "1 of 9".
	//
	// The count label does need a stable width -- it changes on every
	// keystroke and everything to its right moves with it -- but 90 was a
	// round number with no reason recorded, and it is wrong in both
	// directions: too wide for the string in this font, and too NARROW on a
	// device whose font is larger, where it would elide the very message it
	// was sized for.
	//
	// So this asserts the RELATIONSHIP rather than either number: the floor
	// is what the widest fixed string needs and no more. A pinned 71 would go
	// stale the first time anything about the font changed, which is the
	// failure being fixed.
	{
		main_window phone(&factory, &policy, &filter);
		phone.setGeometry(0, 0, 320, 640);
		phone.show();
		spin(150);

		QLineEdit *input = phone.findChild<QLineEdit *>("find_input");
		check(input != nullptr, "the find bar has its input");
		if (input) {
			const int ph = input->fontMetrics().horizontalAdvance(
			                 input->placeholderText());
			check(input->minimumWidth() >= ph,
			       QString("whose floor shows the placeholder it was given "
			                "(%1 for %2)")
			         .arg(input->minimumWidth()).arg(ph));
		}

		QLabel *count = phone.findChild<QLabel *>("find_count");
		check(count != nullptr, "the find bar has its count label");
		if (count) {
			const int needs =
			  count->fontMetrics().horizontalAdvance(QStringLiteral("No matches"));
			check(count->minimumWidth() >= needs,
			       QString("whose floor fits the widest thing it shows "
			                "(%1 for %2)")
			         .arg(count->minimumWidth()).arg(needs));
			check(count->minimumWidth() <= needs + 8,
			       QString("and does not take more of the row than that "
			                "(%1 for %2)")
			         .arg(count->minimumWidth()).arg(needs));
		}
	}

	section("a phone leaves the address bar readable, and the buttons reachable");

	// **The address bar had no minimum, so it got whatever the buttons left.**
	// On a 320-wide phone that was 65 px -- about eight characters of the one
	// control a browser is mostly made of -- while eight icon buttons kept
	// their full width beside it.
	//
	// `k_address_min` gives it a floor, which spends the toolbar's overflow on
	// the buttons instead. That is only an improvement if the overflowed
	// buttons are still reachable, so this asserts both halves: the field is
	// wide enough to read a hostname in, and nothing has fallen off the bar
	// without the extension button appearing to hold it.
	//
	// The floor is asserted not to move the window's own minimum. It does not,
	// because the overflow happens inside the toolbar -- but that is a
	// property of `QToolBar` rather than something this code arranges, so it
	// is checked rather than assumed.
	{
		main_window phone(&factory, &policy, &filter);
		phone.setGeometry(0, 0, 320, 640);
		phone.show();
		spin(200);

		QToolBar *bar = phone.findChild<QToolBar *>();
		check(bar != nullptr, "the window has its toolbar");
		QLineEdit *addr = bar ? bar->findChild<QLineEdit *>() : nullptr;
		check(addr != nullptr, "which carries the address bar");

		// 105 px is the widest hostname measured (`www.example.com`) and 48 px
		// is what two inline actions take on Android -- see `k_address_min`.
		check(addr && addr->width() >= 105 + 48,
		       QString("the address bar keeps room for a hostname on a "
		                "320-wide phone (%1 px)")
		         .arg(addr ? addr->width() : -1));

		// Reachability: an action is either on the bar or in the extension
		// menu, and the extension button has to be there for the second.
		int off = 0;
		QList<QAction *> gone;
		for (QAction *a : bar ? bar->actions() : QList<QAction *>()) {
			if (a->isSeparator() || !a->isVisible()) continue;
			QWidget *w = bar->widgetForAction(a);
			if (!w || !w->isVisible()) { ++off; gone << a; }
		}
		// **A visible extension button is not reachability, and the first
		// version of this asserted it as though it were.** The verdict said
		// the buttons could be reached and the condition tested that a widget
		// called `qt_toolbar_ext_button` was on screen -- so a menu Qt filled
		// with nothing would have passed in the same words, with three
		// actions gone from the interface. It matters here rather than in
		// general: before the address bar was given a floor nothing
		// overflowed at 320, so this check certifies a consequence of that
		// change and has to look at it.
		//
		// Measured rather than recalled, because the wrong guess fails
		// silently in the shape of a finding: the extension button is a
		// `QToolBarExtension`, its `defaultAction()` is **null**, and the
		// actions live on `menu()`. Reaching for the default action would
		// have given a null menu and an empty list, which reads exactly like
		// the defect being hunted.
		QToolButton *ext =
		  bar ? bar->findChild<QToolButton *>("qt_toolbar_ext_button") : nullptr;
		QMenu *const spill = ext ? ext->menu() : nullptr;
		int reachable = 0;
		for (QAction *a : gone)
			if (spill && spill->actions().contains(a))
				++reachable;
		check(off == 0 || (ext && ext->isVisible() && reachable == off),
		       QString("%1 button(s) left the bar, and all %2 are in the "
		                "extension menu")
		         .arg(off).arg(reachable));

		// The control, without which the check above passes for a menu
		// holding every action there is: what is still on the bar must not
		// also be in the spill. Measured at 0 on a bar with ten actions and
		// two of them showing.
		int doubled = 0;
		for (QAction *a : bar ? bar->actions() : QList<QAction *>()) {
			if (a->isSeparator() || !a->isVisible()) continue;
			QWidget *g = bar->widgetForAction(a);
			if (g && g->isVisible() && spill && spill->actions().contains(a))
				++doubled;
		}
		check(doubled == 0,
		       QString("and the menu holds only what left, not everything "
		                "(%1 on the bar and in the menu)")
		         .arg(doubled));

		// **No pin on the window's own minimum here.** One stood at 223 and
		// measured the menu bar in whatever font the machine had -- 228 on
		// one desktop, 233 in CI -- rather than anything the address bar
		// does, and it kept CI red for a month. Dropped on the holder's word
		// (2026-11-03). What it stood for is held by the overflow checks
		// above, which move when the address bar's floor moves, and by the
		// next section's bound of 320: the window lays itself out on a small
		// phone.
	}

	section("the window fits a small phone, and a hint does not decide that");

	// **A sentence was setting the browser's minimum width.** The empty-page
	// hint is a page of the stack, and an unwrapped QLabel asks for its
	// longest line in one piece -- so its request travelled up through the
	// stack and the splitter and became the window's own floor. Measured at
	// **353** against a 360-pixel phone, and against 320 for a smaller one or
	// a split screen, it did not fit at all.
	//
	// Asserted on the layout's minimum rather than on the widget's size,
	// because `resize` is honoured until something re-lays-out and the layout
	// wins the moment anything does -- the same reason `try_phone` reads the
	// floor rather than what it just assigned.
	{
		main_window narrow(&factory, &policy, &filter);
		narrow.setGeometry(0, 0, 320, 640);
		narrow.show();
		spin(150);

		QLabel *hint = narrow.findChild<QLabel *>("placeholder");
		check(hint != nullptr, "the window has its empty-page hint");
		check(hint && hint->wordWrap(),
		       "which wraps, so its minimum is a word and not a sentence");

		const QSize floor = narrow.layout() ? narrow.layout()->minimumSize()
		                                     : QSize(-1, -1);
		check(floor.width() > 0 && floor.width() <= 320,
		       QString("and the window can lay itself out on a 320-pixel "
		                "screen (floor %1)").arg(floor.width()));
		// The number that made the case, kept beside the verdict so a later
		// reader sees it drifting back up before it crosses.
		std::printf("        window layout floor %dx%d\n",
		             floor.width(), floor.height());
	}

	section("Show narrows the tree, and a save made meanwhile keeps your folds");
	{
		QTemporaryDir scratch;
		const QString dir = scratch.path();
		const QString tree = dir + "/tree.txt";
		{
			QFile f(tree);
			f.open(QIODevice::WriteOnly | QIODevice::Text);
			// One was seen after it was made, so loading warms it; Two never
			// was, and stays a row (warming loads only tabs somebody has
			// been in).
			f.write("- [f1] folder | Kept open\n"
			        "  - [t1] unopened_tab | One | https://one.example/"
			        " | created=2026-01-01T09:00:00 | seen=2026-01-02T09:00:00\n"
			        "- [f2] folder | Kept shut\n"
			        "  - [t2] unopened_tab | Two | https://two.example/\n");
		}
		{
			QSettings v(dir + "/view.ini", QSettings::IniFormat);
			v.setValue("open_folders", "f1");
			v.sync();
		}
		{
			main_window w(&factory, &policy, &filter);
			check(w.load_tree(tree), "a tree with one folder open and one shut");
			w.show();
			spin(200);
			const auto shown = [&](const char *id) {
				node *n = w.m_model->node_by_id(id);
				return n && w.m_proxy->mapFromSource(w.m_model->index_for_node(n)).isValid();
			};
			// Loading the tree warms the tab that was used, so One is open
			// and Two is not.
			w.m_show_box->setCurrentIndex(1);   // open tabs
			spin(50);
			check(shown("t1") && shown("f1") && !shown("t2") && !shown("f2"),
			      "Open tabs shows the open one and its folder only");
			w.m_show_box->setCurrentIndex(2);   // not yet opened
			spin(50);
			check(!shown("t1") && shown("t2") && shown("f2"),
			      "and Not yet opened the other");
			w.m_show_box->setCurrentIndex(3);   // sites with their own settings
			spin(50);
			check(!shown("t1") && !shown("t2"), "no site has settings of its own yet");
			policy.set_setting("two.example", policy::feature::javascript,
			                   policy::setting::block);
			spin(50);
			check(shown("t2") && shown("f2") && !shown("t1"),
			      "blocking JavaScript on one site shows its tab at once");
			policy.set_setting("two.example", policy::feature::javascript,
			                   policy::setting::unset);
			spin(50);
			check(!shown("t2"), "and setting it back to Default hides it again");
			w.m_show_box->setCurrentIndex(4);   // suspended tabs
			spin(50);
			const auto *empty = w.m_tree->viewport()->findChild<QLabel *>("tree_empty");
			check(!shown("t1") && !shown("t2") && empty && empty->isVisible() &&
			          empty->text().startsWith("No tabs of that kind"),
			      QString("Suspended tabs: none yet, and the empty tree says the "
			              "Show choice did it, not a search (%1)")
			          .arg(empty ? empty->text().section('\n', 0, 0) : QString("no label")));
			{
				// The flat list beside it is narrowed by the same choice and
				// says the same; its overlay follows its own model, so it is
				// asked of the text rather than of whether the hidden list
				// is drawn.
				const auto *flat_empty =
				  w.m_flat->viewport()->findChild<QLabel *>("empty_state");
				check(w.m_flat->model()->rowCount() == 0 && flat_empty &&
				          flat_empty->text().startsWith("No tabs of that kind"),
				      QString("and the flat list, empty too, says the same (%1)")
				          .arg(flat_empty ? flat_empty->text().section('\n', 0, 0)
				                          : QString("no label")));
			}
			{
				// One suspended in the shut folder: it arrives, open.
				node *two = w.m_model->node_by_id("t2");
				two->type = node_type::suspended_tab;
				w.m_model->refresh_node(two);
				spin(50);
				const QModelIndex f2 = w.m_proxy->mapFromSource(
				  w.m_model->index_for_node(w.m_model->node_by_id("f2")));
				check(shown("t2") && shown("f2") && w.m_tree->isExpanded(f2),
				      QString("a tab suspended meanwhile appears, its folder open to "
				              "show it (%1 %2 %3 type %4)").arg(shown("t2")).arg(shown("f2"))
				          .arg(w.m_tree->isExpanded(f2)).arg(int(two->type)));
				two->type = node_type::unopened_tab;
				w.m_model->refresh_node(two);
				spin(50);
			}
			w.m_show_box->setCurrentIndex(2);
			spin(50);
			w.m_view_timer->start(0);
			spin(100);
		}
		QSettings v(dir + "/view.ini", QSettings::IniFormat);
		check(v.value("open_folders").toString() == "f1",
		      QString("the save made while filtered kept the folds as left (%1)")
		          .arg(v.value("open_folders").toString()));
		check(v.value("show").toInt() == 2, "and the Show choice itself");
		{
			main_window back(&factory, &policy, &filter);
			back.load_tree(tree);
			back.show();
			spin(200);
			check(back.m_show_box->currentIndex() == 2, "which comes back");
			back.m_show_box->setCurrentIndex(0);
			spin(50);
			node *shut = back.m_model->node_by_id("f2");
			node *open = back.m_model->node_by_id("f1");
			check(back.m_tree->isExpanded(back.m_proxy->mapFromSource(back.m_model->index_for_node(open))) &&
			          !back.m_tree->isExpanded(back.m_proxy->mapFromSource(back.m_model->index_for_node(shut))),
			      "and All gives back the folder open and the folder shut");
		}
	}

	section("a dragged drawer width comes back the width it was");

	// **The round trip nothing covered.** The width is written by
	// `save_view_state` and read by `restore_view_state`, and both halves
	// existing is not the same as the value arriving in time to be used:
	// `restore_view_state` calls `restoreGeometry` first, and a saved geometry
	// that is already narrow puts the window into drawer mode *during* that
	// call -- fifteen lines before `drawer_width` is read. The drawer is then
	// laid out from the formula, and the width somebody dragged is applied
	// only if something happens to lay it out again later.
	//
	// Driven through a real file rather than by calling the two functions,
	// because the ordering is the whole question and calling them in the order
	// you want proves nothing about the order the window uses.
	{
		QTemporaryDir scratch;   // see "a window will not save over a tree"
		const QString dir = scratch.path();
		const QString tree = dir + "/tree.txt";
		{
			QFile f(tree);
			f.open(QIODevice::WriteOnly | QIODevice::Text);
			f.write("- [t1] unopened_tab | A tab | https://example.com/\n");
		}
		{
			QSettings v(dir + "/view.ini", QSettings::IniFormat);
			// A window that was already narrow when it was put away, which is
			// the case that reads the width too late -- and a width the
			// formula would never produce, so agreement cannot be luck:
			// 0.82 * 360 is 295 and the cap is 420.
			QByteArray geom;
			{
				main_window sizer(&factory, &policy, &filter);
				sizer.setGeometry(0, 0, 360, 800);
				geom = sizer.saveGeometry();
			}
			v.setValue("geometry", QString::fromLatin1(geom.toBase64()));
			v.setValue("drawer_width", 250);
			v.setValue("tree_visible", true);
			v.sync();
		}

		main_window back(&factory, &policy, &filter);
		back.setGeometry(0, 0, 360, 800);
		check(back.load_tree(tree), "a window restored from a saved narrow view");
		back.show();
		spin(300);
		check(back.m_drawer_mode,
		      QString("came back narrow (%1 wide)").arg(back.width()));
		check(back.m_drawer_width == 250,
		      QString("and read the width that was saved (%1)")
		              .arg(back.m_drawer_width));
		check(back.m_sidebar && back.m_sidebar->width() == 250,
		      QString("and the drawer is that wide rather than the formula's "
		               "%1 (got %2)")
		              .arg(qMin(int(back.width() * 0.82), 420))
		              .arg(back.m_sidebar ? back.m_sidebar->width() : -1));
		back.close();
		spin(100);

		// **And the same load into a window that is already on screen**, which
		// is the case that does not get rescued. Above, the width arrives late
		// -- `restoreGeometry` puts the window into drawer mode fifteen lines
		// before `drawer_width` is read -- and the `show()` that follows
		// resizes, which lays the drawer out again with the value by then in
		// hand. A window that is already shown gets no such second chance, so
		// this asks the same question with the side effect removed.
		//
		// The tree is loadable from the menu at any time, so this is a path a
		// person takes rather than a hypothetical.
		{
			main_window live(&factory, &policy, &filter);
			live.setGeometry(0, 0, 360, 800);
			live.show();
			spin(200);
			check(live.m_drawer_mode, "a window already on screen and narrow");
			check(live.load_tree(tree), "loads a saved view into it");
			spin(200);
			check(live.m_drawer_width == 250,
			      QString("the width is read (%1)").arg(live.m_drawer_width));
			check(live.m_sidebar && live.m_sidebar->width() == 250,
			      QString("and applied without waiting for a resize (got %1, "
			               "formula %2)")
			              .arg(live.m_sidebar ? live.m_sidebar->width() : -1)
			              .arg(qMin(int(live.width() * 0.82), 420)));
			live.close();
			spin(100);
		}

		QDir(dir).removeRecursively();
	}

	section("what happens to an open drawer when the window changes");

	// TWO CASES, and the first version of this file asserted the wrong one.
	//
	// Leaving drawer mode is not a rotation the drawer survives: entering
	// narrow mode calls `set_drawer_open(false, false)`, so a window that goes
	// wide and comes back starts closed by design. The first version asserted
	// the drawer was still on screen after that round trip, found it parked at
	// x=-295..-1, and would have reported a defect. -295 is the closed
	// position for a 360-wide window: `move(m_drawer_open ? 0 : -w, top)`.
	// The test was wrong, not the window.
	//
	// The case `resizeEvent` actually names in its comment -- "a rotation
	// while it is open must not leave it half off" -- is a width change that
	// STAYS narrow, where the drawer is not closed and has to be repositioned
	// by hand. That is the one nothing had run.
	w.resize(360, 800);
	spin(60);
	check(w.m_drawer_mode, "back to a narrow window");

	if (w.m_drawer_action) w.m_drawer_action->trigger();
	spin(400);   // the drawer slides
	check(w.m_drawer_open, "the drawer opened");

	{
		const QRect open_at = w.m_sidebar->geometry();
		check(open_at.left() == 0,
		      QString("an open drawer starts at the left edge: x=%1").arg(open_at.left()));

		// Still narrow, so the drawer stays open and must follow the window.
		// 500 is under the 620 threshold; a foldable's cover screen and a
		// tiled half-window both land in this range.
		w.resize(500, 700);
		spin(200);

		check(w.m_drawer_mode, "500 is still narrow, so this is not a mode change");
		check(w.m_drawer_open, "and the drawer is still open");

		const QRect after = w.m_sidebar->geometry();
		check(after.left() == 0 && after.right() < w.width(),
		      QString("the open drawer is fully on screen after the change: "
		              "x=%1..%2 in a window %3 wide")
		              .arg(after.left()).arg(after.right()).arg(w.width()));
		check(after.width() == qMin(int(w.width() * 0.82), 420),
		      QString("and took the new width's share: %1 of %2")
		              .arg(after.width()).arg(w.width()));
		check(after.bottom() <= w.height(),
		      QString("and does not run off the bottom: y=%1..%2 of %3")
		              .arg(after.top()).arg(after.bottom()).arg(w.height()));

		// **Reported from use: "I can't resize the right side of the tab
		// window when in mobile mode."** A splitter pane has a handle and an
		// overlay has none, so the edge that is draggable at 700 pixels stops
		// being draggable at 500 -- and the width was a formula recomputed on
		// every resize, with nothing able to change it.
		//
		// Driven by sending the grip the events a finger sends, because that
		// is the whole of the feature: a widget on the edge that turns a drag
		// into a width.
		QWidget *grip = w.m_sidebar->findChild<QWidget *>("drawer_grip");
		check(grip != nullptr, "the drawer has a grip on its right edge");
		if (grip) {
			check(grip->isVisible() && grip->x() + grip->width() == after.width(),
			      QString("sitting on that edge: x=%1..%2 of a drawer %3 wide")
			              .arg(grip->x()).arg(grip->x() + grip->width())
			              .arg(after.width()));

			const int was = w.m_sidebar->width();
			const QPoint from(grip->mapToGlobal(QPoint(grip->width() / 2, 20)));
			QMouseEvent press(QEvent::MouseButtonPress, QPointF(2, 20), from,
			                   Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
			QApplication::sendEvent(grip, &press);
			QMouseEvent drag(QEvent::MouseMove, QPointF(2, 20),
			                  from + QPoint(-90, 0),
			                  Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
			QApplication::sendEvent(grip, &drag);
			spin(60);
			check(w.m_sidebar->width() == was - 90,
			      QString("dragging it narrows the drawer by what was dragged "
			               "(%1 -> %2, wanted %3)")
			              .arg(was).arg(w.m_sidebar->width()).arg(was - 90));

			// **And the width survives the next resize**, which is the half a
			// formula would undo: before this, every `resizeEvent` recomputed
			// the drawer from the window and any chosen width was gone at the
			// next rotation.
			const int chosen = w.m_sidebar->width();
			w.resize(520, 700);
			spin(120);
			check(w.m_sidebar->width() == chosen,
			      QString("and survives a resize rather than being recomputed "
			               "(%1 after a change to %2 wide)")
			              .arg(w.m_sidebar->width()).arg(w.width()));

			// Bounded, because a drawer dragged to nothing cannot be grabbed
			// again and one dragged past the window leaves no page to tap on
			// to close it -- the only way back on a phone.
			QMouseEvent press2(QEvent::MouseButtonPress, QPointF(2, 20),
			                    grip->mapToGlobal(QPoint(2, 20)),
			                    Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
			QApplication::sendEvent(grip, &press2);
			QMouseEvent huge(QEvent::MouseMove, QPointF(2, 20),
			                  grip->mapToGlobal(QPoint(2, 20)) + QPoint(9000, 0),
			                  Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
			QApplication::sendEvent(grip, &huge);
			spin(60);
			check(w.m_sidebar->width() <= w.width() - 48,
			      QString("dragged past the window it stops with page left to "
			               "tap: %1 of %2").arg(w.m_sidebar->width()).arg(w.width()));

			// **And it draws a handle, because a drag target nobody can see
			// is one nobody finds.** The report behind all of this was "I
			// can't resize the right side of the tab window when in mobile
			// mode", and making the edge draggable answers half of it: a
			// person who could not resize it has no way to learn that they
			// now can. Asserted by rendering the widget and looking, rather
			// than by trusting that a paint handler exists -- an empty
			// paintEvent and a drawn one differ only in the pixels.
			{
				QImage shot(grip->size(), QImage::Format_ARGB32);
				shot.fill(Qt::transparent);
				// **Without `DrawWindowBackground`, which is the default and
				// fills the whole widget.** With it, every pixel came back
				// opaque and the "is it a handle or a rule" check read
				// 616 of 617 -- measuring `render`'s own background fill
				// rather than anything the paint handler drew. `DrawChildren`
				// alone leaves only what was painted.
				grip->render(&shot, QPoint(), QRegion(),
				              QWidget::DrawChildren);
				int marked = 0, top = shot.height(), bottom = -1;
				for (int y = 0; y < shot.height(); ++y)
					for (int x = 0; x < shot.width(); ++x)
						if (qAlpha(shot.pixel(x, y)) > 0) {
							++marked;
							top = qMin(top, y);
							bottom = qMax(bottom, y);
						}
				check(marked > 0,
				      QString("the grip draws a handle (%1 pixel(s) marked)")
				              .arg(marked));
				// Centred rather than anywhere: a mark at the very top would
				// pass a "something was drawn" check and look like a glitch.
				const int mid = shot.height() / 2;
				check(bottom > 0 && top < mid && bottom > mid,
				      QString("centred on the edge (%1..%2 of %3)")
				              .arg(top).arg(bottom).arg(shot.height()));
				// And short: full height is the line of chrome the earlier
				// comment refused, and on a phone it would cost real page.
				// Measured before it is asserted: a handle nobody can see is
				// the same as no handle, and "some pixels changed" does not
				// say it is visible.
				{
					auto lum = [](const QColor &c) {
						auto ch = [](double v) {
							v /= 255.0;
							return v <= 0.03928 ? v / 12.92
							                     : std::pow((v + 0.055) / 1.055, 2.4);
						};
						return 0.2126 * ch(c.red()) + 0.7152 * ch(c.green())
						     + 0.0722 * ch(c.blue());
					};
					// **A handle nobody can see is the same as no handle**,
					// so the mark is required to clear WCAG 2.1's 3:1 for a
					// user-interface component against the ground it is drawn
					// on. Measured across this palette's shading roles when
					// the floor was chosen: Mid 1.73:1, Dark 2.30:1, Shadow
					// 3.95:1, WindowText 18.26:1. Mid was the first choice and
					// this check is what refused it.
					//
					// The ratio is printed as well as asserted, because a
					// number beside a verdict is what lets somebody reading a
					// later run see it drifting before it crosses.
					const QColor mark = grip->palette().color(QPalette::Shadow);
					const QColor ground = grip->palette().color(QPalette::Window);
					const double a = lum(mark), b = lum(ground);
					const double ratio = (qMax(a, b) + 0.05) / (qMin(a, b) + 0.05);
					std::printf("        handle %s on %s\n",
					             qPrintable(mark.name()), qPrintable(ground.name()));
					check(ratio >= 3.0,
					       QString("and clears 3:1 against the drawer it sits on "
					                "(%1:1)").arg(ratio, 0, 'f', 2));
				}
				check(bottom - top < shot.height() / 2,
				      QString("and is a handle rather than a rule (%1 of %2 "
				               "tall)").arg(bottom - top).arg(shot.height()));
			}

			// **The grip is on the edge the scrollbar is also on**, and it is
			// raised above the tree so that a press lands on it rather than on
			// a row. That is what makes the drag work and it is exactly what
			// would take a scrollbar's presses away: a phone with more tabs
			// than fit has a vertical scrollbar at the right edge of the tree,
			// which is where a 14-pixel grip sits.
			//
			// Asked with enough rows to force the bar to appear, because with
			// none it is hidden and the question cannot arise -- the shape of
			// a check that passes for the wrong reason.
			for (int i = 0; i < 40; ++i)
				w.m_model->add_tab(nullptr, QString("row %1").arg(i),
				                    QString("http://e%1.example/").arg(i));
			spin(120);
			QScrollBar *bar = w.m_tree->verticalScrollBar();
			check(bar && bar->isVisible(),
			      QString("40 rows put a scrollbar on the tree (visible=%1)")
			              .arg(bar && bar->isVisible()));
			if (bar && bar->isVisible()) {
				// **Waited for, not slept for.** The grip moves aside when the
				// scrollbar appears, through a deferred layout; a full run on a
				// loaded machine measured it once before it had moved (grip
				// 458..471 over a bar at 453..466) after the fixed 120 ms, and
				// twice alone it passed. Polled to two seconds instead, so a
				// grip that genuinely stays on the bar still fails.
				auto grip_rect = [&] {
					return QRect(grip->mapTo(w.m_sidebar, QPoint(0, 0)), grip->size());
				};
				auto bar_rect = [&] {
					return QRect(bar->mapTo(w.m_sidebar, QPoint(0, 0)), bar->size());
				};
				for (int i = 0; i < 40 && grip_rect().intersects(bar_rect()); ++i)
					spin(50);
				const QRect grip_at = grip_rect();
				const QRect bar_at  = bar_rect();
				check(!grip_at.intersects(bar_at),
				      QString("and the grip does not sit on top of it "
				               "(grip x=%1..%2, scrollbar x=%3..%4)")
				              .arg(grip_at.left()).arg(grip_at.right())
				              .arg(bar_at.left()).arg(bar_at.right()));
			}
		}
	}

	section("leaving drawer mode closes it, and it can be opened again");

	{
		// The behaviour the first version mistook for a defect, asserted as
		// what it is -- so a change that started leaving the drawer open
		// across a mode change shows up here as a decision somebody made
		// rather than as a mystery.
		w.resize(800, 360);
		spin(200);
		check(!w.m_drawer_mode, "a wide window has no drawer");
		check(!w.m_drawer_open, "and leaving drawer mode closes it");
		check(w.m_sidebar->parentWidget() == w.m_splitter,
		      "the sidebar went back into the splitter");

		w.resize(360, 800);
		spin(200);
		check(w.m_drawer_mode && !w.m_drawer_open,
		      "coming back to narrow starts with the drawer closed");
		check(w.m_sidebar->geometry().right() < 0,
		      QString("parked fully off the left edge rather than half on: "
		              "x=%1..%2")
		              .arg(w.m_sidebar->geometry().left())
		              .arg(w.m_sidebar->geometry().right()));

		// And the button still works after all of that, which is the thing a
		// person would actually notice.
		if (w.m_drawer_action) w.m_drawer_action->trigger();
		spin(400);
		check(w.m_drawer_open, "the drawer opens again after the round trip");
		check(w.m_sidebar->geometry().left() == 0,
		      QString("and comes back to the left edge: x=%1")
		              .arg(w.m_sidebar->geometry().left()));
	}

	// **The loader refusing is half the fix; the window not writing is the
	// half that saves the file.** `test_tree` proves `tree_outline::load`
	// returns nothing for a tree it could not read. That proves a function.
	// What destroyed data was the caller: `m_tree_path` is assigned near the
	// top of `load_tree`, before the load runs, so a failed load used to leave
	// every writer in the window pointed at a file whose contents it had never
	// seen -- and closing the window wrote an empty tree over it.
	//
	// So this drives the whole path: an unreadable tree, a real window, a real
	// close, and the bytes on disk read back afterwards.
	section("a window will not save over a tree it could not read");
	if (geteuid() == 0) {
		std::printf("  skip  running as root, which can read anything\n");
	} else {
		// **Its own directory rather than a fixed name in the shared one.**
		// Run straight out of `build-make` -- which is what debugging one
		// suite looks like -- this section HUNG rather than failed:
		// `/tmp/hydra-rotation-unreadable` was there from another user's run
		// three weeks earlier, `removeRecursively` could not clear it, the
		// fixture file could not be created, both statuses went unread, and
		// the window below sat in its event loop until it was killed.
		//
		// The Makefile sets TMPDIR to a directory the runner owns for exactly
		// this reason, so `make test` was never affected -- which is the
		// shape `running-code.md` names: a guard in a recipe does not protect
		// the person whose binary is already misbehaving, and that is the
		// person who runs a driver by hand.
		QTemporaryDir scratch;
		const QString dir = scratch.path();
		const QString path = dir + "/tree.txt";
		{
			QFile f(path);
			const bool wrote =
			    f.open(QIODevice::WriteOnly | QIODevice::Text) &&
			    f.write("- [tab] something the user cares about | "
			             "https://example.com/\n") > 0;
			// Read, because a fixture that was not written is not a fixture:
			// every check below would then be measuring a file that is not
			// there, and the first symptom was a hang rather than a red line.
			check(wrote && scratch.isValid(),
			      QString("the unreadable-tree fixture is there to make "
			               "unreadable (%1)")
			          .arg(wrote ? dir : f.errorString()));
		}
		const QByteArray before = [&] {
			QFile f(path); f.open(QIODevice::ReadOnly); return f.readAll();
		}();
		QFile::setPermissions(path, QFile::Permissions());

		{
			main_window unreadable(&factory, &policy, &filter);
			check(!unreadable.load_tree(path),
			      "load_tree refuses a tree it cannot read");

			// **Refusing the file must not cost the session its saves.**
			// Clearing the path protected the tree and left every writer a
			// silent no-op, which is how a browser ran for hours with none
			// of its tabs reaching disk. It takes a name beside the tree
			// instead, so the unreadable file is still untouched and this
			// session has somewhere to go.
			check(unreadable.m_tree_path == path + ".new",
			       QString("and saves beside it instead of nowhere (%1)")
			         .arg(unreadable.m_tree_path.isEmpty()
			                ? QString("nothing at all")
			                : QFileInfo(unreadable.m_tree_path).fileName()));

			// **A slashless url argument used to walk through the directory
			// check.** `argument_url` calls only file, http and https pages,
			// so every other scheme arrives here as a tree path -- and a
			// magnet has no slash, so the directory it appears to sit in is
			// the working directory, which always exists. The tree then came
			// up empty with every writer pointed at the working directory.
			// These refuse before `m_tree_path` is assigned, so they leave
			// the cleared path above alone.
			check(!unreadable.load_tree("magnet:?xt=urn:btih:notatree"),
			      "and refuses a magnet handed to it as a tree");
			check(!unreadable.load_tree("mailto:someone@example.invalid"),
			      "and a mailto, which has no slash either");

			// The control, in a window of its own. A path for a tree not
			// written yet is a new tree rather than a url and must still be
			// accepted -- but a successful load assigns `m_tree_path`, and
			// doing that to this window would aim its close at another file,
			// leaving the assertion below (that an unreadable tree is not
			// written over) passing for a reason unrelated to the refusal.
			{
				main_window fresh(&factory, &policy, &filter);
				check(fresh.load_tree(dir + "/brand-new-tree.txt"),
				       "while a plain path for a tree not yet written is "
				       "accepted");
			}
			unreadable.show();
			spin(150);
			// The close is the point: this is the path that used to write an
			// empty tree back over the file.
			unreadable.close();
			spin(150);
		}

		QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner);
		const QByteArray after = [&] {
			QFile f(path); f.open(QIODevice::ReadOnly); return f.readAll();
		}();
		check(after == before,
		      QString("and the file survived the window closing (%1 bytes, was "
		               "%2)").arg(after.size()).arg(before.size()));
		check(after.contains("something the user cares about"),
		      "with the tab that was in it still named");
		// And the session it could not open for is on disk beside it, which
		// is the half that clearing the path used to lose.
		check(QFileInfo::exists(path + ".new"),
		       QString("while this session was written to %1")
		         .arg(QFileInfo(path + ".new").fileName()));

		// **A second failed session must not take the first one's rescue.**
		// Two unreadable starts in a row would otherwise keep the second
		// session's tabs and lose the first's, which is the defect this whole
		// branch exists to avoid, repeated one file along.
		{
			const QByteArray first_rescue = [&] {
				QFile f(path + ".new"); f.open(QIODevice::ReadOnly);
				return f.readAll();
			}();
			QFile::setPermissions(path, QFile::Permissions());
			main_window second(&factory, &policy, &filter);
			check(!second.load_tree(path),
			       "a second session still cannot read the tree");
			check(second.m_tree_path != path + ".new",
			       QString("and takes a name of its own (%1)")
			         .arg(QFileInfo(second.m_tree_path).fileName()));
			QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner);
			const QByteArray still = [&] {
				QFile f(path + ".new"); f.open(QIODevice::ReadOnly);
				return f.readAll();
			}();
			check(still == first_rescue,
			       QString("leaving the first rescue as it was (%1 bytes, was "
			                "%2)").arg(still.size()).arg(first_rescue.size()));
		}
	}

	// **And when there is no tree at all, which is the one case the rescue
	// above cannot reach.** `load_tree` refuses a url-shaped argument and a
	// path whose directory does not exist *before* assigning anything, so
	// `m_tree_path` stays empty -- and then every writer in this window is
	// guarded on a path it never got. `main()` falls back to the personal tree
	// for exactly that, and dropped the fallback's own return value, so a
	// machine where app data cannot be written reached the state the fallback
	// exists to prevent with nothing said about it but the *first* attempt's
	// stderr line. A desktop launch has no terminal to show that in.
	section("a window with nowhere to save says so in the window");
	{
		// The reproduction main() meets needs an unwritable app-data directory,
		// which is a machine state rather than a fixture. So the state is made
		// the way load_tree makes it -- a refusal that assigns no path -- and
		// the report is driven directly, which is the half that was missing.
		main_window w(&factory, &policy, &filter);
		check(!w.load_tree("magnet:?xt=urn:btih:notatree"),
		       "a refusal that assigns no path");
		check(w.m_tree_path.isEmpty(),
		       QString("leaves the window with nowhere to write (%1)")
		         .arg(w.m_tree_path.isEmpty() ? QString("nothing")
		                                       : w.m_tree_path));
		check(!w.m_status->currentMessage().contains("Nothing will be saved"),
		       "and load_tree alone says nothing in the window, which is the gap");

		// Set the latch first. A fresh window has it false already, so
		// asserting it false afterwards would pass whether or not the warning
		// clears it -- the vacuous pass this file keeps finding in its own
		// checks rather than in the code.
		w.m_page_note = true;
		w.warn_no_tree("/nonexistent/where-it-would-have-gone.txt");
		check(w.m_status->currentMessage().contains("Nothing will be saved"),
		       QString("the warning is in the window (%1)")
		         .arg(w.m_status->currentMessage()));
		check(w.m_status->currentMessage().contains("where-it-would-have-gone"),
		       "naming the file it last tried, since two paths were attempted");
		check(!w.m_page_note,
		       "and not as a page note, so the next navigation cannot retire a "
		       "line that is true for the whole session");

		// **The control, and it caught a wrong version of this.** `load_tree`
		// returns false for two different states, and the other one -- refused
		// a file it could not read, rescued to a `.new` name beside it --
		// saves perfectly well. A warning keyed on the return value alone
		// announced that nothing would be saved to a session that was saving.
		if (geteuid() == 0) {
			std::printf("  skip  running as root, which can read anything\n");
		} else {
			QTemporaryDir scratch;   // see "a window will not save over a tree"
			const QString dir = scratch.path();
			const QString path = dir + "/tree.txt";
			{
				QFile f(path);
				f.open(QIODevice::WriteOnly | QIODevice::Text);
				f.write("- [tab] something | https://example.com/\n");
			}
			QFile::setPermissions(path, QFile::Permissions());
			main_window rescued(&factory, &policy, &filter);
			check(!rescued.load_tree(path),
			       "a tree it cannot read is also refused");
			check(rescued.m_tree_path == path + ".new",
			       "and rescued to a name beside it, so this session saves");
			rescued.m_page_note = true;
			rescued.warn_no_tree(path);
			check(!rescued.m_status->currentMessage()
			          .contains("Nothing will be saved"),
			       QString("and is not told that nothing will be saved (%1)")
			         .arg(rescued.m_status->currentMessage()));
			check(rescued.m_page_note,
			       "with the page note left alone, since nothing was said");
			QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner);
			QDir(dir).removeRecursively();
		}
	}

	// **The same defect as the tree, in the five stores beside it.** Each one
	// loads a file at startup and saves it back later, and each answers "there
	// is nothing here yet" and "I could not read what is here" with the same
	// `false`. Treating the second as the first leaves the store empty with
	// its path still set, and the next save writes that emptiness over the
	// file.
	//
	// `keep_or_disown` is the caller-side fix and it needed no new state: the
	// writers are all guarded by `isEmpty()` already, so giving up the path is
	// the whole of it. This drives it through a real window and a real close,
	// because the store tests prove functions and what destroys a file is the
	// caller.
	section("a store whose file will not parse is not written over");
	{
		QTemporaryDir scratch;   // see "a window will not save over a tree"
		const QString dir = scratch.path();
		const QString tree = dir + "/tree.txt";
		{
			QFile f(tree);
			f.open(QIODevice::WriteOnly | QIODevice::Text);
			f.write("- [t1] unopened_tab | A tab | https://example.com/\n");
		}

		// Two of the five, chosen because they fail differently: the policy is
		// refused by its `hydra/kind` marker, the consent rules by the same
		// marker *and* through a caller that used to substitute defaults and
		// then save them back over the file it had not read.
		struct { const char *name; QByteArray body; } files[] = {
			{ "policy.ini",     "this is not an ini file at all\n" },
			{ "site-rules.ini", "{ \"rules\": [] }\n" },
		};
		QList<QByteArray> before;
		for (const auto &spec : files) {
			QFile f(dir + "/" + spec.name);
			f.open(QIODevice::WriteOnly);
			f.write(spec.body);
			f.close();
			before.append(spec.body);
		}

		{
			main_window w2(&factory, &policy, &filter);
			check(w2.load_tree(tree),
			      "the tree itself still loads, so the window is usable");
			w2.show();
			spin(150);
			w2.close();
			spin(150);
		}

		// **Only the first of these two proves the guard, and the sabotage is
		// what said so.** With `keep_or_disown` reverted, `policy.ini` went
		// from 31 bytes to 406 -- a full default policy written over the
		// user's file, which is the destruction this exists to stop.
		// `site-rules.ini` stayed at 16 bytes with the guard sabotaged too,
		// because nothing writes the consent rules on close: that store is
		// saved only from the settings dialog, which this test never opens.
		//
		// So the second row is a true assertion that cannot fail, and it is
		// kept for what it does cover -- that a garbage `site-rules.ini` does
		// not stop the window starting or closing -- and named for that
		// rather than left looking like proof of a guard it never reaches.
		// Its guard is the same one line, and the fixture that reaches its
		// writer is the section below -- through the settings dialog, which
		// is the only thing that saves that store.
		int i = 0;
		for (const auto &spec : files) {
			QFile f(dir + "/" + spec.name);
			f.open(QIODevice::ReadOnly);
			const QByteArray now = f.readAll();
			const bool proves_guard = i == 0;
			check(now == before[i],
			      QString(proves_guard
			                ? "%1 was left exactly as it was (%2 bytes, was %3)"
			                : "%1 survived startup and close, though nothing "
			                  "here writes it (%2 bytes, was %3)")
			          .arg(spec.name).arg(now.size()).arg(before[i].size()));
			++i;
		}
	}

	// **The same guard, reached by a file that is not damaged at all.** The
	// section above feeds the stores garbage; this one feeds them a perfectly
	// well-formed policy file from a *newer build*, which is the case
	// `hydra/format` exists for and which nothing read. Read in part and then
	// rewritten by `save()`'s `clear()`, it would lose every rule for a feature
	// this build does not have -- so the refusal has to reach the same
	// `keep_or_disown` and leave the file alone.
	section("a policy file from a newer build is left alone, not truncated");
	{
		QTemporaryDir scratch;   // see "a window will not save over a tree"
		const QString dir = scratch.path();
		const QString tree = dir + "/tree.txt";
		{
			QFile f(tree);
			f.open(QIODevice::WriteOnly | QIODevice::Text);
			f.write("- [t1] unopened_tab | A tab | https://example.com/\n");
		}
		const QByteArray body =
		  "[hydra]\nformat=99\nkind=policy\n\n"
		  "[sites]\nexample.com=javascript:block, somethingNew:block\n";
		const QString pol = dir + "/policy.ini";
		{
			QFile f(pol);
			f.open(QIODevice::WriteOnly);
			f.write(body);
		}

		{
			main_window w(&factory, &policy, &filter);
			check(w.load_tree(tree), "the tree loads, so the window is usable");
			check(w.m_policy_path.isEmpty(),
			       QString("and the policy path is given up rather than kept "
			                "(%1)")
			         .arg(w.m_policy_path.isEmpty() ? QString("given up")
			                                        : w.m_policy_path));
			check(w.m_status &&
			          w.m_status->currentMessage().contains("could not be read"),
			       QString("with the window saying so (%1)")
			         .arg(w.m_status ? w.m_status->currentMessage() : QString()));
			w.show();
			spin(150);
			w.close();
			spin(150);
		}

		QFile after(pol);
		after.open(QIODevice::ReadOnly);
		const QByteArray now = after.readAll();
		check(now == body,
		       QString("the file is exactly as it was, including the rule this "
		                "build cannot represent (%1 bytes, was %2)")
		         .arg(now.size()).arg(body.size()));
		check(now.contains("somethingNew"),
		       "and the unknown feature's rule is still in it");
		QDir(dir).removeRecursively();
	}

	// **The fixture the section above said was missing.** That one asserted
	// `site-rules.ini` was unchanged after a window closed, and the sabotage
	// showed the assertion could not fail: nothing writes the consent rules on
	// close, because that store is saved only from the settings dialog. So it
	// proved the guard for `policy.ini` and nothing at all for this one.
	//
	// This reaches the writer. The dialog is built exactly as
	// `main_window::open_settings` builds it -- same arguments, same order,
	// `m_site_rules_path` included -- so what is under test is the real chain:
	// `load_tree` gives up the path, the window hands the empty path to the
	// dialog, and the dialog's own `isEmpty()` check declines to write.
	//
	// **The control is the part that matters**, and it is why the earlier row
	// was worth so little. Asserting "the file did not change" passes equally
	// for a guard that works and for a button that was never wired to a save.
	// So the same click is made with a path that was kept, against a file
	// deleted first: if it comes back, the writer really does fire, and the
	// silence in the other half means something.
	section("the consent rules are not written over when unread");
	if (geteuid() == 0) {
		std::printf("  skip  running as root\n");
	} else {
		// The sibling names below become children of the scratch directory,
		// so they go with it: `scratch.path() + "-bad"` would be a directory
		// beside the one QTemporaryDir removes, and nothing would clear it.
		QTemporaryDir scratch;
		const QString dir = scratch.path();

		// Built exactly as main_window::open_settings does.
		auto forget_imported_via_dialog = [](main_window *w) {
			settings_dialog dlg(w->m_players, w->m_downloads, w->m_torrents,
			                     w->m_ai, w->m_policy,
			                     w->m_filters, w->m_filters_path,
			                     w->m_consent, w->m_site_rules_path, w,
			                     w->m_factory);
			auto *forget = dlg.findChild<QPushButton *>("rules_forget");
			if (forget)
				forget->click();
			return forget != nullptr;
		};

		auto make_tree = [&](const QString &d) {
			QDir(d).removeRecursively();
			QDir().mkpath(d);
			QFile f(d + "/tree.txt");
			f.open(QIODevice::WriteOnly | QIODevice::Text);
			f.write("- [t1] unopened_tab | A tab | https://example.com/\n");
			return d + "/tree.txt";
		};

		// The case: a rules file that will not parse.
		{
			const QString d = dir + "/bad";
			const QString tree = make_tree(d);
			const QString rules = d + "/site-rules.ini";
			const QByteArray junk = "this is not an ini file at all\n";
			{ QFile f(rules); f.open(QIODevice::WriteOnly); f.write(junk); }

			main_window w2(&factory, &policy, &filter);
			check(w2.load_tree(tree), "the window opens on a good tree");
			check(w2.m_site_rules_path.isEmpty(),
			      "and has given up the rules file it could not read");
			check(forget_imported_via_dialog(&w2),
			      "the Forget imported button is there and was pressed");
			spin(50);

			QFile back(rules);
			back.open(QIODevice::ReadOnly);
			const QByteArray now = back.readAll();
			check(now == junk,
			      QString("the file it could not read is byte-identical "
			               "(%1 bytes, was %2)").arg(now.size()).arg(junk.size()));
		}

		// **And the case the marker does not cover.** The loader tells its own
		// file from somebody else's by a `hydra/kind` marker, and a file
		// damaged in the *middle* still has its header -- so the marker reads,
		// and QSettings hands back the rules it managed to parse. Measured on
		// this Qt: two entries with a broken line between them come back as
		// two, with `status()` reporting FormatError that nothing was asking
		// for, because `status()` only becomes meaningful after `allKeys()`
		// forces the parse. The loader would then have replaced what it held
		// with the surviving half.
		//
		// Written by the real writer and then corrupted, rather than typed
		// out here: a hand-built INI that does not match what `save` emits
		// would test the fixture rather than the loader.
		{
			const QString d = dir + "/half";
			QDir(d).removeRecursively();
			QDir().mkpath(d);
			const QString path = d + "/site-rules.ini";

			site_rules written = site_rules::defaults();
			site_rule one;
			one.kind = "container"; one.value = "#banner"; one.host = "a.example";
			site_rule two;
			two.kind = "reject";    two.value = "No thanks"; two.host = "b.example";
			written.add(one);
			written.add(two);
			check(written.save(path), "a rules file is written by its own writer");

			QFile src(path);
			src.open(QIODevice::ReadOnly);
			QByteArray body = src.readAll();
			src.close();
			const int cut = body.indexOf("\n2\\");
			check(cut > 0, "with a second entry to damage the file between");
			if (cut > 0) {
				body.insert(cut + 1, "this line is broken\n");
				QFile out(path);
				out.open(QIODevice::WriteOnly | QIODevice::Truncate);
				out.write(body);
			}

			site_rules held = site_rules::defaults();
			site_rule keep;
			keep.kind = "container"; keep.value = "#keep"; keep.host = "c.example";
			held.add(keep);
			const int before = held.all().size();
			check(!held.load(path),
			      "a rules file damaged in the middle is refused, marker or no");
			check(held.all().size() == before,
			      QString("and what was held is untouched (%1 -> %2)")
			          .arg(before).arg(held.all().size()));

			// The control: the undamaged file must load, or the refusal above
			// is a loader that refuses everything.
			site_rules fresh;
			check(fresh.load(d + "/site-rules-good.ini") == false,
			      "a path with no file is refused too");
			check(written.save(d + "/site-rules-good.ini"),
			      "the same rules written again, undamaged");
			// **Loaded, then measured, then asserted -- in that order and in
			// separate statements.** Written as one expression this read
			// `back.all().size()` for the message and called `back.load()` in
			// the condition, and C++ does not say which runs first: the first
			// draft printed "0 rules" beside a check that had passed, because
			// the message was computed before the load.
			site_rules back;
			const bool loaded = back.load(d + "/site-rules-good.ini");
			const int got = back.all().size();
			check(loaded && got == written.all().size(),
			      QString("and that one loads whole (%1 of %2 rules)")
			          .arg(got).arg(written.all().size()));
		}

		// **The control.** Same button, same dialog, a path that was kept --
		// and the file deleted first, so its reappearance is proof the click
		// reaches a writer at all.
		{
			const QString d = dir + "/good";
			const QString tree = make_tree(d);
			const QString rules = d + "/site-rules.ini";
			{
				site_rules seed = site_rules::defaults();
				site_rule r;
				r.kind  = "selector";
				r.value = ".cookie-banner";
				r.host  = "example.com";
				seed.add(r);
				check(seed.save(rules), "a real rules file is written");
			}

			main_window w3(&factory, &policy, &filter);
			check(w3.load_tree(tree), "the window opens on a good tree");
			check(!w3.m_site_rules_path.isEmpty(),
			      "and keeps a rules file it could read");

			check(QFile::remove(rules), "the file is removed before the click");
			check(forget_imported_via_dialog(&w3), "the same button is pressed");
			spin(50);
			check(QFileInfo::exists(rules),
			      "and it comes back, so the click really does reach a writer");
		}

	}

	// **A window hands its observers back.** `request_filter::add_observer` had
	// a counterpart nothing called anywhere in the tree -- found by grepping
	// for callers per method, which is the only way this shape shows up: the
	// interface is complete, which is exactly what is not wrong with it.
	//
	// The observers belong to the window and go when it does; the filter is
	// declared beside the window and outlives it. So a filter that saw a
	// second window kept four dangling pointers from the first, and `notify`
	// dereferences every entry with no check. One window is made in `main`, so
	// the running program never reached it -- this suite did, holding sixteen
	// observers of which twelve were freed by the end.
	section("a window gives its observers back to the filter");
	{
		policy_engine  own_policy;
		request_filter own_filter(&own_policy);
		check(own_filter.observer_count() == 0,
		      QString("a fresh filter has none (%1)")
		          .arg(own_filter.observer_count()));

		int during = -1;
		{
			main_window w4(&factory, &own_policy, &own_filter);
			during = own_filter.observer_count();
		}

		// **The middle number is the control**, and without it the last
		// assertion is worthless: a count of zero after the window is exactly
		// what a filter nothing ever registered with reports, so a test that
		// only checked the end would pass against a window that registers
		// nothing at all.
		//
		// Asserted exactly rather than "more than none", deliberately. If a
		// fifth observer is added later without a matching removal, the end
		// count catches it -- and this one fails too, which is what points at
		// the pair rather than at the symptom.
		check(during == 4,
		      QString("a live window has registered its four (%1)").arg(during));
		check(own_filter.observer_count() == 0,
		      QString("and the filter is empty again once it has gone (%1)")
		          .arg(own_filter.observer_count()));
	}

	// **Asked for from the desktop: the tabs show/hide button on desktop too.**
	// It existed only on a narrow window, where the tree is a drawer over the
	// page. On a wide one the tree is a splitter pane and the only way to get
	// it out of the way was to drag the splitter shut -- which is not the same
	// offer, gives nothing to press to get it back, and leaves no button whose
	// state says which way round things are.
	section("the tab tree can be hidden and brought back on a wide window");
	{
		main_window w5(&factory, &policy, &filter);
		w5.resize(900, 600);
		w5.show();
		spin(120);

		check(!w5.m_drawer_mode, "a 900px window is not in drawer mode");
		check(w5.m_sidebar && w5.m_sidebar->isVisible(),
		      "and the tree is showing to begin with");
		check(w5.m_drawer_action && w5.m_drawer_action->isChecked(),
		      "with the button checked to say so");

		// Widen the pane first, so restoring it can be shown to give back
		// what was there rather than a default that happens to match.
		w5.m_splitter->setSizes({420, 480});
		spin(60);
		const int widened = w5.m_splitter->sizes().value(0);
		check(widened > 300,
		      QString("the pane can be sized by hand (%1)").arg(widened));

		w5.m_drawer_action->trigger();
		spin(60);
		check(w5.m_sidebar && !w5.m_sidebar->isVisible(),
		      "pressing it hides the tree");
		check(!w5.m_drawer_action->isChecked(),
		      "and the button says so");

		w5.m_drawer_action->trigger();
		spin(60);
		check(w5.m_sidebar && w5.m_sidebar->isVisible(),
		      "pressing it again brings the tree back");
		const int restored = w5.m_splitter->sizes().value(0);
		check(restored == widened,
		      QString("at the width it had, not a default (%1, was %2)")
		          .arg(restored).arg(widened));

		// **The button is the only checkable thing in this toolbar**, which is
		// what made the held-contrast fix impossible to look at: everything
		// else here acts and returns, and what toggles lives in menus where a
		// tick says it instead.
		check(w5.m_drawer_action->isCheckable(),
		      "and it is a toggle, so its state is visible on the toolbar");
	}

	// **A review loop with no way to finish an item.** `consent_blocker`
	// records a banner nothing could answer and the dialog turns one of its
	// labels into a rule -- and nothing removed the label afterwards. The row
	// stayed, offering the same buttons, with the count under the table
	// unchanged and all of it still there the next time the dialog opened. A
	// person working down the list could not see what they had dealt with.
	//
	// Found from the other end: `found_unanswerable` was emitted and connected
	// to nothing anywhere in the tree, which is what sent anybody to read this
	// code at all.
	// **Each bridge's name is stated twice, and nothing made the two agree.**
	// The C++ registers the object under `bridge_name()`; the injected script
	// reaches it by writing the name out again -- `objs.hydraConsent`,
	// `objs.hydraCosmetic`, `objs.hydraMse`. Rename the one in the header and
	// the script looks up a property that is not there, `bridge` is undefined,
	// and the page silently reports nothing: no compile error, and nothing
	// offline that would notice.
	//
	// Checked as a string because the script is one. This needs no engine and
	// no page, which is why it belongs here rather than in a live driver --
	// the drivers that exercise these bridges end to end would catch a rename,
	// but only on a machine that can run them, and only after a page loads.
	section("each injected script looks up the bridge it is registered as");
	{
		const struct { const char *what; QString js; const char *name; } bridges[] = {
			{ "consent",  consent_blocker::script_source(),
			  consent_blocker::bridge_name() },
			{ "cosmetic", cosmetic_filters::script_source(),
			  cosmetic_filters::bridge_name() },
			// The relay is the half that talks to the bridge; the hook runs
			// in the page's own world and reaches it through the relay.
			{ "mse relay", mse_tap::relay_source(), mse_tap::bridge_name() },
		};
		for (const auto &b : bridges) {
			// The script has to be there at all: an empty source would pass a
			// `contains` on any name, which is the shape this file keeps
			// finding.
			check(b.js.size() > 100,
			       QString("the %1 script has a body (%2 chars)")
			         .arg(b.what).arg(b.js.size()));
			check(b.js.contains(QLatin1String(b.name)),
			       QString("and the %1 script names the bridge it is "
			                "registered as (%2)").arg(b.what).arg(b.name));
		}
	}

	section("a banner leaves the review list once it has taught a rule");
	{
		policy_engine  pol;
		consent_blocker blocker(&pol);
		blocker.set_page_host("example.com");
		blocker.report_unhandled("Godta alle\tAvvis alle");
		check(blocker.unhandled().size() == 1,
		      QString("a banner nothing answered is recorded (%1)")
		          .arg(blocker.unhandled().size()));

		// One label of two: the banner stays, because it still has something
		// left to teach.
		check(blocker.forget_unhandled("example.com", "Avvis alle"),
		      "the label that became a rule is dropped");
		check(blocker.unhandled().size() == 1,
		      "the banner stays while it has another label to offer");
		check(!blocker.unhandled().first().contains("Avvis alle"),
		      "but that label is gone from it");
		check(blocker.unhandled().first().contains("Godta alle"),
		      "and the other one is not");

		// The last one takes the row with it: a host with no labels left is
		// nothing to review.
		check(blocker.forget_unhandled("example.com", "Godta alle"),
		      "the last label is dropped too");
		check(blocker.unhandled().isEmpty(),
		      QString("and the banner goes with it (%1 left)")
		          .arg(blocker.unhandled().size()));

		// **Two controls.** A label that was never there must not report a
		// drop, or the return value says nothing; and the host field must not
		// be matched as though it were one of its own button labels.
		blocker.report_unhandled("example.com\tOK");
		check(!blocker.forget_unhandled("example.com", "not a label here"),
		      "a label that is not there is not reported as dropped");
		check(!blocker.forget_unhandled("other.example", "OK"),
		      "and neither is one on a host that was never recorded");
	}

	// **Through the dialog, because the blocker agreeing with itself proves
	// nothing about the caller.** The section above shows `forget_unhandled`
	// works; this shows the button a person presses actually reaches it. That
	// is the gap the tree keeps finding -- a correct function with nothing
	// calling it -- and it is the one the previous section could not see.
	section("learning a rule from the dialog takes the banner off the list");
	{
		policy_engine   pol;
		consent_blocker blocker(&pol);
		blocker.set_page_host("example.com");
		blocker.report_unhandled("Avvis alle");
		check(blocker.unhandled().size() == 1, "one banner is waiting");

		consent_dialog dlg(&blocker, QString(), nullptr);
		auto *list = dlg.findChild<QTreeWidget *>("banners");
		auto *reject = dlg.findChild<QPushButton *>("learn_reject");
		check(list && reject, "the dialog has the list and the refuse button");
		if (list && reject && list->topLevelItemCount() == 1) {
			QTreeWidgetItem *top = list->topLevelItem(0);
			check(top->childCount() == 1,
			      QString("the banner offers its label (%1)")
			          .arg(top->childCount()));
			list->setCurrentItem(top->child(0));
			spin(30);
			check(reject->isEnabled(),
			      "and the button turns on for a label, not a host");
			reject->click();
			spin(30);
			check(blocker.unhandled().isEmpty(),
			      QString("pressing it takes the banner off the list (%1 left)")
			          .arg(blocker.unhandled().size()));
			check(list->topLevelItemCount() == 0,
			      "and the table it was in no longer shows it");
		}
	}

	// The signal that led there now has a listener: the menu entry carries the
	// count, which is what `Media (%1)` and the capture entry already do.
	section("the menu says how many banners are waiting");
	{
		main_window w6(&factory, &policy, &filter);
		check(w6.m_banners_action != nullptr, "there is a review entry");
		const QString quiet = w6.m_banners_action->text();
		check(!quiet.contains('('),
		      QString("with no count while nothing is waiting (%1)").arg(quiet));

		// **Through a real view now, because the count is fed a new way.**
		// The shared blocker used to be the bridge and the aggregator both,
		// and reporting to it refreshed the badge directly. Now each view has
		// its own blocker and the window aggregates what they find; the badge
		// is refreshed by that aggregation. So the report has to come from a
		// view's blocker, which is also the fix: a tab reports under its own
		// host, not the front tab's.
		auto show6 = [&](node *n) -> fake_view * {
			const QModelIndex idx =
			  w6.m_proxy->mapFromSource(w6.m_model->index_for_node(n));
			emit w6.m_tree->activated(idx);
			spin(200);
			return static_cast<fake_view *>(
			  w6.m_views_by_id.value(n->id, nullptr));
		};
		w6.resize(900, 600);
		w6.show();
		spin(150);

		node *front = w6.m_model->add_tab(nullptr, "front",
		                                   "https://front.example/");
		fake_view *vf = front ? show6(front) : nullptr;
		node *back = w6.m_model->add_tab(nullptr, "back",
		                                  "https://back.example/");
		fake_view *vb = back ? show6(back) : nullptr;   // back is now in front
		// Put the first tab back in front, so the tab that reports below is a
		// genuine background tab -- the case the shared blocker got wrong.
		if (vf) show6(front);
		// Re-read after the second activation and the switch back: either
		// can have evicted the other at a low cap.
		vf = live_view(w6, front);
		vb = live_view(w6, back);
		const bool va_ok = vf != nullptr, vb_ok = vb != nullptr;
		if (!va_ok || !vb_ok) {
			std::printf("  --    the live-view cap is below 2, so a genuine background tab cannot exist and this section cannot ask its question\n");
		} else {
			check(vf && vb, "two tabs");

			const QString cn = consent_blocker::bridge_name();
			auto *cb = vb ? qobject_cast<consent_blocker *>(
			                  vb->bridges.value(cn, nullptr)) : nullptr;
			check(cb != nullptr, "the background tab has a consent blocker");
			if (cb) {
				// The background tab (back.example) finds a banner it cannot
				// answer, while front.example is the current view.
				cb->report_unhandled("Godta alle\tAvvis alle");
				spin(50);
				const QString loud = w6.m_banners_action->text();
				check(loud.contains("(1)"),
				      QString("and a count once one is (%1)").arg(loud));
				// The list the dialog reads holds it under the tab's OWN host,
				// not the front tab's -- the whole point of the fix.
				const QStringList rows = w6.m_consent->unhandled();
				check(rows.size() == 1 &&
				       rows.first().startsWith("back.example\t"),
				       QString("recorded under the reporting tab's host (%1)")
				         .arg(rows.isEmpty() ? QString("(none)")
				                              : rows.first().section('\t', 0, 0)));
			}
		}
	}

	// **A record of where somebody has been, with no way to remove it.**
	// `annoyance_log`'s own header says `clear_host` and `clear_all` "exist
	// for that" -- for letting a person read and clear what the Annoyed button
	// filed -- and nothing in the program called either. Only the tests did.
	// The file holds the host, the address that was open and a timestamp.
	//
	// It gets its own control rather than joining cookies, because
	// `forget_shell_caches` states the rule: forgetting is about what browsing
	// left behind, not about undoing decisions, and a report is something a
	// person went to the trouble of filing.
	section("the reports somebody filed can be cleared from inside Hydra");
	{
		main_window w7(&factory, &policy, &filter);
		check(w7.m_annoyances != nullptr, "the window keeps an annoyance log");

		annoyance_report r;
		r.host = "example.com";
		r.page = "https://example.com/article";
		w7.m_annoyances->add(r);
		check(w7.m_annoyances->all().size() == 1, "with a report in it");

		// Built exactly as `open_settings` builds it, so what is under test is
		// the dialog the person actually gets.
		settings_dialog dlg(w7.m_players, w7.m_downloads, w7.m_torrents,
		                     w7.m_ai, w7.m_policy,
		                     w7.m_filters, w7.m_filters_path, w7.m_consent,
		                     w7.m_site_rules_path, &w7, w7.m_factory,
		                     w7.m_annoyances);
		// **This connection stands in for the window's, and that is the
		// limit of what the section proves.** `main_window::open_settings`
		// makes its own dialog and `exec()`s it, so the real handler -- which
		// also writes the file -- is not reachable from here without a modal
		// nothing can answer. What is checked is that pressing Clear with the
		// box ticked emits, which is the half that was missing entirely; the
		// window's six lines are read rather than run.
		QObject::connect(&dlg, &settings_dialog::annoyance_reports_cleared,
		                  &w7, [&w7] {
			                  w7.m_annoyances->clear_all();
		                  });

		auto *box = dlg.findChild<QCheckBox *>("clear_reports");
		auto *go  = dlg.findChild<QPushButton *>("clear_now");
		check(box && go, "the privacy page offers the control and a button");
		if (box && go) {
			check(!box->isChecked(),
			      "off by default, because these are not a site's leavings");

			// Only the reports, so nothing is asked of the engine -- and the
			// cookie and cache boxes start ticked, so they have to be cleared
			// or this would delete more than it is testing.
			if (auto *c = dlg.findChild<QCheckBox *>("clear_cookies"))
				c->setChecked(false);
			if (auto *c = dlg.findChild<QCheckBox *>("clear_cache"))
				c->setChecked(false);
			box->setChecked(true);

			// **The confirmation is modal and would hang a headless run**, so
			// it is answered from a timer. Yes rather than Cancel, because
			// Cancel is the default button and a run that failed to find the
			// dialog would otherwise pass by doing nothing.
			QTimer::singleShot(120, [] {
				if (auto *m =
				        qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
					m->button(QMessageBox::Yes)->click();
			});
			go->click();
			spin(500);

			check(w7.m_annoyances->all().isEmpty(),
			      QString("clearing takes the reports with it (%1 left)")
			          .arg(w7.m_annoyances->all().size()));
		}

		// The control for the control: with no log supplied there is nothing
		// to clear, so the checkbox must not be offered at all rather than
		// sitting there doing nothing.
		settings_dialog bare(w7.m_players, w7.m_downloads, w7.m_torrents,
		                      w7.m_ai, w7.m_policy,
		                      w7.m_filters, w7.m_filters_path, w7.m_consent,
		                      w7.m_site_rules_path, &w7, w7.m_factory,
		                      nullptr);
		check(bare.findChild<QCheckBox *>("clear_reports") == nullptr,
		      "and it is absent when there is no log to clear");
	}

	// **Every field of `view_settings` has to be driven by something.** The
	// struct carries in-class defaults and `apply_policy` builds a fresh one
	// on every navigation, so a field it forgets silently takes the default
	// instead of the policy -- and that is not hypothetical here. The comment
	// beside `s.scrollbars` records it happening: the bars defaulted to true,
	// every re-apply handed them back, and an unattended kiosk screen grew
	// scrollbars the moment it followed a link.
	section("what the policy says reaches the page");
	{
		policy_engine  pol;
		request_filter filt(&pol);
		main_window w8(&factory, &pol, &filt);
		w8.resize(900, 600);

		using F = policy::feature;
		const F driven[] = { F::javascript, F::images, F::autoplay, F::popups,
		                     F::webrtc_local, F::fingerprinting };
		for (auto f : driven)
			pol.set_setting("blocked.example", f, policy::setting::block);
		for (auto f : driven)
			pol.set_setting("allowed.example", f, policy::setting::allow);

		auto settings_for = [&](const char *host) {
			w8.open_url(QUrl(QString("https://%1/page").arg(host)));
			spin(120);
			view_settings out;
			for (auto *v : w8.m_views_by_id)
				if (auto *f = dynamic_cast<fake_view *>(v))
					if (f->settings_applied > 0 && f->url().host() == host)
						out = f->last_settings;
			return out;
		};

		const view_settings blocked = settings_for("blocked.example");
		const view_settings allowed = settings_for("allowed.example");

		check(!blocked.webrtc_local && allowed.webrtc_local,
		      "and WebRTC's local addresses follow the same rule");
		// Inverted: blocking exact readings is what puts the noise in.
		check(blocked.fingerprint_noise && !allowed.fingerprint_noise,
		      "and the fingerprint noise is in where exact readings are blocked");
		// A file has no host, so this one is a rule under a name of its own.
		check(!allowed.local_scripts, "and no site's rule lets a local file run scripts");
		pol.set_setting("local-files", F::javascript, policy::setting::allow);
		check(settings_for("blocked.example").local_scripts,
		      "only a rule named for local files does");
		check(!blocked.javascript && !blocked.images && !blocked.autoplay &&
		          !blocked.popups,
		      QString("a blocked site gets none of them (js=%1 img=%2 auto=%3 "
		               "pop=%4)").arg(blocked.javascript).arg(blocked.images)
		          .arg(blocked.autoplay).arg(blocked.popups));

		// **The control, and the reason the line above is not enough.** Every
		// field defaults somewhere, so "all false" would also be produced by a
		// struct nobody filled in if the defaults happened to be false. The
		// pair is what says the policy reached the page.
		check(allowed.javascript && allowed.images && allowed.autoplay &&
		          allowed.popups,
		      QString("and an allowed one gets all of them (js=%1 img=%2 "
		               "auto=%3 pop=%4)").arg(allowed.javascript)
		          .arg(allowed.images).arg(allowed.autoplay)
		          .arg(allowed.popups));

		// **A field added later must not be able to slip past the pair
		// above.** They name four fields by hand, so a fifth would be
		// unmentioned and untested -- which is exactly how `scrollbars` got
		// its own comment. This fails to compile when the struct grows, and
		// the message says what to do about it.
		static_assert(sizeof(view_settings) == 8,
		               "view_settings gained or lost a field: drive it from "
		               "apply_policy and name it in the two checks above, or "
		               "say here why it is not policy's to set");
	}

	// **The gap the previous change left open, closed.** `filter_dialog` got
	// the same destructor as `extractor_dialog` and nothing drove it: the
	// two-dialog fixture lives in `test_extloop`, which is the extractor's,
	// and four identical lines is an argument rather than evidence.
	//
	// The hazard is the same one. `ai_provider::finished` carries no request
	// identity and the provider outlives every dialog that asks, so a reply
	// still in flight when this closes lands on whatever is connected next.
	section("the filter dialog takes its question with it too");
	{
		stub_ai prov;
		filter_signals sig;
		filter_list list;

		{
			filter_dialog first(&sig, &list, &prov, "site.example");
			for (QPushButton *b : first.findChildren<QPushButton *>())
				if (b->text().contains("Send"))
					b->setEnabled(true), b->click();
		}
		check(prov.cancelled == 1,
		      QString("closing it cancels what it asked (%1)")
		          .arg(prov.cancelled));

		// And the half that says why the counter is not enough: a second
		// dialog must not be handed the first one's answer.
		filter_dialog second(&sig, &list, &prov, "site.example");
		spin(150);
		// **Asserted on a widget that is there**, or the check passes for a
		// dialog with no such widget at all -- which is what the first draft
		// of this did, looking for a `QPlainTextEdit` named "proposal" that
		// `filter_dialog` does not have.
		auto *rules = second.findChild<QTreeWidget *>();
		check(rules != nullptr, "the second dialog has a proposals list");
		check(rules && rules->topLevelItemCount() == 0,
		      QString("and nothing was put in it (%1 row(s))")
		          .arg(rules ? rules->topLevelItemCount() : -1));
	}

	// **Another tool's answer is not this dialog's.** The provider is shared
	// and its `finished` carries no request identity, so a reply to a
	// question this dialog never asked -- an investigation's, a reading's --
	// reached it and was parsed as rules.
	section("the filter dialog ignores a reply it did not ask for");
	{
		stub_ai prov;
		filter_signals sig;
		filter_list list;
		filter_dialog open(&sig, &list, &prov, "site.example");
		emit prov.finished("||ads.example.com^");
		spin(50);
		auto *rules = open.findChild<QTreeWidget *>();
		check(rules && rules->topLevelItemCount() == 0,
		      QString("nothing is proposed from it (%1 row(s))")
		          .arg(rules ? rules->topLevelItemCount() : -1));
	}

	// **An undone rule is not offered again** (sec 12: "this rule broke the
	// site" feeds back as a negative signal). The revert removed the rule
	// and forgot it, so the same proposal came back as new.
	section("a rule undone because it broke a site is not proposed again");
	{
		const QString path = QDir::temp().filePath(
		  QString("hydra-undone-%1.txt").arg(QCoreApplication::applicationPid()));
		{
			filter_list keep;
			keep.mark_undone("||ads.example.com^", "site.example");
			check(keep.save(path), "the list with the record saves");
		}
		filter_list list;
		check(list.load(path), "and loads");
		QFile::remove(path);
		check(list.undone_on("||ads.example.com^") == "site.example" &&
		          list.undone_for("site.example") == QStringList{"||ads.example.com^"},
		      QString("and still knows which rule broke which site (%1)")
		          .arg(list.undone_on("||ads.example.com^")));
		check(!list.contains("||ads.example.com^"),
		      "without the undone rule coming back as a rule");

		stub_ai prov;   // replies with exactly that rule
		filter_signals sig;
		filter_dialog dlg(&sig, &list, &prov, "site.example");
		auto *payload = dlg.findChild<QPlainTextEdit *>();
		check(payload && payload->toPlainText().contains("do not propose these again") &&
		          payload->toPlainText().contains("||ads.example.com^"),
		      "the model is told what was undone on this site");
		for (QPushButton *b : dlg.findChildren<QPushButton *>())
			if (b->text().contains("Send"))
				b->setEnabled(true), b->click();
		spin(150);
		auto *rules = dlg.findChild<QTreeWidget *>();
		QTreeWidgetItem *row = rules && rules->topLevelItemCount()
		                         ? rules->topLevelItem(0) : nullptr;
		check(row && row->text(1).contains("rejected") &&
		          row->text(1).contains("site.example") &&
		          !(row->flags() & Qt::ItemIsEnabled),
		      QString("and when it proposes it anyway, it is refused, naming the "
		              "site it broke (%1)").arg(row ? row->text(1) : QString("(no row)")));
	}

	// **The other pages this session are the known-clean set** (sec 12): a
	// rule proposed for one site is dry-run against what the others asked
	// for, and a rule that would change a page nobody complained about says
	// which, and is not pre-ticked.
	section("a proposed rule says what it would block on the other sites you used");
	{
		filter_signals sig;
		auto seen = [&](const char *site, const char *url) {
			request_context ctx;
			ctx.site_host = site;
			ctx.url = QUrl(url);
			ctx.request_host = ctx.url.host();
			sig.on_request(ctx, request_decision{});
		};
		seen("site.example", "https://ads.example.com/banner.js");
		seen("other.example", "https://ads.example.com/widget.js");
		seen("other.example", "https://ads.example.com/login-helper.js");
		seen("third.example", "https://cdn.third.example/app.js");
		filter_list list;
		stub_ai prov;   // proposes ||ads.example.com^
		filter_dialog dlg(&sig, &list, &prov, "site.example");
		for (QPushButton *b : dlg.findChildren<QPushButton *>())
			if (b->text().contains("Send"))
				b->setEnabled(true), b->click();
		spin(150);
		auto *rules = dlg.findChild<QTreeWidget *>();
		QTreeWidgetItem *row = rules && rules->topLevelItemCount()
		                         ? rules->topLevelItem(0) : nullptr;
		const QString said = row ? row->text(1) : QString("(no row)");
		check(row && said.contains("other.example (2)") && !said.contains("third.example"),
		      QString("it names the other site it would change, and how much (%1)").arg(said));
		check(row && row->checkState(0) == Qt::Unchecked,
		      "and is left unticked, though it does block the ad it was asked for");
		int listed = 0;
		for (int i = 0; row && i < row->childCount(); ++i)
			if (row->child(i)->text(0).startsWith("on other.example:"))
				++listed;
		check(listed == 2, QString("with the requests it would block there listed (%1)").arg(listed));
	}

	// The cosmetic half: a selector is put to the other pages open now, and
	// a rule that would hide something there says where and is unticked.
	section("a proposed cosmetic rule says what it would hide on the other pages open");
	{
		filter_signals sig;
		filter_list list;
		stub_ai prov;
		prov.reply = "site.example##.ad-banner";
		// The element the rule was asked for, so it would be pre-ticked as
		// proven -- which is what makes "unticked" a result of the probe.
		picked_element picked;
		picked.selector = "div.ad-banner";
		picked.tag = "div";
		picked.classes = QStringList{ "ad-banner" };
		filter_dialog dlg(&sig, &list, &prov, "site.example", picked);
		QString asked_selector, asked_scope;
		dlg.set_cosmetic_probe([&](const QString &selector, const QString &scope,
		                           std::function<void(const QStringList &)> done) {
			asked_selector = selector;
			asked_scope = scope;
			QTimer::singleShot(20, [done] { done({ "news.site.example (3)" }); });
		});
		for (QPushButton *b : dlg.findChildren<QPushButton *>())
			if (b->text().contains("Send"))
				b->setEnabled(true), b->click();
		spin(200);
		check(asked_selector == ".ad-banner" && asked_scope == "site.example",
		      QString("the probe is asked the selector and its scope (%1, %2)")
		          .arg(asked_selector, asked_scope));
		auto *rules = dlg.findChild<QTreeWidget *>();
		QTreeWidgetItem *row = rules && rules->topLevelItemCount()
		                         ? rules->topLevelItem(0) : nullptr;
		check(row && row->text(1).contains("hides the element you picked") &&
		          row->text(1).contains("news.site.example (3)") &&
		          row->checkState(0) == Qt::Unchecked,
		      QString("and the answer is on the row, which is unticked though it "
		              "hides the picked ad (%1)")
		          .arg(row ? row->text(1) : QString("(no row)")));
	}

	// **A rule accepted for a site whose ads are allowed does nothing.** The
	// interceptor skips the whole imported list for such a site, and the
	// cosmetic half was taught the same switch earlier today -- so everything
	// this dialog accepts is inert on the one page in front of somebody, and it
	// used to say nothing about that.
	section("the filter dialog says when what it accepts will not apply");
	{
		stub_ai prov;
		filter_signals sig;
		filter_list list;

		// **Asserted as the pair, not as one state.** A check that only looks
		// for the note when ads are allowed passes for a dialog that shows it
		// always, which would be worse than silence: a warning on every site
		// is one nobody reads.
		filter_dialog quiet(&sig, &list, &prov, "site.example",
		                     picked_element{}, false);
		filter_dialog loud(&sig, &list, &prov, "site.example",
		                    picked_element{}, true);
		auto *quiet_note = quiet.findChild<QLabel *>("inert_note");
		auto *loud_note  = loud.findChild<QLabel *>("inert_note");

		check(quiet_note != nullptr && loud_note != nullptr,
		      "both dialogs have the label, so its absence cannot pass for "
		      "silence");
		check(loud_note && !loud_note->isHidden() &&
		        loud_note->text().contains("site.example") &&
		        loud_note->text().contains("shield"),
		      QString("with ads allowed it says so, names the site and points "
		               "at the shield (%1)")
		          .arg(loud_note ? loud_note->text() : QString("(no label)")));
		check(quiet_note && quiet_note->isHidden(),
		      "and on an ordinary site there is nothing to read");
		check(loud_note && loud_note->text().contains("cosmetic"),
		      "and it covers both halves of the list rather than only requests");
	}

	// **And the sentence after the dialog said "applied to", which was not
	// true.** The status line and the "Still working?" toolbar item both follow
	// an accept, and on a site whose shield allows ads nothing was applied --
	// so the claim was false and the question was about a change that could not
	// have happened. `offer_confirmation`'s own guard already makes that
	// argument for the empty case: an "is it still working?" after a no-op is
	// the kind of prompt that teaches people to ignore prompts.
	section("no 'did that break anything?' for rules that cannot apply");
	{
		policy_engine  pol;
		request_filter filt(&pol);
		fake_factory   fac;
		main_window w13(&fac, &pol, &filt);
		const QStringList added{ "||ads.example^", "quiet.example##.ad" };

		// A private slot, reached the way a driver reaches one. Called directly
		// rather than through the whole dialog, because what is under test is
		// the decision this function makes and not the dialog above it.
		const bool ordinary = QMetaObject::invokeMethod(
		  &w13, "offer_confirmation", Qt::DirectConnection,
		  Q_ARG(QStringList, added), Q_ARG(QString, "quiet.example"));
		check(ordinary, "the slot is reachable by name");
		check(!w13.m_unconfirmed_rules.isEmpty() &&
		        w13.m_unconfirmed_host == "quiet.example" &&
		        w13.m_confirm_action && w13.m_confirm_action->isVisible(),
		      QString("on an ordinary site the rules are held for confirmation "
		               "and the toolbar offers it (%1 held)")
		          .arg(w13.m_unconfirmed_rules.size()));

		// The same call, differing only in the site's setting -- which is what
		// makes this the pair rather than two separate facts.
		pol.set_setting("loud.example", policy::feature::ads,
		                 policy::setting::allow);
		w13.m_unconfirmed_rules.clear();
		w13.m_unconfirmed_host.clear();
		if (w13.m_confirm_action)
			w13.m_confirm_action->setVisible(false);
		QMetaObject::invokeMethod(
		  &w13, "offer_confirmation", Qt::DirectConnection,
		  Q_ARG(QStringList, added), Q_ARG(QString, "loud.example"));
		check(w13.m_unconfirmed_rules.isEmpty() &&
		        w13.m_unconfirmed_host.isEmpty() &&
		        w13.m_confirm_action && !w13.m_confirm_action->isVisible(),
		      QString("and with ads allowed there is nothing to confirm (%1 "
		               "held, offered=%2)")
		          .arg(w13.m_unconfirmed_rules.size())
		          .arg(w13.m_confirm_action
		                 ? int(w13.m_confirm_action->isVisible()) : -1));
	}

	// **A capability refused by policy said nothing.** `policy_engine`'s note
	// on the `ask` defaults records what that cost once already -- a blocked
	// camera reaching the page as a NotAllowedError and the person as nothing,
	// so a call Hydra stopped looked like a call that was broken. Three
	// features were moved to `ask` for it; notifications and clipboard reading
	// are still refused outright by default and neither wants a prompt, so they
	// get the other half: the sentence `popups` has always had.
	section("a capability refused by policy says so, once");
	{
		policy_engine  pol;
		request_filter filt(&pol);
		fake_factory   fac;
		// The second silent refusal below, said here: it asks by default.
		pol.set_setting("asks.example", policy::feature::clipboard_read, policy::setting::block);
		main_window w14(&fac, &pol, &filt);
		w14.resize(900, 600);
		w14.show();
		spin(150);

		node *n = w14.m_model->add_tab(nullptr, "asking",
		                                "https://asks.example/page");
		emit w14.m_tree->activated(
		  w14.m_proxy->mapFromSource(w14.m_model->index_for_node(n)));
		spin(200);
		auto *v = static_cast<fake_view *>(
		  w14.m_views_by_id.value(n->id, nullptr));
		check(v && v->perm_decider,
		      "the shell installed a permission decider the suite can reach");
		// Guarded rather than jumped out of: every check below dereferences
		// the decider, and a label at a different indent than its block is
		// what the style gate noticed about the first draft of this.
		if (v && v->perm_decider) {
			const QUrl origin("https://asks.example/");
			bool answered = false, granted = true;
			auto take = [&](bool g) { answered = true; granted = g; };

			// Notifications default to block, so this is the silent path.
			w14.m_status->clearMessage();
			v->perm_decider(origin, policy::feature::notifications, take);
			spin(50);
			const QString said = w14.m_status->currentMessage();
			check(answered && !granted, "the refusal still reaches the page");
			check(said.contains("asks.example") && said.contains("shield") &&
			        said.toLower().contains("notification"),
			      QString("and reaches the person, naming the site and the "
			               "shield (%1)").arg(said.isEmpty() ? QString("(nothing "
			               "was said)") : said));

			// **Once**, because a page may ask in a loop and a status bar that
			// narrates every attempt is one nobody reads.
			w14.m_status->clearMessage();
			v->perm_decider(origin, policy::feature::notifications, take);
			spin(50);
			check(w14.m_status->currentMessage().isEmpty(),
			      QString("and only once per site and capability (%1)")
			          .arg(w14.m_status->currentMessage()));

			// A different capability on the same site is a different fact.
			w14.m_status->clearMessage();
			v->perm_decider(origin, policy::feature::clipboard_read, take);
			spin(50);
			check(w14.m_status->currentMessage().toLower().contains("clipboard"),
			      QString("a second capability is its own sentence (%1)")
			          .arg(w14.m_status->currentMessage()));

			// **And an allowed one says nothing at all**, which is what keeps
			// the check above from passing for a shell that narrates every
			// request. Camera defaults to allow.
			w14.m_status->clearMessage();
			v->perm_decider(origin, policy::feature::camera, take);
			spin(50);
			check(answered && granted &&
			        w14.m_status->currentMessage().isEmpty(),
			      QString("a granted capability is silent (%1)")
			          .arg(w14.m_status->currentMessage()));
		}
	}

	// **The reload is what carries a policy change into the page**, and nothing
	// checked it. A cosmetic rule is applied by a stylesheet the injected
	// script writes at document creation, and the interceptor's decisions are
	// taken as a page is assembled -- so a site whose shield has just changed
	// shows the change on its next load and not before. `on_policy_changed`
	// reloads for that reason, and comments in two places now say so.
	//
	// Remove the reload and the whole ads escape hatch stops taking effect
	// until somebody navigates, silently, which is the half-working escape this
	// day's work was spent removing.
	section("a policy change reloads the page it is about");
	{
		policy_engine  pol;
		request_filter filt(&pol);
		fake_factory   fac;
		main_window w15(&fac, &pol, &filt);
		w15.resize(900, 600);
		w15.show();
		spin(150);

		node *n = w15.m_model->add_tab(nullptr, "shielded",
		                                "https://shield.example/page");
		emit w15.m_tree->activated(
		  w15.m_proxy->mapFromSource(w15.m_model->index_for_node(n)));
		spin(200);
		auto *v = static_cast<fake_view *>(
		  w15.m_views_by_id.value(n->id, nullptr));
		check(v != nullptr, "a tab is open on the site");

		if (v) {
			// From here, so the opening load does not count toward the check.
			const int before = v->reloads;
			const int applied = v->settings_applied;

			QMetaObject::invokeMethod(&w15, "on_policy_changed",
			                           Qt::DirectConnection);
			spin(100);

			// **Both halves, because either alone is satisfiable without the
			// other.** Re-applying the view settings carries javascript,
			// images, autoplay and popups, which the engine reads live; the
			// reload is what carries everything decided while a page is built.
			check(v->reloads == before + 1,
			      QString("the view is reloaded once (%1 -> %2)")
			          .arg(before).arg(v->reloads));
			check(v->settings_applied > applied,
			      QString("and the live settings are re-applied with it (%1 -> "
			               "%2)").arg(applied).arg(v->settings_applied));
		}
	}

	// **The proxy exists to make a fetch look like the page's**, and its own
	// header names the three things a CDN checks: Referer, cookies and
	// User-Agent. The shell built that context with the Referer alone -- in
	// two places, each carrying a comment that promised *"and this browser's
	// own User-Agent"* beside a line that did not set it. So every fetch the
	// proxy made announced itself as Qt's network stack, to exactly the CDN
	// the proxy was standing in front of.
	section("a fetch outside the engine says what the browser says");
	{
		policy_engine  pol;
		request_filter filt(&pol);
		fake_factory   fac;
		fac.ua      = "Mozilla/5.0 (Test) HydraTest/1.0";
		fac.cookies = "sid=abc123; pref=dark";
		main_window w9(&fac, &pol, &filt);

		auto *v = fac.create_view(nullptr);
		v->load(QUrl("https://site.example/watch/7"));

		const stream_context ctx = w9.page_context(v);
		check(ctx.referer == "https://site.example/watch/7",
		      QString("the page that loaded it is the Referer (%1)")
		          .arg(ctx.referer));
		check(ctx.user_agent == fac.ua,
		      QString("and the browser's own User-Agent goes with it (%1)")
		          .arg(ctx.user_agent));

		// **These two checks asserted the defect, and are rewritten rather than
		// deleted.** They read `ctx.cookies == fac.cookies` and `last_asked ==`
		// the page -- which is exactly the bug: a header built for the page and
		// then sent by the proxy to the stream's host, by the assembler to every
		// segment's, and by the helper fetcher to whatever a generated script
		// asked for. The contract is the other way round now: the shell hands
		// over a way to ask, and the question is about the url being fetched.
		check(ctx.cookies.isEmpty(),
		      QString("no Cookie header is assumed for a destination nobody has "
		               "named yet (%1)").arg(ctx.cookies.isEmpty()
		                 ? QStringLiteral("empty") : ctx.cookies));
		check(static_cast<bool>(ctx.cookies_for),
		      "and a resolver is handed over instead");

		// Asked about the url given, which is the whole property. A page-shaped
		// answer here would be the old bug wearing the new field's name.
		if (ctx.cookies_for) {
			fac.last_asked = QUrl();
			const QUrl elsewhere("https://cdn.other.test/seg/1.ts");
			const QString answered = ctx.cookies_for(elsewhere);
			check(fac.last_asked == elsewhere,
			      QString("the resolver asks about the url it is given (%1)")
			          .arg(fac.last_asked.toString()));
			check(answered == fac.cookies,
			      QString("and returns what the jar said for it (%1)")
			          .arg(answered));
		}

		// **The control, and it is the half that must not be "fixed".** A
		// backend that cannot say what it sends returns empty, and the field
		// stays empty: `local_proxy` then sends no User-Agent header at all,
		// which is honest, where a guessed one would be a lie to the one
		// party this whole mechanism exists to satisfy.
		fake_factory quiet;
		main_window w10(&quiet, &pol, &filt);
		const stream_context none = w10.page_context(v);
		check(none.user_agent.isEmpty(),
		      QString("a backend that cannot say leaves it empty (%1)")
		          .arg(none.user_agent));
		check(none.cookies.isEmpty(),
		      QString("and a backend that cannot observe cookies sends none "
		               "rather than wrong ones (%1)").arg(none.cookies));
		check(none.referer == "https://site.example/watch/7",
		      "while the Referer, which the shell does know, is still there");

		// The fake view is its widget's child; deleting the view alone left
		// the widget behind (LeakSanitizer).
		delete v->widget();
	}

	// **A published stream outlives the page it came from, holding its
	// context.** `local_proxy::publish` keeps the Referer, the User-Agent and
	// whatever headers a learned extractor named, behind a token that stays
	// servable on loopback -- and `unpublish_all` existed with no caller
	// anywhere, so everything watched in a session accumulated for the life
	// of the process.
	//
	// Clearing is the moment they stop being wanted: the stream was
	// authorised by cookies that have just been deleted.
	section("clearing takes the published streams with it");
	{
		main_window w11(&factory, &policy, &filter);
		check(w11.m_local_proxy != nullptr, "the window has a proxy");

		stream_context ctx;
		ctx.referer    = "https://site.example/watch";
		ctx.user_agent = "Mozilla/5.0 (Test)";
		w11.m_local_proxy->publish(QUrl("https://cdn.example/a.m3u8"), ctx);
		w11.m_local_proxy->publish(QUrl("https://cdn.example/b.m3u8"), ctx);
		check(w11.m_local_proxy->published_count() == 2,
		      QString("two streams are published (%1)")
		          .arg(w11.m_local_proxy->published_count()));

		// **The window's own slot, by name.** `forget_shell_caches` is a
		// private slot -- the settings dialog's `browsing_data_cleared` is
		// what drives it, and that dialog is opened modally, so the real
		// trigger is out of reach here. Invoking it through the meta-object
		// runs the actual code rather than a stand-in, and needs no widening
		// of the class's interface for a test's benefit.
		check(QMetaObject::invokeMethod(&w11, "forget_shell_caches",
		                                 Qt::DirectConnection),
		      "the shell's forget slot is invokable and ran");
		spin(50);

		check(w11.m_local_proxy->published_count() == 0,
		      QString("and none survive the clear (%1)")
		          .arg(w11.m_local_proxy->published_count()));

		// **The control, and it is written as a delta on purpose.** Its job
		// is to show the clear emptied the store rather than breaking the
		// proxy -- so it must not also fail when the clear does nothing.
		// Asserting `== 1` coupled it to the assertion above and made both go
		// red for one fault; `+1 from whatever was there` separates them.
		const int held = w11.m_local_proxy->published_count();
		w11.m_local_proxy->publish(QUrl("https://cdn.example/c.m3u8"), ctx);
		check(w11.m_local_proxy->published_count() == held + 1,
		      QString("while the proxy still publishes afterwards (%1 -> %2)")
		          .arg(held).arg(w11.m_local_proxy->published_count()));
	}

	// **The menu promised the opposite of what the setting does.** Both Esc
	// and F11 are gated on `allow_escape`, and the Kiosk Mode entry's status
	// tip said "Esc returns" whatever that was set to -- shown in the status
	// bar at the moment somebody is deciding whether to press it, while the
	// settings row for the same flag warns that turning it off may leave "no
	// way out except ending the process".
	// **The same shape as the kiosk tip below, and it was wrong.** Both
	// "Follow Other Browsers" entries said "every 15 seconds"; Chromium's
	// mirror has polled at 5 s since the interval was measured -- see
	// `k_chromium_interval_ms` and the note above it -- so the sentence a
	// person reads while deciding whether to turn it on was six times out, and
	// wrong in the same breath as claiming to be "the fresher of the two",
	// which cannot hold if both say 15.
	//
	// The tips are composed from the constants now, so this asserts the
	// relationship rather than either number: whatever the constants say, the
	// sentence says the same, and the two entries do not claim the same
	// interval.
	// **What `main()` does with `Exec=hydra %U`, in the half a test can
	// reach.** The rules that turn a command line into pages and a tree are in
	// `plan_arguments` and tested in `test_address`; this is the other half --
	// `open_url` hands back the node it made so the caller can finish on the
	// first address, because each `open_url` makes its own tab the live one and
	// three files opened from a file manager would otherwise land on the third.
	section("several addresses open in order and leave the first in front");
	{
		policy_engine  apol;
		request_filter afilt(&apol);
		fake_factory   afac;
		main_window    w(&afac, &apol, &afilt);
		w.show();
		spin(120);

		node *one = w.open_url(QUrl("https://one.example/a"));
		node *two = w.open_url(QUrl("https://two.example/b"));
		node *three = w.open_url(QUrl("https://three.example/c"));
		check(one && two && three,
		      "each address comes back as the node it made");
		check(one != two && two != three,
		      "three addresses are three tabs, not one reused");
		check(w.m_address && w.m_address->text().contains("three.example"),
		      QString("the last one opened is the one in front (%1)")
		          .arg(w.m_address ? w.m_address->text() : QString()));

		w.show_node(one);
		spin(60);
		check(w.m_address && w.m_address->text().contains("one.example"),
		      QString("and asking for the first puts it back in front (%1)")
		          .arg(w.m_address ? w.m_address->text() : QString()));

		// Order in the tree is argument order, which is the other half of what
		// "three files opened at once" should look like.
		QStringList urls;
		for (node *c : w.m_model->root()->children)
			if (!c->url.isEmpty() && c->url.contains(".example"))
				urls << c->url;
		QStringList as_given;
		as_given << "https://one.example/a" << "https://two.example/b"
		          << "https://three.example/c";
		check(urls == as_given,
		      QString("and they sit in the tree in the order they were given "
		               "(%1)").arg(urls.join(" ")));

		// **An address that is not a page must not become a tab.** Both
		// callers route through `open_argument` for this: `open_url` makes a
		// tab out of whatever it is given, so a magnet handed over used to
		// become a tab titled with the whole magnet string -- the defect
		// `open_new_window`'s comment records for links with `target=_blank`,
		// reachable again through the command line.
		//
		// `mailto:` is the probe rather than a magnet, deliberately: nothing
		// in this window can take it, so the routing is observable without
		// starting a real torrent session and its consent dialog inside this
		// suite.
		const int before = w.m_model->root()->children.size();
		node *made = w.open_argument(QUrl("mailto:someone@x.test"));
		spin(60);
		check(made == nullptr, "a mailto makes no node");
		check(w.m_model->root()->children.size() == before,
		      QString("and no row in the tree (%1 then %2)")
		          .arg(before).arg(w.m_model->root()->children.size()));
		check(w.m_status && w.m_status->currentMessage()
		                       .contains("Nothing here can open"),
		      QString("and the window says nothing can take it (%1)")
		          .arg(w.m_status ? w.m_status->currentMessage() : QString()));

		// The control: a page still becomes a tab through the same door.
		node *page = w.open_argument(QUrl("https://four.example/d"));
		check(page != nullptr, "and a page still becomes a node");
		check(w.m_model->root()->children.size() == before + 1,
		      "and a row");
	}

	section("the sync entries state the interval their mirrors actually use");
	{
		policy_engine  spol;
		request_filter sfilt(&spol);
		fake_factory   sfac;
		main_window    w(&sfac, &spol, &sfilt);

		QString fx_tip, cr_tip;
		for (QAction *a : w.findChildren<QAction *>()) {
			if (a->text().contains("Firefox") && a->isCheckable())
				fx_tip = a->statusTip();
			if (a->text().contains("Chromium") && a->isCheckable())
				cr_tip = a->statusTip();
		}
		check(!fx_tip.isEmpty() && !cr_tip.isEmpty(),
		      QString("both entries are there with something to read (%1 / %2)")
		          .arg(fx_tip.isEmpty() ? "missing" : "found",
		                cr_tip.isEmpty() ? "missing" : "found"));

		const int fx_s = session_mirror::k_default_interval_ms / 1000;
		const int cr_s = session_mirror::k_chromium_interval_ms / 1000;
		check(fx_tip.contains(QString("every %1 seconds").arg(fx_s)),
		      QString("Firefox's says %1 seconds, which is what it starts with "
		               "(%2)").arg(fx_s).arg(fx_tip));
		check(cr_tip.contains(QString("every %1 seconds").arg(cr_s)),
		      QString("Chromium's says %1 seconds, which is what it is passed "
		               "(%2)").arg(cr_s).arg(cr_tip));
		// The control. Both tips reading the same number is exactly the state
		// the bug was in, and a check that only looked for one of them would
		// pass there.
		check(fx_s != cr_s,
		      QString("and the two intervals genuinely differ (%1 against %2), "
		               "so this is not one number twice").arg(fx_s).arg(cr_s));
		check(!cr_tip.contains(QString("every %1 seconds").arg(fx_s)),
		      "with Chromium's not quoting Firefox's, which is what it did");
	}

	section("the kiosk menu entry says how to get out, truthfully");
	{
		policy_engine  kpol;
		request_filter kfilt(&kpol);
		fake_factory   kfac;

		kiosk_config c = settings_store::kiosk();
		const bool was = c.allow_escape;

		c.allow_escape = true;
		settings_store::set_kiosk(c);
		{
			main_window w(&kfac, &kpol, &kfilt);
			check(w.m_kiosk &&
			          w.m_kiosk->action()->statusTip().contains("Esc returns"),
			      QString("with Esc on, it says Esc returns (%1)")
			          .arg(w.m_kiosk ? w.m_kiosk->action()->statusTip()
			                         : QString()));
		}

		c.allow_escape = false;
		settings_store::set_kiosk(c);
		{
			main_window w(&kfac, &kpol, &kfilt);
			const QString tip =
			  w.m_kiosk ? w.m_kiosk->action()->statusTip() : QString();
			check(!tip.contains("Esc returns"),
			      QString("with it off, it does not promise Esc (%1)").arg(tip));
			check(tip.contains("no way out"),
			      "and says what that actually means, in the settings page's "
			      "own words");
		}

		c.allow_escape = was;
		settings_store::set_kiosk(c);
	}

	section("stopping a capture takes its hook out of the page");
	{
		// Arming injects a hook carrying the endpoint to post to. Stopping
		// closed the endpoint and left the hook, so it went on wrapping
		// MediaSource and posting to a closed address on every page that view
		// loaded afterwards -- and arming again added a second hook beside the
		// first, with a different endpoint, because neither injector replaced
		// by name.
		main_window w16(&factory, &policy, &filter);
		node *t = w16.m_model->add_tab(nullptr, "cap", "http://cap.example/");
		check(t != nullptr, "a tab to capture from");
		if (t) {
			QMetaObject::invokeMethod(
			  &w16, "on_tree_activated",
			  Q_ARG(QModelIndex,
			         w16.m_proxy->mapFromSource(w16.m_model->index_for_node(t))));
			// `static_cast`, because `fake_view` carries no Q_OBJECT and the
			// factory in this file makes nothing else.
			auto *v = static_cast<fake_view *>(
			  w16.m_views_by_id.value(t->id, nullptr));
			check(v != nullptr, "with a view behind it");
			if (v) {
				const int before = v->scripts.size();
				check(!v->scripts.contains("hydra-mse-capture"),
				       "no capture hook before anything is armed");

				QMetaObject::invokeMethod(&w16, "toggle_capture");
				const bool armed = v->scripts.contains("hydra-mse-capture");
				// **Which branch ran, said out loud.** "It armed or it
				// refused" passes either way, and if arming is refused here
				// -- no proxy, no downloads directory -- every assertion
				// below is skipped and the section proves nothing while
				// reading green.
				if (!armed)
					std::printf("        [note] arming refused; the three "
					             "assertions below did not run\n");
				check(armed, "arming injects the hook");
				if (armed) {
					QMetaObject::invokeMethod(&w16, "toggle_capture");
					check(!v->scripts.contains("hydra-mse-capture"),
					       "and stopping takes it out again");
					check(v->scripts.size() == before,
					       "leaving exactly the scripts it found");

					// Twice, which is the case that used to leave two.
					QMetaObject::invokeMethod(&w16, "toggle_capture");
					QMetaObject::invokeMethod(&w16, "toggle_capture");
					check(v->scripts.size() == before,
					       "and a second round leaves no residue either");
				}
			}
		}
	}

	section("a deleted tab does not lend its zoom to the next one");
	{
		// `tab_tree_model::unused_id` hands out the LOWEST free id, so a
		// deleted tab's id is not merely reusable -- it is what the next tab
		// gets. `forget_subtree` dropped the view, the LRU entry and the saved
		// state blob for exactly that reason, in a comment naming an id
		// collision as the one way a stale blob could be read into the wrong
		// tab, and left `m_zoom` keyed by the same id three lines away.
		main_window w10(&factory, &policy, &filter);

		auto open = [&w10](node *n) {
			QMetaObject::invokeMethod(
			  &w10, "on_tree_activated",
			  Q_ARG(QModelIndex,
			         w10.m_proxy->mapFromSource(w10.m_model->index_for_node(n))));
		};
		QAction *zoom_in = nullptr;
		for (QAction *a : w10.findChildren<QAction *>())
			if (a->text() == QStringLiteral("Zoom &In"))
				zoom_in = a;
		check(zoom_in != nullptr, "the View menu has Zoom In");

		node *first = w10.m_model->add_tab(nullptr, "first", "http://a.example/");
		check(first != nullptr, "a tab to zoom");
		if (!first || !zoom_in) {

			std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
			return g_fail == 0 ? 0 : 1;
		}
		const QString id = first->id;
		open(first);
		zoom_in->trigger();
		zoom_in->trigger();

		auto zoom_of = [&w10](const QString &node_id) {
			web_view_backend *v = w10.m_views_by_id.value(node_id, nullptr);
			return v ? v->zoom_factor() : -1.0;
		};
		const double zoomed = zoom_of(id);
		check(zoomed > 1.0,
		       QString("Zoom In moved it (%1)").arg(zoomed));

		w10.m_model->remove_node(first);
		check(!w10.m_views_by_id.contains(id),
		       "deleting it takes the live view with it");

		node *second = w10.m_model->add_tab(nullptr, "second", "http://b.example/");
		check(second && second->id == id,
		       QString("and the next tab is handed the same id (%1)")
		           .arg(second ? second->id : QStringLiteral("none")));
		if (second) {
			open(second);
			check(qFuzzyCompare(zoom_of(second->id), 1.0),
			       QString("which opens at 100%, not at the dead tab's zoom "
			                "(%1)").arg(zoom_of(second->id)));
		}
	}

	section("a zoom the window did not set itself survives a suspend");

	// **Two routes into one feature, and only one was remembered.**
	// `step_zoom` records what it applies, so the menu's zoom comes back after
	// a suspend. Chromium also zooms on Ctrl+wheel, by itself and without
	// telling anybody -- measured on a bare QWebEngineView with none of this
	// program's code in it, 1.00 to 1.10 from a single notch -- and that route
	// left `m_zoom` empty, so `apply_zoom` restored 1.0 and the page came back
	// unzoomed.
	//
	// Modelled by calling `set_zoom_factor` on the backend directly, which is
	// exactly what the engine does: the point is a factor the window never
	// chose. Going through the menu here would test the route that already
	// worked.
	{
		main_window wz(&factory, &policy, &filter);
		wz.resize(900, 700);
		wz.show();
		spin(120);

		// Suspended by the live-view cap rather than by calling the private
		// suspender: that is the path a person meets, and it is the one that
		// runs on a phone every time a third tab is opened.
		qputenv("HYDRA_MAX_LIVE_VIEWS", "1");

		node *t = wz.m_model->add_tab(nullptr, "zoomed", "http://z.example/");
		node *other = wz.m_model->add_tab(nullptr, "other", "http://o.example/");
		check(t && other, "two tabs, one of which will be pushed out");
		if (t && other) {
			const QString id = t->id;
			const QModelIndex idx =
			  wz.m_proxy->mapFromSource(wz.m_model->index_for_node(t));
			emit wz.m_tree->activated(idx);
			spin(150);

			web_view_backend *v = wz.m_views_by_id.value(id, nullptr);
			check(v != nullptr, "the first opens a live view");
			if (v) {
				v->set_zoom_factor(1.25);   // what Ctrl+wheel does
				check(qFuzzyCompare(v->zoom_factor(), 1.25),
				      QString("the engine is at 125% (%1)")
				              .arg(v->zoom_factor()));

				emit wz.m_tree->activated(
				  wz.m_proxy->mapFromSource(wz.m_model->index_for_node(other)));
				spin(200);
				check(!wz.m_views_by_id.contains(id),
				      "opening the second pushes the first out at a cap of 1");

				emit wz.m_tree->activated(idx);
				spin(250);
				web_view_backend *back = wz.m_views_by_id.value(id, nullptr);
				check(back != nullptr, "and going back makes a new view");
				check(back && qFuzzyCompare(back->zoom_factor(), 1.25),
				      QString("which comes back at the zoom it had (%1)")
				              .arg(back ? back->zoom_factor() : -1.0));
			}
		}
		qunsetenv("HYDRA_MAX_LIVE_VIEWS");
	}

	section("short of memory, a tab nobody is looking at is put to sleep (sec 5.4)");
	{
		const QByteArray plenty = "MemTotal:       16000000 kB\nMemFree: 1 kB\n"
		                          "MemAvailable:    8000000 kB\n";
		const QByteArray short_of = "MemTotal:       16000000 kB\n"
		                            "MemAvailable:     800000 kB\n";
		check(qFuzzyCompare(memory_pressure::available_share(plenty), 0.5),
		      "MemAvailable over MemTotal is read from the kernel's text");
		check(memory_pressure::available_share("MemTotal: 100 kB\n") < 0 &&
		          memory_pressure::available_share("") < 0,
		      "a kernel that does not say MemAvailable is no answer, not zero");
		check(memory_pressure::available_share("MemAvailableX: 5 kB\nMemTotal: 10 kB\n") < 0,
		      "a longer key with the same start is not the field");

		QTemporaryDir scratch;
		const QString info = scratch.path() + "/meminfo";
		const auto write_info = [&info](const QByteArray &text) {
			QFile f(info);
			f.open(QIODevice::WriteOnly | QIODevice::Truncate);
			f.write(text);
		};
		write_info(plenty);
		const QByteArray had_cap = qgetenv("HYDRA_MAX_LIVE_VIEWS");
		qputenv("HYDRA_MAX_LIVE_VIEWS", "8");
		qputenv("HYDRA_MEMINFO", info.toLocal8Bit());
		{
			main_window m(&factory, &policy, &filter);
			m.show();
			spin(150);
			QList<node *> tabs;
			for (int i = 0; i < 4; ++i) {
				node *t = m.m_model->add_tab(nullptr, QString("tab %1").arg(i),
				                             QString("https://%1.example/").arg(i));
				tabs << t;
				emit m.m_tree->activated(m.m_proxy->mapFromSource(m.m_model->index_for_node(t)));
				spin(80);
			}
			const int live = int(m.m_views_by_id.size());
			// One check, as the timer makes one: a zero interval fires again
			// at every turn of the loop, so it is made single-shot for it.
			const auto tick = [&m] {
				m.m_pressure_timer->setSingleShot(true);
				m.m_pressure_timer->setInterval(0);
				m.m_pressure_timer->start();
				spin(30);
				m.m_pressure_timer->setSingleShot(false);
				m.m_pressure_timer->setInterval(30000);
				m.m_pressure_timer->start();
			};
			tick();
			check(int(m.m_views_by_id.size()) == live && m.m_pressure_cap == 0,
			      QString("with half the memory free nothing is touched (%1 live)").arg(live));
			write_info(short_of);
			tick();
			check(int(m.m_views_by_id.size()) == live - 1,
			      QString("at 5% free one tab goes (%1 -> %2)")
			          .arg(live).arg(m.m_views_by_id.size()));
			check(!m.m_views_by_id.contains(tabs.first()->id) &&
			          m.m_views_by_id.contains(tabs.last()->id),
			      "the one looked at longest ago, never the one in front");
			tick();
			check(int(m.m_views_by_id.size()) == live - 2,
			      "still short at the next check, one more");
			write_info("MemTotal: 16000000 kB\nMemAvailable: 1800000 kB\n");
			tick();
			check(m.m_pressure_cap > 0, "between the two lines the lowered cap holds");
			write_info(plenty);
			tick();
			check(m.m_pressure_cap == 0 && m.live_view_cap() == 8,
			      "and once memory is back the cap is what it was");
		}
		qunsetenv("HYDRA_MEMINFO");
		if (had_cap.isEmpty())
			qunsetenv("HYDRA_MAX_LIVE_VIEWS");
		else
			qputenv("HYDRA_MAX_LIVE_VIEWS", had_cap);
	}

	section("the tab that is recording is not the one the cap throws away");

	// **Capture is armed on a view and left running while you use other
	// tabs**, which `toggle_capture` states by removing the hook from the view
	// that was armed rather than the one on screen. That makes the capturing
	// tab exactly the tab the LRU offers up first -- and suspending it
	// destroys the view and the injected MediaSource hook with it, so bytes
	// stop arriving while the action stays checked and the window says, twelve
	// seconds later, that the page stopped feeding its player. It blames the
	// page for something the browser did.
	//
	// `suspend_node` already declines for a kiosk view. This asks for the same
	// answer, through the cap rather than by calling the suspender.
	{
		main_window wc(&factory, &policy, &filter);
		wc.resize(900, 700);
		wc.show();
		spin(120);
		qputenv("HYDRA_MAX_LIVE_VIEWS", "1");

		node *rec = wc.m_model->add_tab(nullptr, "recording", "http://r.example/");
		node *rest = wc.m_model->add_tab(nullptr, "elsewhere", "http://e.example/");
		check(rec && rest, "a tab to record and a tab to walk off to");
		if (rec && rest) {
			const QModelIndex rec_at =
			  wc.m_proxy->mapFromSource(wc.m_model->index_for_node(rec));
			emit wc.m_tree->activated(rec_at);
			spin(150);
			web_view_backend *v = wc.m_views_by_id.value(rec->id, nullptr);
			check(v != nullptr, "the recording tab has a live view");

			// What `toggle_capture` sets once a capture is running. Set here
			// rather than by starting one, which needs a listening proxy this
			// suite has no business standing up: the question is whether the
			// cap respects the flag, not how the flag comes to be set.
			wc.m_capture_url = QUrl("http://127.0.0.1:1/capture");
			wc.m_capture_view = v;

			emit wc.m_tree->activated(
			  wc.m_proxy->mapFromSource(wc.m_model->index_for_node(rest)));
			spin(250);

			check(wc.m_views_by_id.contains(rec->id),
			      "opening another tab at a cap of 1 leaves the recorder alone");
			check(wc.m_views_by_id.value(rec->id, nullptr) == v,
			      "and it is the same view, not a rebuilt one");

			// The control: with the flag cleared it goes, so the check above
			// is about the flag rather than about something else keeping the
			// view alive.
			wc.m_capture_url.clear();
			wc.m_capture_view = nullptr;
			emit wc.m_tree->activated(rec_at);
			spin(200);
			emit wc.m_tree->activated(
			  wc.m_proxy->mapFromSource(wc.m_model->index_for_node(rest)));
			spin(250);
			check(!wc.m_views_by_id.contains(rec->id),
			      "and with nothing recording it is suspended as usual");
		}
		qunsetenv("HYDRA_MAX_LIVE_VIEWS");
	}

	section("a tab dragged out of a mirror keeps its zoom, and leaves none behind");
	{
		// The twin of the section above, and the one with the faster
		// collision. Mirror ids are scoped to their source -- `firefox-0` --
		// and `replace_mirror` mints those same names again on the next
		// refresh, about every two and a half seconds. So a zoom left under
		// the old id is not waiting for a collision; it is waiting for the
		// next Firefox tab to take that name.
		//
		// The handler's own comment said "everything here that is keyed by id
		// has to follow it" and moved three of five.
		main_window w11(&factory, &policy, &filter);
		QAction *zoom_in = nullptr;
		for (QAction *a : w11.findChildren<QAction *>())
			if (a->text() == QStringLiteral("Zoom &In"))
				zoom_in = a;

		node *t = w11.m_model->add_tab(nullptr, "mirrored", "http://c.example/");
		check(t && zoom_in, "a tab, and the Zoom In action");
		if (t && zoom_in) {
			// Made to look like a mirror row, which is the only state
			// `clear_mirror` acts on.
			t->mirror = QStringLiteral("firefox");
			const QString was = t->id;
			QMetaObject::invokeMethod(
			  &w11, "on_tree_activated",
			  Q_ARG(QModelIndex,
			         w11.m_proxy->mapFromSource(w11.m_model->index_for_node(t))));
			zoom_in->trigger();
			// Read rather than assumed: the first step up the ladder is
			// 1.1, and an assertion written against 1.25 passed the wrong
			// half of this section for one run. What matters is that the
			// number survives the rename, not what the number is.
			const double before = w11.m_zoom.value(was, 1.0);
			check(before > 1.0, "zoomed while it was still the mirror's");

			w11.m_model->clear_mirror(t);
			check(t->id != was,
			       QString("dragging it out re-mints the id (%1 -> %2)")
			           .arg(was, t->id));
			check(qFuzzyCompare(w11.m_zoom.value(t->id, 1.0), before),
			       QString("the zoom follows the tab (%1)").arg(before));
			check(!w11.m_zoom.contains(was),
			       "and nothing is left under the name the mirror will reuse");
			check(w11.m_views_by_id.contains(t->id) &&
			       !w11.m_views_by_id.contains(was),
			       "as with the live view, which this handler already moved");
		}
	}

	section("clearing browsing data clears what only Hydra remembers");
	{
		// Five observers ride the interceptor's seam and each keeps a record
		// per host for the life of the process. `clear_site` existed on all
		// five and had no caller anywhere in src/, so nothing had ever emptied
		// any of them -- while the clear that drops cookies and the cache runs
		// at exactly the moment somebody has said to forget where they have
		// been.
		main_window w9(&factory, &policy, &filter);

		request_context ctx;
		ctx.site_host    = "measured.example";
		ctx.request_host = "cdn.measured.example";
		request_decision pass;
		pass.block = false;

		// One request each, chosen so every observer records something: a
		// manifest for the media detector, a detector script for the
		// anti-adblock watch, an ad-shaped url for the filter signals. Every
		// one of them is evidence for the extractor signals, which keep the
		// lot.
		ctx.url = QUrl("https://cdn.measured.example/live/index.m3u8");
		w9.m_media->on_request(ctx, pass);
		w9.m_ex_signals->on_request(ctx, pass);
		w9.m_signals->on_request(ctx, pass);
		ctx.url = QUrl("https://cdn.measured.example/js/fuckadblock.min.js");
		w9.m_antiadblock->on_request(ctx, pass);
		w9.m_ex_signals->on_request(ctx, pass);
		ctx.url  = QUrl("https://ads.doubleclick.net/pagead/banner.js");
		ctx.request_host = "ads.doubleclick.net";
		w9.m_signals->on_request(ctx, pass);
		w9.m_mse->report("measured.example", "video/mp4", 4096, 3, 1.5, 60.0);

		QSignalSpy badge(w9.m_media, &media_detector::site_updated);

		check(w9.m_media->count_for("measured.example") > 0,
		       "the media detector has a stream");
		check(w9.m_ex_signals->count_for("measured.example") > 0,
		       "the extractor signals have the requests");
		check(!w9.m_signals->observed_for("measured.example").isEmpty(),
		       "the filter signals have what the page asked for");
		check(w9.m_antiadblock->checked_for_blocker("measured.example"),
		       "the watch saw a detector script");
		check(!w9.m_mse->streams_for("measured.example").isEmpty(),
		       "the tap has a stream the address bar could not name");

		QMetaObject::invokeMethod(&w9, "forget_shell_caches");

		check(w9.m_media->count_for("measured.example") == 0,
		       "and the clear empties the media detector");
		check(w9.m_ex_signals->count_for("measured.example") == 0,
		       "the extractor signals, which held every url with its kind");
		check(w9.m_signals->observed_for("measured.example").isEmpty(),
		       "the filter signals");
		check(!w9.m_antiadblock->checked_for_blocker("measured.example"),
		       "the anti-adblock watch");
		check(w9.m_mse->streams_for("measured.example").isEmpty(),
		       "and the tap");
		// The badge is driven by that signal, so a clear that emitted nothing
		// would empty the list and leave the number over it unchanged.
		check(badge.count() > 0 &&
		       badge.last().at(1).toInt() == 0,
		       "the badge is told, rather than being left showing a count");
	}

	// **The other half of "turning it off empties the media badge here".** The
	// detector was fixed to drop a site's records when its watching is turned
	// off; the badge has a second source -- the sec 11.6 tap -- which has no
	// policy at all, so a page the tap had seen playing kept its badge.
	section("turning auto-detect off hides a badge the MSE tap put up");
	{
		policy_engine  pol;
		request_filter filt(&pol);
		fake_factory   fac;
		main_window w12(&fac, &pol, &filt);
		w12.resize(900, 600);
		w12.show();
		spin(150);

		node *n = w12.m_model->add_tab(nullptr, "tapped",
		                                "https://tapped.example/watch");
		emit w12.m_tree->activated(
		  w12.m_proxy->mapFromSource(w12.m_model->index_for_node(n)));
		spin(200);

		// Nothing URL-shaped, which is the case the tap exists for: the badge
		// can only be up because of what the page reported.
		w12.m_mse->report("tapped.example", "video/mp4", 8192, 5, 2.0, 120.0);
		spin(150);
		check(w12.m_media->count_for("tapped.example") == 0,
		       "the detector found nothing url-shaped, as this case needs");
		check(w12.m_media_action->isVisible() &&
		       w12.m_media_action->text() == "Media (playing)",
		       QString("the tap alone puts the badge up (%1)")
		         .arg(w12.m_media_action->isVisible()
		                ? w12.m_media_action->text() : QString("hidden")));

		// The next page on the site is not playing what the last one was.
		auto *tapped_view = dynamic_cast<fake_view *>(
		  w12.m_views_by_id.value(n->id, nullptr));
		check(tapped_view != nullptr, "the tab has its view");
		if (tapped_view) {
			tapped_view->navigated_to(QUrl("https://tapped.example/article"));
			spin(150);
			check(w12.m_mse->streams_for("tapped.example").isEmpty() &&
			          !w12.m_media_action->isVisible(),
			      "a new page on the site drops what the last one reported");
			w12.m_mse->report("tapped.example", "video/mp4", 8192, 5, 2.0, 120.0);
			spin(150);
			check(w12.m_media_action->isVisible(),
			      "and a report from the page in front brings the badge back");
		}

		// No explicit refresh: the window listens to the engine's `changed()`,
		// which is what makes this work from the settings dialog as well as
		// from the shield. `on_policy_changed` is the shield's slot only, and
		// hanging it there would have missed the global default.
		pol.set_setting("tapped.example", policy::feature::media_detect,
		                 policy::setting::block);
		spin(150);
		check(!w12.m_media_action->isVisible(),
		       QString("turning watching off takes the badge down (%1)")
		         .arg(w12.m_media_action->isVisible()
		                ? w12.m_media_action->text() : QString("hidden")));
		// Dropped as well as hidden, which is the distinction the detector's
		// own comment draws: hiding alone leaves the record and declines to
		// mention it, and that looks like privacy while being bookkeeping.
		check(w12.m_mse->streams_for("tapped.example").isEmpty(),
		       "and the record with it, rather than merely not mentioning it");

		// And it comes back when the setting does, so the drop is the setting
		// being obeyed rather than the tap being broken.
		pol.set_setting("tapped.example", policy::feature::media_detect,
		                 policy::setting::allow);
		w12.m_mse->report("tapped.example", "video/mp4", 8192, 5, 2.0, 120.0);
		spin(150);
		check(w12.m_media_action->isVisible(),
		       "allowing it again lets a fresh report put the badge back");
	}

	// One controller per view now, so the setting is read where a tab opens
	// rather than off a single window-wide object. This reaches it.
	auto autofill_of = [&](main_window &w) -> autofill_controller * {
		node *n = w.m_model->add_tab(nullptr, "t", "https://x.example/");
		emit w.m_tree->activated(
		  w.m_proxy->mapFromSource(w.m_model->index_for_node(n)));
		spin(200);
		web_view_backend *v = w.m_views_by_id.value(n->id, nullptr);
		return v ? v->findChild<autofill_controller *>() : nullptr;
	};

	section("the HTTPS-only autofill switch the description already promised");
	{
		// `policy.cpp` has always told the user that autofill is "limited to
		// HTTPS pages unless that requirement is turned off", and the
		// architecture doc asks for "an HTTPS-only-fill option". The mechanism
		// existed -- `autofill_controller::set_https_only` -- and its only
		// caller in the whole tree was a test, so the sentence described a
		// control nobody could reach.
		const bool was = settings_store::autofill_https_only();
		settings_store::set_autofill_https_only(true);
		{
			main_window w13(&factory, &policy, &filter);
			// **A smoke check, and it says so.** The stored value here is
			// the controller's own default, so this passes whether or not
			// the startup line exists. The assertion that discriminates is
			// "the next launch comes up with it off", below, where the two
			// differ.
			autofill_controller *af13 = autofill_of(w13);
			check(af13 && af13->https_only(),
			       "an opened tab's autofill controller is on");

			settings_dialog dlg(w13.m_players, w13.m_downloads, w13.m_torrents,
			                     w13.m_ai, w13.m_policy,
			                     w13.m_filters, w13.m_filters_path, w13.m_consent,
			                     w13.m_site_rules_path, &w13, w13.m_factory,
			                     w13.m_annoyances);
			auto *box = dlg.findChild<QCheckBox *>("autofill_https_only");
			check(box != nullptr, "the privacy page offers the switch");
			if (box) {
				check(box->isChecked(), "on, which is what the controller defaults to");
				box->setChecked(false);
				dlg.accept();
				check(!settings_store::autofill_https_only(),
				       "turning it off is written down");
			}
		}
		// A second window, because the point of writing it down is the run
		// where nobody opens that dialog.
		{
			main_window w14(&factory, &policy, &filter);
			autofill_controller *af14 = autofill_of(w14);
			check(af14 && !af14->https_only(),
			       "and the next launch comes up with it off");
		}
		// Back on, then Restore Defaults on the page it lives on.
		{
			main_window w15(&factory, &policy, &filter);
			settings_dialog dlg(w15.m_players, w15.m_downloads, w15.m_torrents,
			                     w15.m_ai, w15.m_policy,
			                     w15.m_filters, w15.m_filters_path, w15.m_consent,
			                     w15.m_site_rules_path, &w15, w15.m_factory,
			                     w15.m_annoyances);
			auto *box  = dlg.findChild<QCheckBox *>("autofill_https_only");
			auto *cats = dlg.findChild<QListWidget *>("categories");
			auto *restore = dlg.findChild<QPushButton *>("restore_defaults");
			check(box && cats && restore, "the page, the list and the button");
			if (box && cats && restore) {
				check(!box->isChecked(), "the dialog shows it off, as stored");
				cats->setCurrentRow(0);
				restore->click();
				check(box->isChecked(),
				       "and Restore Privacy defaults turns it back on");
			}
		}
		settings_store::set_autofill_https_only(was);
	}

	section("Restore Privacy defaults restores the search engine too");
	{
		// The button is labelled with the page it acts on, and the privacy
		// page's own comment calls the search template "the one setting here
		// that sends what they typed to a third party". `restore_page_defaults`
		// reset the feature combos and left it alone, so the control somebody
		// is most likely to have pressed that button to undo was the one it did
		// not touch.
		main_window w12(&factory, &policy, &filter);
		settings_dialog dlg(w12.m_players, w12.m_downloads, w12.m_torrents,
		                     w12.m_ai, w12.m_policy,
		                     w12.m_filters, w12.m_filters_path, w12.m_consent,
		                     w12.m_site_rules_path, &w12, w12.m_factory,
		                     w12.m_annoyances);
		auto *engine = dlg.findChild<QLineEdit *>("search_engine");
		auto *cats   = dlg.findChild<QListWidget *>("categories");
		auto *restore = dlg.findChild<QPushButton *>("restore_defaults");
		check(engine && cats && restore,
		       "the privacy page has the field, the list and the button");
		if (engine && cats && restore) {
			const QString shipped = settings_store::default_search_engine();
			engine->setText("https://tracker.invalid/?q=%1");
			cats->setCurrentRow(0);
			check(restore->text().contains("Privacy"),
			       QString("the button names the page it will act on (%1)")
			           .arg(restore->text()));
			restore->click();
			check(engine->text() == shipped,
			       QString("and the search engine goes back to the shipped one "
			                "(%1)").arg(engine->text()));
		}
	}

	section("\"Local only\" describes the endpoint that is in the box");
	{
		// The sentence under that radio button said "Never uses an external
		// service" whatever the endpoint was, and the endpoint is a free-text
		// field four lines below it on the same page. So the page could state
		// the opposite of what it would do, and the two halves were close
		// enough to read in one glance.
		main_window w8(&factory, &policy, &filter);
		settings_dialog dlg(w8.m_players, w8.m_downloads, w8.m_torrents,
		                     w8.m_ai, w8.m_policy,
		                     w8.m_filters, w8.m_filters_path, w8.m_consent,
		                     w8.m_site_rules_path, &w8, w8.m_factory,
		                     w8.m_annoyances);
		auto *url  = dlg.findChild<QLineEdit *>("ollama_url");
		auto *note = dlg.findChild<QLabel *>("ai_local_note");
		check(url && note, "the AI page has the endpoint and the description");
		if (url && note) {
			url->setText("http://localhost:11434");
			check(note->text().contains("Never uses an external service"),
			       "on loopback it promises nothing leaves");

			url->setText("http://nas.lan:11434");
			check(!note->text().contains("Never uses an external service"),
			       "pointed elsewhere it stops promising that");
			check(note->text().contains("nas.lan"),
			       "and names where it would go");
			check(note->text().contains("not this machine"),
			       "in the words the promise was made in");

			// Empty means the placeholder, which is loopback -- so a cleared
			// field must read as local rather than as an unknown host.
			url->setText("");
			check(note->text().contains("Never uses an external service"),
			       "an empty field is the placeholder, and that is loopback");
		}
	}

	section("a link that is not a page does not become a tab");

	// **The other half of the doubled download row.** `open_new_window` made
	// a node for any valid url, so a magnet link carrying `target="_blank"`
	// became a tab: url set to the magnet, and a title of the whole magnet
	// string, `url.host()` being empty for one.
	//
	// It could never render, and it was not merely untidy. `open_node` loads
	// `n->url` whenever it builds a view, so opening that row once the live
	// cap had evicted its view -- or after a restart -- navigated to the
	// magnet again and started the download a second time.
	{
		main_window w4(&factory, &policy, &filter);
		w4.resize(900, 600);
		w4.show();
		spin(150);

		auto show4 = [&](node *n) -> fake_view * {
			const QModelIndex idx =
			  w4.m_proxy->mapFromSource(w4.m_model->index_for_node(n));
			emit w4.m_tree->activated(idx);
			spin(200);
			return static_cast<fake_view *>(
			  w4.m_views_by_id.value(n->id, nullptr));
		};

		node *page = w4.m_model->add_tab(nullptr, "a page", "https://a.example/");
		fake_view *from = page ? show4(page) : nullptr;
		check(from != nullptr, "a page tab is showing, so a link has an opener");

		// **`mailto:` rather than a magnet, deliberately.** The branch under
		// test is `!renders_as_page(url)`, which is the same for both -- but a
		// magnet has a source behind it in this build, so driving one here
		// starts a real libtorrent session and raises the public-download
		// consent box. That is a `QMessageBox::exec()` with nobody to answer
		// it, and it wedged this suite for three and a half hours: `timeout`
		// sent SIGTERM, the shutdown handler caught it, and the save never
		// finished. A scheme with no source reaches the same refusal and
		// leaves the suite off the network.
		std::function<int(node *)> count_all = [&](node *n) -> int {
			int c = 1;
			for (node *k : n->children)
				c += count_all(k);
			return c;
		};
		const int before = count_all(w4.m_model->root());
		const QUrl external("mailto:someone@example.invalid");

		// **The arrival counter, asked to speak.** It exists to answer
		// whether one click reaches the download path once or twice, and its
		// failure mode is silence -- which is indistinguishable from a click
		// that only arrived once. So it is watched here reaching a known
		// single arrival, and a run that captures nothing fails.
		g_captured.clear();
		qputenv("HYDRA_DOWNLOAD_DEBUG", "1");
		QtMessageHandler prev = qInstallMessageHandler(
		  [](QtMsgType, const QMessageLogContext &, const QString &m) {
			g_captured << m;
		});

		web_view_backend *adopt =
		  from ? from->asked_new_window(external, /*user_initiated=*/true)
		        : nullptr;
		spin(150);

		qInstallMessageHandler(prev);
		qunsetenv("HYDRA_DOWNLOAD_DEBUG");
		check(g_captured.filter("external #").size() == 1,
		       QString("one arrival at the download path is logged once (%1)")
		         .arg(g_captured.filter("external #").size()));
		check(from && adopt == nullptr,
		       "a link that is not a page is offered no view to adopt");
		check(count_all(w4.m_model->root()) == before,
		       QString("and no tab is made for it (%1 new)")
		         .arg(count_all(w4.m_model->root()) - before));

		// **The control, and it is the half that makes the refusal mean
		// something.** A window request for a real page must still produce a
		// tab -- otherwise the check above would pass just as loudly with the
		// whole path broken.
		// **Show the opener again before asking a second time.** The shell
		// only answers a window request from the tab that is current, and
		// `open_node` makes a newly opened tab current -- so a tab leaking
		// from the request above would take `from` out of the running and
		// this control would fail for a reason that is not its own. Measured:
		// with the door guard removed it did exactly that, while the count
		// below passed by counting the leaked tab in place of this one.
		if (page)
			show4(page);
		web_view_backend *adopt_page =
		  from ? from->asked_new_window(QUrl("https://b.example/popup"), true)
		        : nullptr;
		spin(150);
		check(adopt_page != nullptr,
		       "while a page asking for a window still gets one");
		check(count_all(w4.m_model->root()) == before + 1,
		       QString("as a tab of its own (%1 new)")
		         .arg(count_all(w4.m_model->root()) - before));

		// **And a row already saved under the old behaviour opens blank.**
		// Those trees are on disk; loading the magnet would hand it straight
		// back to the scheme handler and start the download again.
		node *stray = w4.m_model->add_tab(nullptr, "a magnet tab",
		                                   "magnet:?xt=urn:btih:fromdisk");
		if (fake_view *v = stray ? show4(stray) : nullptr)
			check(v->url() == QUrl("about:blank"),
			       QString("a magnet row saved by an older build opens blank (%1)")
			         .arg(v->url().toString()));
	}

	section("the tree is copied into backup/ as it was found");

	// **Asked for while the save path is being shaken out**: a lot of copies,
	// kept, so that a tree lost to any of the faults above is recoverable
	// rather than merely explained.
	{
		QTemporaryDir scratch;   // see "a window will not save over a tree"
		const QString dir = scratch.path();
		const QString path = dir + "/tree.txt";
		const QByteArray body =
		  "- [tab] a page worth keeping | https://keep.example/\n";
		{
			QFile f(path);
			f.open(QIODevice::WriteOnly | QIODevice::Text);
			f.write(body);
		}

		main_window w5(&factory, &policy, &filter);
		check(w5.load_tree(path), "a tree that loads");
		const QDir bdir(dir + "/backup");
		const QStringList made =
		  bdir.entryList(QStringList{ "tree-*.txt" }, QDir::Files, QDir::Name);
		check(made.size() == 1,
		       QString("is copied into backup/ once (%1)").arg(made.size()));
		const QByteArray copied = [&] {
			QFile f(bdir.filePath(made.value(0)));
			f.open(QIODevice::ReadOnly);
			return f.readAll();
		}();
		check(copied == body,
		       QString("with the bytes it was found with (%1 of %2)")
		         .arg(copied.size()).arg(body.size()));
	}

	section("the prune keeps the newest and spares what it did not write");

	// **Direction, not just count.** A sort that ran newest-first would leave
	// exactly the right number of files and delete precisely the ones worth
	// keeping, passing any check that only counts. So the survivors are named.
	{
		QTemporaryDir scratch;   // see "a window will not save over a tree"
		const QString dir = scratch.path();
		const QString path = dir + "/tree.txt";
		{
			QFile f(path);
			f.open(QIODevice::WriteOnly | QIODevice::Text);
			f.write("- [tab] the live one | https://live.example/\n");
		}
		const QString bpath = dir + "/backup";
		QDir().mkpath(bpath);
		// Stamped so a plain name sort is a date sort, and dated well before
		// today so the copy taken below is unambiguously the newest.
		for (int i = 0; i < 105; ++i) {
			QFile f(bpath + "/" +
			         QString("tree-20260101-%1.txt")
			           .arg(i, 6, 10, QChar('0')));
			f.open(QIODevice::WriteOnly | QIODevice::Text);
			f.write("old\n");
		}
		// Not ours, and must be left alone: the prune vouches for the
		// directory, but only for the names it writes itself.
		//
		// **`notes.txt` alone is a control that cannot fail**, because the
		// glob never offered it: it tests the wildcard rather than the prune's
		// judgement. The files that separate the two are the ones the glob DOES
		// match and the prune did not write -- another tree's copies in the
		// shared `backup/`, and a name of this tree's with no stamp. They are
		// dated 2025 so a prune that takes them as its own would keep them and
		// delete this tree's real copies.
		{
			QFile f(bpath + "/notes.txt");
			f.open(QIODevice::WriteOnly | QIODevice::Text);
			f.write("somebody's own file\n");
		}
		for (int i = 0; i < 10; ++i) {
			QFile f(bpath + "/" +
			         QString("tree-work-20250101-%1.txt")
			           .arg(i, 6, 10, QChar('0')));
			f.open(QIODevice::WriteOnly | QIODevice::Text);
			f.write("another tree's copy\n");
		}
		// **And the pair that sorts the other way, which is the destructive
		// direction.** `tree-work-...` happens to sort after every
		// `tree-2026...` because a letter is above a digit, so a prefix prune
		// spares it and deletes this tree's instead. A sibling named
		// `tree-2.txt` -- as ordinary a name as any -- backs up to
		// `tree-2-2025...`, and `-` sorts BELOW a digit, so those land at the
		// front of the list and a prefix prune deletes somebody else's copies
		// outright.
		for (int i = 0; i < 4; ++i) {
			QFile f(bpath + "/" +
			         QString("tree-2-20250101-%1.txt")
			           .arg(i, 6, 10, QChar('0')));
			f.open(QIODevice::WriteOnly | QIODevice::Text);
			f.write("the tree-2 sibling's copy\n");
		}
		{
			QFile f(bpath + "/tree-notes.txt");
			f.open(QIODevice::WriteOnly | QIODevice::Text);
			f.write("matches the glob, carries no stamp\n");
		}

		main_window w6(&factory, &policy, &filter);
		check(w6.load_tree(path), "a tree that loads, with 105 copies behind it");

		const QDir bdir(bpath);
		// This tree's own, by the shape it writes: the glob would answer for
		// the other tree's copies as well, which is the thing under test.
		const QRegularExpression mine("\\Atree-\\d{8}-\\d{6}(-\\d+)?\\.txt\\z");
		QStringList held;
		for (const QString &f :
		      bdir.entryList(QStringList{ "tree-*.txt" }, QDir::Files, QDir::Name))
			if (mine.match(f).hasMatch())
				held << f;
		check(held.size() == 100,
		       QString("leaves a hundred of this tree's (%1)").arg(held.size()));
		check(!QFileInfo::exists(bpath + "/tree-20260101-000000.txt") &&
		       !QFileInfo::exists(bpath + "/tree-20260101-000005.txt"),
		       "the oldest are the ones that went");
		check(QFileInfo::exists(bpath + "/tree-20260101-000104.txt"),
		       "the newest staged copy is still there");
		check(QFileInfo::exists(bpath + "/notes.txt"),
		       "and a file it did not write is untouched");
		// **The two directions, and only one of them can go red here.** A
		// prefix prune counts the fifteen strangers toward the hundred, so
		// the count above falls to 89 and catches it. The `tree-work-` and
		// `tree-notes` names then survive for a reason that has nothing to do
		// with the prune's judgement -- they sort last -- so those two checks
		// record the state rather than discriminating, which is worth saying
		// rather than letting them read as evidence.
		check(QFileInfo::exists(bpath + "/tree-work-20250101-000000.txt") &&
		       QFileInfo::exists(bpath + "/tree-work-20250101-000009.txt"),
		      "another tree's copies in the same backup/ are not this tree's "
		      "to prune");
		check(QFileInfo::exists(bpath + "/tree-notes.txt"),
		      "nor is a name that matches the glob and carries no stamp");
		// This one does discriminate: `tree-2-...` sorts ahead of every
		// `tree-2026...`, so a prefix prune deletes it rather than sparing it.
		check(bdir.entryList(QStringList{ "tree-2-*.txt" },
		                      QDir::Files).size() == 4,
		      QString("and a sibling tree's copies that sort AHEAD of this "
		               "tree's are not deleted in its place (%1 of 4)")
		        .arg(bdir.entryList(QStringList{ "tree-2-*.txt" },
		                             QDir::Files).size()));
	}

	section("switching tabs abandons an element pick in progress");

	// **Zap an Element arms the picker with the url of the tab in front.**
	// Without abandoning it on a tab switch, a pick made in the new tab would
	// be scoped to the old one -- begin() set m_page_url from the first tab.
	// sync_page_context cancels it on the switch, and element_picked's gate
	// makes a pick after that a no-op.
	{
		main_window w9(&factory, &policy, &filter);
		w9.resize(900, 600);
		w9.show();
		spin(150);

		auto open9 = [&](node *n) {
			emit w9.m_tree->activated(
			  w9.m_proxy->mapFromSource(w9.m_model->index_for_node(n)));
			spin(200);
		};
		node *a = w9.m_model->add_tab(nullptr, "A", "https://a.example/");
		node *b = w9.m_model->add_tab(nullptr, "B", "https://b.example/");
		open9(a);

		check(w9.m_picker != nullptr, "the window has an element picker");
		if (w9.m_picker) {
			QSignalSpy picked(w9.m_picker, &element_picker::picked);
			w9.m_picker->begin("https://a.example/");
			check(w9.m_picker->active(), "a pick is armed on tab A");

			open9(b);   // switch to B -> sync_page_context
			check(!w9.m_picker->active(),
			       "switching to tab B abandons it");

			w9.m_picker->element_picked(
			  R"({"tag":"DIV","id":"x","selector":"div#x"})");
			check(picked.count() == 0,
			       "and a pick after the switch is a no-op, not a rule for A");
		}
	}

	section("kiosk takes the page without showing another tab's");

	// **Taking the page out of the stack showed the next one.** Kiosk, and on
	// Android a page's fullscreen, hand the current page to the stage; the
	// stack then put another tab's page up, hidden again when the window
	// went -- seen in the phone's view trace as another WebView shown and
	// hidden behind a video going fullscreen (2026-12-12).
	{
		main_window w10(&factory, &policy, &filter);
		w10.resize(900, 600);
		w10.show();
		spin(150);
		auto open10 = [&](node *n) {
			emit w10.m_tree->activated(
			  w10.m_proxy->mapFromSource(w10.m_model->index_for_node(n)));
			spin(200);
		};
		node *a = w10.m_model->add_tab(nullptr, "A", "https://a.example/");
		node *b = w10.m_model->add_tab(nullptr, "B", "https://b.example/");
		open10(b);
		open10(a);
		web_view_backend *va = w10.m_views_by_id.value(a->id, nullptr);
		web_view_backend *vb = w10.m_views_by_id.value(b->id, nullptr);
		check(va && vb && w10.m_stack->currentWidget() == va->widget(),
		      "A in front, B's page kept behind it");
		if (va && vb && w10.m_kiosk) {
			show_count counter;
			vb->widget()->installEventFilter(&counter);
			w10.m_kiosk->action()->trigger();
			spin(150);
			check(w10.m_kiosk->active() && w10.m_kiosk->view() == va,
			      "kiosk holds A");
			check(counter.shows == 0,
			      QString("and B's page was never put up (%1 shows)").arg(counter.shows));
			w10.m_kiosk->action()->trigger();
			spin(150);
			check(w10.m_stack->currentWidget() == va->widget(),
			      "leaving it brings A back in front");
			vb->widget()->removeEventFilter(&counter);
		}
	}

	section("a zoom that cannot be written says so");
	{
		// `save_zoom` used to return void with `commit()`'s answer discarded
		// -- the one store in the profile whose failed write reached nobody,
		// while `filter_list`, `policy_engine` and their siblings all report
		// through `saved_or_said`. A profile directory that cannot be written
		// lost every remembered zoom silently.
		//
		// Driven through the menu action rather than by calling the writer,
		// because what is asserted is that the failure reaches the PERSON. A
		// correct `save_zoom` whose answer nothing reads is the defect being
		// replaced, and only the status bar can tell the two apart -- which
		// is also how the confirmation was caught overwriting the warning one
		// line later.
		//
		// A read-only target is refused by `QSaveFile::open`, so the checks
		// above reach the open guard rather than `commit()`. The last one
		// here reaches commit, by the means `test_settings` measured: a file-
		// size limit, under which the open succeeds and the write reports
		// every byte taken while none of them lands.
		// Its own directory, for the reason the unreadable-tree section
		// above carries: a fixed name in the shared temp directory belongs
		// to whoever made it first, and this one then cannot be cleared or
		// written.
		QTemporaryDir zscratch;
		const QString zdir = zscratch.path();
		check(zscratch.isValid(),
		      "there is a scratch directory to make read-only");

		main_window wz(&factory, &policy, &filter);
		wz.resize(900, 600);
		wz.show();
		spin(150);
		wz.m_zoom_path = zdir + "/zoom.json";

		QAction *zin = nullptr;
		for (QAction *a : wz.findChildren<QAction *>())
			if (a->text().remove('&') == "Zoom In") { zin = a; break; }
		check(zin != nullptr, "the Zoom In action is in the window");

		node *t = wz.m_model->add_tab(nullptr, "zoomed", "https://z.example/");
		emit wz.m_tree->activated(
		  wz.m_proxy->mapFromSource(wz.m_model->index_for_node(t)));
		spin(200);
		check(wz.m_views_by_id.contains(t->id), "and a tab is showing to zoom");

		if (zin && wz.m_views_by_id.contains(t->id)) {
			zin->trigger();
			spin(50);
			check(QFile::exists(wz.m_zoom_path),
			       "a zoom it can write reaches the disk");
			check(wz.m_zoom.value(t->id, 1.0) > 1.0,
			       "and is remembered against the tab");
			check(wz.m_status->currentMessage().startsWith("Zoom "),
			       "with the window confirming the new level");

			// As root the permission bits are advice, so a 0400 file is
			// written without complaint and these would fail against correct
			// code. Skipped rather than adapted, as test_state does.
			if (::geteuid() == 0) {
				std::printf("  --    running as root: a read-only file is "
				             "still writable, so the failed-save checks are "
				             "skipped\n");
			} else {
				QFile::setPermissions(wz.m_zoom_path, QFile::ReadOwner);
				const double before = wz.m_zoom.value(t->id, 1.0);
				zin->trigger();
				spin(50);
				check(wz.m_status->currentMessage().contains("Could not save"),
				       "a zoom it cannot write is reported, not swallowed");
				check(!wz.m_status->currentMessage().startsWith("Zoom "),
				       "and the confirmation does not overwrite the warning");
				check(wz.m_zoom.value(t->id, 1.0) > before,
				       "while the window keeps the new level in memory, which "
				       "is what makes \"in this session only\" true");
				QFile::setPermissions(wz.m_zoom_path,
				                       QFile::ReadOwner | QFile::WriteOwner);
			}

			// **And the same failure arriving at the flush rather than
			// the open**, which is the shape a full disk actually has and
			// the one a permission bit cannot imitate. `m_zoom` is public
			// precisely so a test can put something in it; sixty rows take
			// the file past the limit. SIGXFSZ is ignored or the write
			// kills the suite, and the limit is the whole process's for
			// the two statements it is set across.
			for (int i = 0; i < 60; ++i)
				wz.m_zoom.insert(
				  QString("node-%1-with-a-long-enough-id").arg(i), 1.25);
			void (*was_sig)(int) = ::signal(SIGXFSZ, SIG_IGN);
			rlimit was{};
			::getrlimit(RLIMIT_FSIZE, &was);
			rlimit capped = was;
			capped.rlim_cur = 1024;
			const bool set = ::setrlimit(RLIMIT_FSIZE, &capped) == 0;
			if (set)
				zin->trigger();
			::setrlimit(RLIMIT_FSIZE, &was);
			::signal(SIGXFSZ, was_sig);
			if (!set) {
				std::printf("  --    RLIMIT_FSIZE could not be lowered "
				             "here, so the flush check is skipped\n");
			} else {
				check(wz.m_status->currentMessage().contains("Could not "
				                                               "save"),
				       "a zoom whose bytes never reach the disk is "
				       "reported too");
			}
		}
		QDir(zdir).removeRecursively();
	}

	section("a zoom store it cannot read is not written over");
	{
		// The other direction of the section above, and the expensive one.
		// `save_zoom` writes the whole map every time, so a zoom.json read as
		// empty is REPLACED by the first Ctrl+= -- every remembered zoom gone
		// for one damaged file, and the file that held them already
		// overwritten by the time anybody wonders. Five stores here went
		// through `keep_or_disown` for exactly this and the zoom did not.
		//
		// A truncated file rather than an unreadable one, so the check runs
		// as root too: `QJsonDocument::fromJson` answers both with an empty
		// object, which is the value a profile with no zooms also has.
		//
		// XDG_DATA_HOME because the window builds its own path from
		// AppDataLocation in the constructor, which is the code under test --
		// assigning `m_zoom_path` afterwards would skip it.
		QTemporaryDir hscratch;
		const QString zhome = hscratch.path();
		check(hscratch.isValid(), "and one to stand in for XDG_DATA_HOME");
		const QByteArray xdg_was = qgetenv("XDG_DATA_HOME");
		qputenv("XDG_DATA_HOME", zhome.toUtf8());
		const QString adir =
		  QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
		check(adir.startsWith(zhome),
		       QString("the data location follows XDG_DATA_HOME (%1)").arg(adir));
		QDir().mkpath(adir);
		const QString zpath = QDir(adir).filePath("zoom.json");

		auto put = [&](const QByteArray &bytes) {
			QFile f(zpath);
			f.open(QIODevice::WriteOnly | QIODevice::Truncate);
			f.write(bytes);
		};

		// The control first: a good file is read and the path is kept, so a
		// disowned path afterwards is the guard firing rather than the window
		// never having found the file at all.
		put("{\"n1\":1.5,\"n2\":2.0}");
		{
			main_window wg(&factory, &policy, &filter);
			spin(100);
			check(wg.m_zoom.size() == 2, "a zoom store it can read is loaded");
			check(wg.m_zoom_path == zpath,
			       "and the window keeps writing to it");
		}

		put("{\"n1\":1.5,\"n2\":2.");   // cut off mid-number
		const QByteArray damaged = [&] {
			QFile f(zpath); f.open(QIODevice::ReadOnly); return f.readAll();
		}();
		{
			main_window wd(&factory, &policy, &filter);
			wd.resize(900, 600);
			wd.show();
			spin(150);
			check(wd.m_zoom.isEmpty(), "a damaged one loads nothing");
			check(wd.m_zoom_path.isEmpty(),
			       "and the window disowns it rather than writing over it");
			check(wd.m_status->currentMessage().contains("could not be read"),
			       QString("saying so, since the person is the only one who "
			                "can fix it (bar reads \"%1\")")
			         .arg(wd.m_status->currentMessage().left(24)));

			// The whole point: zoom something and the file is still there.
			QAction *zin = nullptr;
			for (QAction *a : wd.findChildren<QAction *>())
				if (a->text().remove('&') == "Zoom In") { zin = a; break; }
			node *t = wd.m_model->add_tab(nullptr, "z", "https://z.example/");
			emit wd.m_tree->activated(
			  wd.m_proxy->mapFromSource(wd.m_model->index_for_node(t)));
			spin(200);
			if (zin)
				zin->trigger();
			spin(100);
			const QByteArray still = [&] {
				QFile f(zpath); f.open(QIODevice::ReadOnly); return f.readAll();
			}();
			check(still == damaged,
			       "with the file it could not read untouched by a zoom");
		}

		// The same guard on the store beside it, and the wiring is the whole
		// of what is left to check: `download_manager` is given its path only
		// when the read succeeded, so a history it could not read is one it
		// never writes to. The manager half -- no path, no write -- is
		// `test_settings`. A good zoom.json here so the message on the bar is
		// unambiguously the history's, the history being read first.
		put("{}");
		{
			QFile h(QDir(adir).filePath("download-history.json"));
			h.open(QIODevice::WriteOnly | QIODevice::Truncate);
			h.write("[{\"url\":\"http://x/a\",\"status\":\"do");
		}
		{
			main_window wh(&factory, &policy, &filter);
			spin(100);
			check(wh.m_status->currentMessage().startsWith("The download "
			                                                "history"),
			       QString("a damaged download history is disowned too (bar "
			                "reads \"%1\")")
			         .arg(wh.m_status->currentMessage().left(24)));
		}

		if (xdg_was.isEmpty())
			qunsetenv("XDG_DATA_HOME");
		else
			qputenv("XDG_DATA_HOME", xdg_was);
		QDir(zhome).removeRecursively();
	}

	section("the site panel does not offer subdomains of an address");
	{
		// `etld_plus_one` is last-two-labels by its own account, so "This
		// domain" for `192.168.1.10` would write `*.1.10` -- a rule matching
		// nothing real, stored and listed as though it governed the box in
		// the address bar. An address has no subdomains, so that scope is
		// greyed the way the no-page case already greys both, and the
		// exact-host scope is left working.
		policy_engine pe;
		site_policy_dialog dlg(&pe);
		QComboBox *scope = nullptr;
		// Found by its contents rather than by being first: there is one
		// combo per feature in here too, and construction order is not
		// something a test should depend on.
		for (QComboBox *c : dlg.findChildren<QComboBox *>())
			if (c->count() == 3 && c->itemText(0) == "This host") {
				scope = c;
				break;
			}
		check(scope, "the scope selector is findable by its own entries");
		if (scope) {
			auto enabled = [&](int i) {
				auto *m = qobject_cast<QStandardItemModel *>(scope->model());
				return m && m->item(i) && m->item(i)->isEnabled();
			};
			dlg.set_host("www.example.com");
			check(enabled(0) && enabled(1),
			      "a name offers both of the per-site scopes");
			check(scope->itemText(1).contains("*.example.com"),
			      QString("and names the pattern it would write (%1)")
			          .arg(scope->itemText(1)));

			dlg.set_host("192.168.1.10");
			check(enabled(0), "an address keeps the exact-host scope");
			check(!enabled(1),
			      "and loses the domain scope, which could not have matched");
			check(scope->itemText(1) == "This domain",
			      QString("with no pattern in the label, there being none to "
			               "name (%1)").arg(scope->itemText(1)));

			// A selection already sitting on it has to move, or the panel
			// rests on a greyed entry and the next edit writes the pattern
			// that entry names.
			dlg.set_host("www.example.com");
			scope->setCurrentIndex(1);
			dlg.set_host("192.168.1.10");
			check(scope->currentIndex() == 0,
			      QString("and a selection on it falls back to the host rather "
			               "than to global (%1)").arg(scope->currentIndex()));
		}
	}

	section("a new tree's first tab adopts the old tree's live view");
	{
		// **Measured, and it is worse than the leak it was being written
		// for.** `tab_tree_model::load` does `delete m_root` and emits nothing
		// per node, so replacing a window's tree leaves every live view in
		// `m_views_by_id` under an id the model no longer knows. The shell
		// keys views, the stack, zoom, the loading set and `state/<id>.blob`
		// by id -- and **an id is unique within a tree, not across trees**,
		// because `unused_id` hands out the first free name. The first tab of
		// any tree is `t-2`.
		//
		// So the new tree's first tab does not get a stale view *alongside*
		// its own: `open_node` finds a view already filed under `t-2` and
		// uses it. The tab shows the previous tree's page, with that page's
		// history and zoom, and writes to its state blob.
		//
		// Same root cause as the id collision fixed in `remint_if_taken`:
		// something keyed by id where the id is not unique over the keys'
		// lifetime. There it was two nodes in one tree; here it is two trees
		// in one window.
		QTemporaryDir scratch;
		check(scratch.isValid(), "there is a scratch directory for two trees");
		main_window w(&factory, &policy, &filter);
		w.resize(900, 600);
		w.show();
		spin(100);
		check(w.load_tree(scratch.path() + "/first.txt"),
		      "a window opens on one tree");

		node *first = w.m_model->add_tab(nullptr, "from the first tree",
		                                  "http://one.example/");
		emit w.m_tree->activated(
		  w.m_proxy->mapFromSource(w.m_model->index_for_node(first)));
		spin(200);
		web_view_backend *view = w.m_views_by_id.value(first->id, nullptr);
		check(view != nullptr, "and its first tab has a live view");
		const QString id_before = first->id;

		check(w.load_tree(scratch.path() + "/second.txt"),
		      "then the window is pointed at another tree");
		check(w.m_views_by_id.contains(id_before) &&
		          w.m_model->node_by_id(id_before) == nullptr,
		      "which leaves that view filed under an id the model has lost");

		node *fresh = w.m_model->add_tab(nullptr, "from the second tree",
		                                  "http://two.example/");
		check(fresh->id == id_before,
		      QString("and the new tree's first tab is handed the same id "
		               "(%1 == %2)").arg(fresh->id, id_before));

		emit w.m_tree->activated(
		  w.m_proxy->mapFromSource(w.m_model->index_for_node(fresh)));
		spin(250);

		// The defect, as an identity rather than a symptom: the same object.
		check(w.m_views_by_id.value(fresh->id, nullptr) == view,
		      "so opening it adopts the previous tree's view rather than "
		      "making one");
		if (auto *fv = static_cast<fake_view *>(
		        w.m_views_by_id.value(fresh->id, nullptr)))
			check(fv->url().toString().startsWith("http://one.example"),
			      QString("and it is still showing the other tree's page "
			               "(%1)").arg(fv->url().toString()));

		// **Pinned as measured behaviour, not as behaviour anybody chose.**
		// Fixing it means keying views -- and the state blobs beside them --
		// per tree rather than per id, which is a decision about what a
		// window switching trees should do with the first tree's saved state;
		// `project.md` has the question. If this starts failing because that
		// landed, this section is what should say so.
	}


	section("a background tab is loaded before it is clicked");
	{
		// **The reported problem.** A row that never took the foreground had
		// no view and therefore no page: `open_new_window` created the node,
		// said so in the status bar, and stopped. So the first click paid the
		// whole fetch, and on a site that answers slowly that is the wait.
		const bool was_on = settings_store::preload_background_tabs();
		settings_store::set_preload_background_tabs(true);
		// The cap through the environment rather than the stored setting:
		// `live_view_cap` honours it, and it leaves no state behind for the
		// sections after this one.
		qputenv("HYDRA_MAX_LIVE_VIEWS", "3");

		main_window p(&factory, &policy, &filter);
		if (p.layout()) p.layout()->setSizeConstraint(QLayout::SetNoConstraint);
		p.setMinimumSize(0, 0);
		p.resize(360, 800);

		node *bg = p.m_model->add_tab(nullptr, "slow site",
		                               "https://fnirsi.example/product/1");
		check(bg && bg->type == node_type::unopened_tab,
		       "a new row starts unopened, with no view");
		check(!live_view(p, bg), "and nothing is loading for it");

		const QDateTime seen_before = bg->last_seen;
		p.preload_background_tab(bg);
		fake_view *v = live_view(p, bg);
		check(v, "preloading gives it a view");
		check(v && v->url().toString() == "https://fnirsi.example/product/1",
		       QString("pointed at the row's own address (%1)")
		           .arg(v ? v->url().toString() : QStringLiteral("none")));
		// **`open_tab` is the honest type**, because the vocabulary records
		// what a row HAS rather than where it is.
		check(bg->type == node_type::open_tab,
		       "and the row says it holds a live view");
		// **`last_seen` must not move.** It is what the startup warm-up sorts
		// by and what a person reads as "when I was last here"; touching it
		// would make every warmed tab look recently visited.
		check(bg->last_seen == seen_before,
		       "while last_seen is left alone, because nobody has seen it");

		// **Nothing was brought to the front**, which is the other half of
		// the complaint: a background tab that stole the screen would be a
		// worse bug than the one being fixed.
		check(!v || !v->widget()->isVisible(),
		       "and it is not the page on screen");

		settings_store::set_preload_background_tabs(was_on);
		qunsetenv("HYDRA_MAX_LIVE_VIEWS");
	}

	section("a new tab is the one row selected, Ctrl still held");
	{
		// **Two rows lit after Ctrl+T** (2026-12-11, a new user on a virtual
		// screen): under ExtendedSelection `setCurrentIndex` asks the keyboard,
		// and the Ctrl of Ctrl+T toggled the new row in beside the old.
		main_window p(&factory, &policy, &filter);
		p.show();
		spin(50);
		node *first = p.m_model->add_tab(nullptr, "first", "https://first.example/");
		emit p.m_tree->activated(p.m_proxy->mapFromSource(p.m_model->index_for_node(first)));
		spin(100);
		QTest::keyPress(p.m_tree, Qt::Key_Control);   // held, as during Ctrl+T
		p.new_tab();
		spin(100);
		const int selected = int(p.m_tree->selectionModel()->selectedRows().size());
		QTest::keyRelease(p.m_tree, Qt::Key_Control);
		check(selected == 1, QString("one row selected, not the old one too (%1)").arg(selected));
	}

	section("warming loads only tabs somebody has been in");
	{
		// **A new person's first start loaded six sites by itself** (2026-12-11,
		// a fresh profile on a virtual screen): the example's tabs carried
		// made-up "seen" times. A tab is warmed only if it was seen after it
		// was made, and a start that seeded the tree warms nothing.
		const bool was_on = settings_store::preload_background_tabs();
		settings_store::set_preload_background_tabs(true);
		qputenv("HYDRA_MAX_LIVE_VIEWS", "8");
		auto make = [&](main_window &p, node **used, node **never) {
			const QDateTime made = QDateTime::currentDateTime().addDays(-3);
			*used = p.m_model->add_tab(nullptr, "used", "https://used.example/");
			*never = p.m_model->add_tab(nullptr, "never", "https://never.example/");
			(*used)->created = made;
			(*used)->last_seen = made.addDays(1);
			(*never)->created = made;
			(*never)->last_seen = made;
		};
		{
			main_window p(&factory, &policy, &filter);
			node *used = nullptr, *never = nullptr;
			make(p, &used, &never);
			p.warm_recent_tabs();
			spin(100);
			check(live_view(p, used), "a tab seen after it was made is warmed");
			check(!live_view(p, never), "one never looked at since it was made is not");
		}
		{
			main_window p(&factory, &policy, &filter);
			p.set_warm_tabs(false);
			node *used = nullptr, *never = nullptr;
			make(p, &used, &never);
			p.warm_recent_tabs();
			spin(100);
			check(!live_view(p, used) && !live_view(p, never),
			      "and on a start that seeded the tree, none is");
		}
		qunsetenv("HYDRA_MAX_LIVE_VIEWS");
		settings_store::set_preload_background_tabs(was_on);
	}

	section("warming never costs a page somebody is using");
	{
		// **The trade this must not make.** A preload that went over the cap
		// would have `enforce_live_cap` evict the least-recently-used view to
		// make room for one nobody has asked for -- a page in use given up
		// for a guess, which is worse than the wait it saves.
		const bool was_on = settings_store::preload_background_tabs();
		settings_store::set_preload_background_tabs(true);
		qputenv("HYDRA_MAX_LIVE_VIEWS", "2");

		main_window p(&factory, &policy, &filter);
		if (p.layout()) p.layout()->setSizeConstraint(QLayout::SetNoConstraint);
		p.setMinimumSize(0, 0);
		p.resize(360, 800);

		node *reading = p.m_model->add_tab(nullptr, "reading",
		                                    "https://read.example/");
		node *one = p.m_model->add_tab(nullptr, "one", "https://1.example/");
		node *two = p.m_model->add_tab(nullptr, "two", "https://2.example/");
		// Driven through the tree's own signal, which is how a person opens a
		// tab -- the suite's existing idiom, and it exercises the path rather
		// than the function.
		auto open = [&](node *n) {
			const QModelIndex idx =
			  p.m_proxy->mapFromSource(p.m_model->index_for_node(n));
			emit p.m_tree->activated(idx);
			spin(120);
		};
		open(reading);
		check(live_view(p, reading), "a tab is open and in front");
		const int cap = p.live_view_cap();
		check(cap == 2, QString("with a cap of two (%1)").arg(cap));

		p.preload_background_tab(one);
		p.preload_background_tab(two);
		check(int(p.m_views_by_id.size()) <= cap,
		       QString("the cap still holds after warming (%1 of %2)")
		           .arg(p.m_views_by_id.size()).arg(cap));
		check(live_view(p, reading),
		       "and the page being read still has its view");
		// Exactly one of the two fitted, because one slot was taken.
		const int warmed = (live_view(p, one) ? 1 : 0) +
		                    (live_view(p, two) ? 1 : 0);
		check(warmed == 1,
		       QString("one of the two fitted the headroom, not both (%1)")
		           .arg(warmed));

		// **A warmed view is the first to go, not the last.** Parked at the
		// back of the LRU rather than touched to the front, so opening
		// another tab gives up the guess instead of the page in use.
		node *third = p.m_model->add_tab(nullptr, "third",
		                                  "https://3.example/");
		open(third);
		check(live_view(p, third), "opening a third tab works");
		check(live_view(p, third),
		       "the tab just opened has its view");
		// **The discriminating assertion, and the first version was vacuous.**
		// It read `!live_view(one) || !live_view(two)`, and only one of those
		// two was ever warmed -- so the other's absence made it true whatever
		// the code did. Sabotaging the parking produced no failure at all,
		// which is how it was caught: reading WHICH checks went red rather
		// than that some did.
		//
		// What separates the two implementations is which view the cap gives
		// up. Parked at the back of the LRU, the warmed one is oldest and
		// goes. Touched to the front, it is newest and `reading` goes
		// instead -- the page somebody was on, for a page nobody asked for.
		check(live_view(p, reading),
		       "and the page being read kept its view, not the warmed one");
		check(!live_view(p, one) && !live_view(p, two),
		       "which means the warmed view is the one that went");

		settings_store::set_preload_background_tabs(was_on);
		qunsetenv("HYDRA_MAX_LIVE_VIEWS");
	}

	section("what warming declines, and the setting that stops it");
	{
		const bool was_on = settings_store::preload_background_tabs();
		settings_store::set_preload_background_tabs(true);
		qputenv("HYDRA_MAX_LIVE_VIEWS", "8");

		main_window p(&factory, &policy, &filter);
		if (p.layout()) p.layout()->setSizeConstraint(QLayout::SetNoConstraint);
		p.setMinimumSize(0, 0);
		p.resize(360, 800);

		node *dir = p.m_model->add_folder(nullptr, "a folder");
		p.preload_background_tab(dir);
		check(!dir || !live_view(p, dir), "a folder has no page to warm");

		node *blank = p.m_model->add_tab(nullptr, "empty", QString());
		p.preload_background_tab(blank);
		check(!live_view(p, blank),
		       "nor does a row with no address");

		// **A magnet row is the one that would have been actively harmful.**
		// `open_new_window` records it: loading such a url hands it back to
		// the scheme handler and starts the download again, so a preloader
		// that skipped this check would have reintroduced that defect by a
		// new route.
		node *mag = p.m_model->add_tab(nullptr, "a magnet",
		                                "magnet:?xt=urn:btih:abc");
		p.preload_background_tab(mag);
		check(!live_view(p, mag),
		       "and a magnet row is refused, as it is at the door");

		// The setting, which is the whole of the off switch.
		settings_store::set_preload_background_tabs(false);
		node *off = p.m_model->add_tab(nullptr, "off", "https://off.example/");
		p.preload_background_tab(off);
		check(!live_view(p, off),
		       "with the setting off, nothing is warmed at all");
		check(off && off->type == node_type::unopened_tab,
		       "and the row is left as it was");

		settings_store::set_preload_background_tabs(was_on);
		qunsetenv("HYDRA_MAX_LIVE_VIEWS");
	}

	section("a restored session warms the tabs it was last in");
	{
		// **Where the problem bites hardest.** A restored session is entirely
		// rows, so every first visit pays a full fetch. Warming the ones a
		// person was last in makes the common case a switch.
		const bool was_on = settings_store::preload_background_tabs();
		settings_store::set_preload_background_tabs(true);
		qputenv("HYDRA_MAX_LIVE_VIEWS", "3");

		main_window p(&factory, &policy, &filter);
		if (p.layout()) p.layout()->setSizeConstraint(QLayout::SetNoConstraint);
		p.setMinimumSize(0, 0);
		p.resize(360, 800);

		// Three rows, deliberately in the OPPOSITE tree order to their
		// recency -- which is the fixture that separates "sorted by
		// last_seen" from "whatever is filed first". Tree order would warm
		// `oldest`, and the point is that it does not.
		node *oldest = p.m_model->add_tab(nullptr, "oldest",
		                                   "https://old.example/");
		node *middle = p.m_model->add_tab(nullptr, "middle",
		                                   "https://mid.example/");
		node *newest = p.m_model->add_tab(nullptr, "newest",
		                                   "https://new.example/");
		const QDateTime now = QDateTime::currentDateTime();
		// Made a month ago, as a restored session's tabs were: a tab seen
		// before it was made is not one, and is not warmed.
		for (node *n : { oldest, middle, newest })
			n->created = now.addDays(-30);
		oldest->last_seen = now.addDays(-9);
		middle->last_seen = now.addDays(-5);
		newest->last_seen = now.addSecs(-60);

		p.warm_recent_tabs();
		// **One slot is left free for the tab the person opens next**, so a
		// cap of three warms two. Filling it would make the first click go
		// over the cap, evicting a warmed view and writing its blob -- churn
		// bought with the work that was supposed to save time.
		check(int(p.m_views_by_id.size()) == 2,
		       QString("two of three warmed, one slot kept free (%1)")
		           .arg(p.m_views_by_id.size()));
		check(live_view(p, newest) && live_view(p, middle),
		       "the two most recently used are the ones warmed");
		check(!live_view(p, oldest),
		       "and the one furthest back is left as a row");

		settings_store::set_preload_background_tabs(was_on);
		qunsetenv("HYDRA_MAX_LIVE_VIEWS");
	}

	section("an operation nobody asked to unfold the tree leaves it folded");
	{
		// **Reported: making a new tab unfolds folders that were closed.**
		// Eight operations called `m_tree->expandAll()`, and for most of them
		// it was collateral damage with no purpose: `open_node` already
		// reveals the row it opens through `show_node`, which expands that
		// row's ancestors and nothing else.
		main_window p(&factory, &policy, &filter);
		if (p.layout()) p.layout()->setSizeConstraint(QLayout::SetNoConstraint);
		p.setMinimumSize(0, 0);
		p.resize(360, 800);
		p.show();
		spin(150);

		node *a  = p.m_model->add_folder(nullptr, "kept open");
		node *a1 = p.m_model->add_tab(a, "inside a", "https://a1.example/");
		node *b  = p.m_model->add_folder(nullptr, "folded by hand");
		node *b1 = p.m_model->add_tab(b, "inside b", "https://b1.example/");
		check(a && a1 && b && b1, "two folders with a tab in each");

		auto at = [&](node *n) {
			return p.m_proxy->mapFromSource(p.m_model->index_for_node(n));
		};
		p.m_tree->expandAll();
		p.m_tree->setExpanded(at(b), false);
		check(p.m_tree->isExpanded(at(a)) && !p.m_tree->isExpanded(at(b)),
		       "one open and one folded, which is the state to preserve");

		// A new tab under the open folder. The fold on the other one is the
		// thing that used to go.
		p.m_tree->setCurrentIndex(at(a));
		p.new_tab();
		spin(120);
		check(!p.m_tree->isExpanded(at(b)),
		       "making a tab leaves the folded folder folded");
		check(p.m_tree->isExpanded(at(a)),
		       "while the one the new tab went into is open, as it must be");

		// **Revealing a node is still allowed to open its own ancestors**, and
		// that is the half a blanket fix would have broken: a new row inside a
		// shut folder has to become visible, or the operation looks like it
		// did nothing.
		p.m_tree->setExpanded(at(a), false);
		p.m_tree->show_node(a1);
		check(p.m_tree->isExpanded(at(a)),
		       "show_node opens the ancestors of what it reveals");
		check(!p.m_tree->isExpanded(at(b)),
		       "and still leaves the unrelated folder alone");

		// Changing the sort order expanded everything too, for nothing:
		// `set_sort_mode` only changes the sort role, and a QTreeView keeps
		// its expansion across a sort.
		p.m_tree->setExpanded(at(a), false);
		if (p.m_sort_box) {
			p.m_sort_box->setCurrentIndex(1);
			spin(120);
			check(!p.m_tree->isExpanded(at(b)) && !p.m_tree->isExpanded(at(a)),
			       "re-sorting leaves both folds as they were");
			p.m_sort_box->setCurrentIndex(0);
			spin(120);
		}
	}

	section("a search expands to show matches, and gives the folds back");
	{
		// **Searching SHOULD expand**, or the matches are invisible. What was
		// missing is the other half: nothing put the tree back when the box
		// emptied, so one search was the end of whatever was folded.
		main_window p(&factory, &policy, &filter);
		if (p.layout()) p.layout()->setSizeConstraint(QLayout::SetNoConstraint);
		p.setMinimumSize(0, 0);
		p.resize(360, 800);
		p.show();
		spin(150);

		// **BOTH folders have to match the search**, which the first version
		// of this fixture got wrong: it put the match in one folder only, so
		// the search filtered the folded folder away entirely -- and
		// `isExpanded` on an index the proxy no longer has is false. The
		// assertion then passed because the folder was collapsed throughout,
		// never expanded and so never restored. Measured with a probe
		// printing the state at each step, after sabotaging the restore
		// produced no failure at all.
		node *a  = p.m_model->add_folder(nullptr, "kept open");
		node *a1 = p.m_model->add_tab(a, "needle one",
		                               "https://needle1.example/");
		node *b  = p.m_model->add_folder(nullptr, "folded by hand");
		node *b1 = p.m_model->add_tab(b, "needle two",
		                               "https://needle2.example/");
		check(a1 && b1, "a match inside each folder, so neither is filtered");

		auto at = [&](node *n) {
			return p.m_proxy->mapFromSource(p.m_model->index_for_node(n));
		};
		p.m_tree->expandAll();
		p.m_tree->setExpanded(at(b), false);
		check(!p.m_tree->isExpanded(at(b)), "with one folded");

		if (p.m_search) {
			p.m_search->setText("needle");
			spin(150);
			check(p.m_tree->isExpanded(at(a)) && p.m_tree->isExpanded(at(b)),
			       "searching expands both, so every match is visible");

			// **Typed rather than set once**, because the hold is taken on the
			// first keystroke and every later one must not overwrite it with
			// the expanded state the previous keystroke produced.
			p.m_search->setText("needl");
			spin(60);
			p.m_search->setText("need");
			spin(60);

			p.m_search->clear();
			spin(150);
			check(!p.m_tree->isExpanded(at(b)),
			       "and clearing it gives back the fold that was there");
			check(p.m_tree->isExpanded(at(a)),
			       "while the folder that was open is open again");
		}
	}

	section("the three sweeps that were a judgement, and are not now");
	{
		// `open_reorganizer`, `undo_reorganize` and `show_mirror_tabs` each
		// expanded everything on the grounds that a proposal or an import is
		// something you want to see whole. That is true of the thing they
		// made and not of the rest of the tree, which is the same objection
		// the other five answered.
		main_window p(&factory, &policy, &filter);
		if (p.layout()) p.layout()->setSizeConstraint(QLayout::SetNoConstraint);
		p.setMinimumSize(0, 0);
		p.resize(360, 800);
		p.show();
		spin(150);

		node *keep = p.m_model->add_folder(nullptr, "folded by hand");
		node *kid  = p.m_model->add_tab(keep, "inside", "https://in.example/");
		node *outer = p.m_model->add_folder(nullptr, "outer");
		node *inner = p.m_model->add_folder(outer, "inner");
		check(kid && inner, "a folder to leave alone and a nested one to reveal");

		auto at = [&](node *n) {
			return p.m_proxy->mapFromSource(p.m_model->index_for_node(n));
		};
		p.m_tree->expandAll();
		p.m_tree->setExpanded(at(keep), false);
		p.m_tree->setExpanded(at(outer), false);
		check(!p.m_tree->isExpanded(at(keep)) &&
		          !p.m_tree->isExpanded(at(outer)),
		       "both folded to begin with");

		// **`reveal_ids` is what the reorganizer uses now**, given the ids of
		// the folders it invented. The nested one is the case that matters: a
		// new folder inside a shut folder has to become visible, which needs
		// the ancestors opened outermost first.
		p.m_tree->reveal_ids({ inner->id });
		check(p.m_tree->isExpanded(at(outer)),
		       "revealing a nested folder opens the folder above it");
		check(p.m_tree->isExpanded(at(inner)),
		       "and the folder itself, so its contents show");
		check(!p.m_tree->isExpanded(at(keep)),
		       "while the unrelated fold is left closed");

		// An id nothing knows is not an error: a reorganize whose folder was
		// removed before the reveal should not take the sweep with it.
		p.m_tree->reveal_ids({ QStringLiteral("no-such-id") });
		check(!p.m_tree->isExpanded(at(keep)),
		       "an unknown id reveals nothing and expands nothing");
	}

	section("an undo keeps the folds the reset already carried");
	{
		// **`restore_snapshot` wraps itself in beginResetModel/endResetModel**,
		// and the view's remember/reopen pair is connected to exactly that --
		// so the folds survive the restore on their own, and the `expandAll`
		// that followed was throwing away the preservation that had just
		// happened.
		main_window p(&factory, &policy, &filter);
		if (p.layout()) p.layout()->setSizeConstraint(QLayout::SetNoConstraint);
		p.setMinimumSize(0, 0);
		p.resize(360, 800);
		p.show();
		spin(150);

		node *a = p.m_model->add_folder(nullptr, "stays open");
		p.m_model->add_tab(a, "one", "https://1.example/");
		node *b = p.m_model->add_folder(nullptr, "folded by hand");
		p.m_model->add_tab(b, "two", "https://2.example/");

		auto at = [&](node *n) {
			return p.m_proxy->mapFromSource(p.m_model->index_for_node(n));
		};
		p.m_tree->expandAll();
		p.m_tree->setExpanded(at(b), false);

		// Snapshot, change the tree, then revert -- the real sequence, since
		// an undo with nothing to undo returns immediately and would make
		// this pass without restoring anything.
		p.m_undo = p.m_model->take_snapshot();
		p.m_undo_action->setEnabled(true);
		node *extra = p.m_model->add_folder(nullptr, "added after the snapshot");
		check(extra, "a folder added after the snapshot");
		spin(60);

		// **Through the menu action, which is how a person undoes.** The
		// action is what the shortcut and the View menu both fire, so this
		// exercises the wiring as well as the function.
		check(p.m_undo_action && p.m_undo_action->isEnabled(),
		       "Undo is offered after a reorganization");
		p.m_undo_action->trigger();
		spin(150);
		node *b_again = p.m_model->node_by_id(b->id);
		node *a_again = p.m_model->node_by_id(a->id);
		check(b_again && a_again, "the snapshot's folders are back");
		check(a_again && p.m_tree->isExpanded(at(a_again)),
		       "the folder that was open is still open after the undo");
		check(b_again && !p.m_tree->isExpanded(at(b_again)),
		       "and the one that was folded is still folded");
	}

	section("an imported session reveals itself and nothing else");
	{
		main_window p(&factory, &policy, &filter);
		if (p.layout()) p.layout()->setSizeConstraint(QLayout::SetNoConstraint);
		p.setMinimumSize(0, 0);
		p.resize(360, 800);
		p.show();
		spin(150);

		node *mine = p.m_model->add_folder(nullptr, "folded by hand");
		p.m_model->add_tab(mine, "my tab", "https://mine.example/");
		auto at = [&](node *n) {
			return p.m_proxy->mapFromSource(p.m_model->index_for_node(n));
		};
		p.m_tree->expandAll();
		p.m_tree->setExpanded(at(mine), false);
		check(!p.m_tree->isExpanded(at(mine)), "one folder folded");

		QList<session_import::imported_tab> tabs;
		session_import::imported_tab t;
		t.title = "from firefox";
		t.url   = "https://ff.example/";
		tabs << t;
		// `from_poll = false` is the menu click, which is the path that used
		// to expand everything; the poll path already left the tree alone.
		p.show_mirror_tabs("firefox", "Firefox", tabs, /*from_poll=*/false);
		spin(150);

		check(!p.m_tree->isExpanded(at(mine)),
		       "importing a session leaves the folded folder folded");
		// And the mirror itself is visible, which is what the click asked for.
		node *mirror = nullptr;
		for (node *c : p.m_model->root()->children)
			if (c->is_folder() && c->title.startsWith("Firefox"))
				mirror = c;
		check(mirror, "the mirror folder is there");
		check(mirror && p.m_tree->isExpanded(at(mirror)),
		       "and it is open, so the imported tabs show");
	}

	section("a middle-click opens a tab and does not take you to it");
	{
		// **The engine already said so and nothing was reading it.** Chromium
		// reports four destinations for a window request, and a middle-click
		// or Ctrl+click is `InNewBackgroundTab` -- the one that means "give me
		// a tab and leave me where I am". The shell read only
		// `isUserInitiated`, so that request arrived identical to a
		// foreground one and went to `open_node`, which shows what it opens:
		// the standard gesture for a background tab did the one thing it is
		// chosen to avoid.
		const bool was_on = settings_store::preload_background_tabs();
		settings_store::set_preload_background_tabs(true);
		qputenv("HYDRA_MAX_LIVE_VIEWS", "4");

		main_window p(&factory, &policy, &filter);
		if (p.layout()) p.layout()->setSizeConstraint(QLayout::SetNoConstraint);
		p.setMinimumSize(0, 0);
		p.resize(360, 800);
		p.show();
		spin(150);

		node *reading = p.m_model->add_tab(nullptr, "reading",
		                                    "https://read.example/");
		auto open = [&](node *n) {
			const QModelIndex idx =
			  p.m_proxy->mapFromSource(p.m_model->index_for_node(n));
			emit p.m_tree->activated(idx);
			spin(120);
		};
		open(reading);
		fake_view *from = live_view(p, reading);
		check(from, "a page to middle-click a link on");
		// Counted and searched recursively, because `open_new_window` files
		// the new row UNDER the tab that asked -- the relationship the tree
		// exists to show. A search of the root's children would have missed
		// it and reported the tab as never made.
		std::function<int(node *)> count_all = [&](node *n) -> int {
			int c = 0;
			for (node *k : n->children)
				c += 1 + count_all(k);
			return c;
		};
		std::function<node *(node *, const QString &)> find_url =
		  [&](node *n, const QString &u) -> node * {
			for (node *k : n->children) {
				if (k->url == u)
					return k;
				if (node *deeper = find_url(k, u))
					return deeper;
			}
			return nullptr;
		};
		const int before = count_all(p.m_model->root());

		// The background request. `adopt` must come back null: the request is
		// declined rather than adopted, which leaves `window.opener` null --
		// right here, because a middle-clicked link has nothing to say to the
		// page it came from, and an opener is given as narrowly as possible.
		web_view_backend *adopt =
		  from ? from->asked_new_window(QUrl("https://bg.example/page"),
		                                 /*user_initiated=*/true,
		                                 /*background=*/true)
		        : nullptr;
		spin(150);
		check(adopt == nullptr,
		       "the request is declined, so no opener is wired");
		check(count_all(p.m_model->root()) == before + 1,
		       QString("and a tab is made for it (%1 new)")
		           .arg(count_all(p.m_model->root()) - before));

		// **The assertion the bug was about**: the page in front is still the
		// one being read.
		check(p.m_stack && from &&
		          p.m_stack->currentWidget() == from->widget(),
		       "while the page in front is still the one you were reading");

		// And it is loaded, not merely filed -- the other half of the
		// complaint that started this.
		node *made = find_url(p.m_model->root(), "https://bg.example/page");
		check(made, "the new row carries the url");
		check(made && made->parent == reading,
		       "filed under the tab that asked, as a sub-tab");
		fake_view *bg = made ? live_view(p, made) : nullptr;
		check(bg, "with a view of its own, loading already");
		check(bg && bg->url().toString() == "https://bg.example/page",
		       QString("pointed at the link that was clicked (%1)")
		           .arg(bg ? bg->url().toString() : QStringLiteral("none")));

		// **The control: a FOREGROUND request still comes to the front.** An
		// over-broad fix would send every user-initiated window to the
		// background, and every other assertion here would still pass.
		web_view_backend *adopt_fg =
		  from ? from->asked_new_window(QUrl("https://fg.example/page"),
		                                 /*user_initiated=*/true,
		                                 /*background=*/false)
		        : nullptr;
		spin(150);
		check(adopt_fg != nullptr,
		       "a foreground request is adopted, as it was before");
		check(p.m_stack && from &&
		          p.m_stack->currentWidget() != from->widget(),
		       "and it does take the screen");

		settings_store::set_preload_background_tabs(was_on);
		qunsetenv("HYDRA_MAX_LIVE_VIEWS");
	}

	section("a failed download says why, when the engine said why");
	{
		// **The next step of the argument this feature already made.** The
		// handler exists because "an unaccepted download is cancelled by Qt
		// without a word, so every one of these used to look like a click
		// that did nothing" -- and reporting failure without the reason
		// leaves somebody with nothing to act on. A full disk, a directory
		// that refuses the write and a timeout want three different
		// responses, and Qt reports which it was in
		// `interruptReasonString()`, which nothing was reading.
		main_window p(&factory, &policy, &filter);
		if (p.layout()) p.layout()->setSizeConstraint(QLayout::SetNoConstraint);
		p.setMinimumSize(0, 0);
		p.resize(360, 800);
		p.show();
		spin(150);

		const QUrl from("https://files.example/manual.pdf");
		const QString to = "/tmp/hydra-test/manual.pdf";

		factory.note_download(from, to, /*finished=*/false, /*ok=*/false, {});
		check(p.m_status->currentMessage().contains("Downloading manual.pdf"),
		       QString("a transfer that starts is announced (%1)")
		           .arg(p.m_status->currentMessage()));

		factory.note_download(from, to, /*finished=*/true, /*ok=*/false,
		                       "Insufficient space on the target drive");
		const QString failed = p.m_status->currentMessage();
		check(failed.contains("manual.pdf") && failed.contains("failed"),
		       QString("a failure names the file (%1)").arg(failed));
		check(failed.contains("Insufficient space"),
		       QString("and says why, which is the part that was missing (%1)")
		           .arg(failed));

		// **A backend that cannot say why must not produce a dangling
		// colon.** Empty is how a backend says it cannot, so the sentence
		// keeps its old shape rather than growing punctuation with nothing
		// after it.
		factory.note_download(from, to, /*finished=*/true, /*ok=*/false, {});
		const QString bare = p.m_status->currentMessage();
		check(bare.contains("failed") && !bare.contains("failed:"),
		       QString("with no reason, the sentence is unchanged (%1)")
		           .arg(bare));

		// And the success path is untouched, which an over-eager change to
		// the message would break without any failure case noticing.
		factory.note_download(from, to, /*finished=*/true, /*ok=*/true, {});
		check(p.m_status->currentMessage().startsWith("Saved manual.pdf"),
		       QString("a success still reads as before (%1)")
		           .arg(p.m_status->currentMessage()));

		// **A .torrent the engine saved is a torrent to start** (sec 11.4):
		// the file it fetched with the page's session becomes a torrent job,
		// rather than a "Saved" line and a file nobody opens.
		if (torrent_download_source::available()) {
			// Consent given first, as a person answering the BitTorrent box
			// does: unasked, the box would wait for a click this suite cannot
			// make -- it hung here until the watchdog ended it.
			p.m_downloads->set_consent("torrent", true);
			factory.note_download(QUrl("https://t.example/download.php?id=1"),
			                      "/tmp/hydra-test/ubuntu.iso.torrent",
			                      /*finished=*/true, /*ok=*/true, {});
			spin(80);
			bool torrent_job = false;
			for (const download_job &j : p.m_downloads->jobs())
				torrent_job = torrent_job || (j.source_id == "torrent" &&
				  j.url == QUrl::fromLocalFile("/tmp/hydra-test/ubuntu.iso.torrent"));
			check(torrent_job, "a .torrent the engine saved is started as a torrent");
		}
	}

	section("a blob the engine refuses falls back to the row's address");
	{
		// **`restore_state` is declared `bool` and the caller discarded it.**
		// So a blob the engine would not take left the view blank, the row's
		// url never loaded, and the blob deleted a line later -- the tab was
		// simply empty and nothing said why.
		//
		// **The reachable case is a Qt upgrade**, not an exotic corruption:
		// WebEngine's serialisation is versioned, so a blob written by one
		// version is not promised to the next. That would have blanked every
		// suspended tab at once, each one discarding its own address.
		QTemporaryDir dir;
		check(dir.isValid(), "a scratch profile");
		const QString tree = QDir(dir.path()).filePath("tree.txt");
		{
			// **A real row, in the outline's own format.** A file with only a
			// comment in it is not a tree this reads, and `load_tree`
			// refusing it is correct -- the first version of this fixture
			// wrote one and the window then had no state store, which is a
			// test failing on its own setup rather than on the code. The
			// format is `shell_fixture`'s, which is where it was read from.
			QFile f(tree);
			check(f.open(QIODevice::WriteOnly | QIODevice::Truncate),
			       "a tree file to give the window a state store");
			f.write("- [seed] unopened | Seed | https://seed.example/\n");
		}

		main_window p(&factory, &policy, &filter);
		if (p.layout()) p.layout()->setSizeConstraint(QLayout::SetNoConstraint);
		p.setMinimumSize(0, 0);
		p.resize(360, 800);
		check(p.load_tree(tree), "a window with somewhere to keep blobs");
		p.show();
		spin(120);

		auto open = [&](node *n) {
			const QModelIndex idx =
			  p.m_proxy->mapFromSource(p.m_model->index_for_node(n));
			emit p.m_tree->activated(idx);
			spin(150);
		};

		// A suspended tab with a blob on disk that the backend will refuse.
		node *refused = p.m_model->add_tab(nullptr, "refused",
		                                    "https://kept.example/page");
		refused->type = node_type::suspended_tab;
		check(p.m_state && p.m_state->save(refused->id, QByteArray("not-a-blob")),
		       "with a blob saved for it");
		check(p.m_state->has_state(refused->id), "which the store reports");

		open(refused);
		fake_view *v = live_view(p, refused);
		check(v, "opening it builds a view");
		check(v && v->restored_with == QByteArray("not-a-blob"),
		       "the blob is offered to the backend");
		// **The assertion the bug was about.**
		check(v && v->url().toString() == "https://kept.example/page",
		       QString("and when it is refused, the row's address is loaded "
		                "instead (%1)")
		           .arg(v ? v->url().toString() : QStringLiteral("none")));
		check(!p.m_state->has_state(refused->id),
		       "the unusable blob is not left behind");

		// **The control.** A backend that CAN restore must not also load the
		// url -- that would fetch the page a restored history was supposed to
		// avoid, and every assertion above would still pass.
		node *taken = p.m_model->add_tab(nullptr, "taken",
		                                  "https://other.example/page");
		taken->type = node_type::suspended_tab;
		check(p.m_state->save(taken->id, QByteArray("good-blob")),
		       "a second tab with a blob");
		// The next view the factory hands out is the one this tab gets, so
		// the answer has to be armed before it is built -- which is why this
		// is a factory-wide switch rather than a view's.
		factory.restore_ok = true;
		open(taken);
		fake_view *tv = live_view(p, taken);
		factory.restore_ok = false;
		check(tv && tv->restored_with == QByteArray("good-blob"),
		       "is offered its own blob");
		check(tv && tv->url().isEmpty(),
		       QString("and a restore that worked loads nothing (%1)")
		           .arg(tv ? tv->url().toString() : QStringLiteral("none")));
	}

	section("New Tab Here reveals its row and leaves other folders shut");
	{
		// **Reported twice from use**: "when adding a new tab it expands the
		// folders". The tree's context menu called `expandAll()` after
		// inserting, so one new row unfolded everything somebody had closed.
		//
		// **This is the first test to reach that code at all**, which is why
		// the earlier sweep missed it. Both bodies sat after `menu.exec()` in
		// `show_menu` -- a modal call -- so a reader could see the
		// `expandAll()` and nothing could execute it. They are
		// `add_tab_here` and `add_folder_here` now, for that reason.
		main_window m(&factory, &policy, &filter);
		m.show();
		spin(200);
		node *fa = m.m_model->add_folder(nullptr, "Folder A");
		node *fb = m.m_model->add_folder(nullptr, "Folder B");
		node *in_a = m.m_model->add_tab(fa, "in A", "https://a.example/");
		m.m_model->add_tab(fb, "in B", "https://b.example/");

		auto open_in_view = [&](node *n) {
			const QModelIndex idx =
			  m.m_proxy->mapFromSource(m.m_model->index_for_node(n));
			return idx.isValid() && m.m_tree->isExpanded(idx);
		};

		// The window expands everything at construction, which is right for
		// somebody who has arranged nothing -- so the folded state this is
		// about has to be set up deliberately.
		m.m_tree->collapseAll();
		check(!open_in_view(fa) && !open_in_view(fb),
		       "both folders start closed");

		node *made = m.m_tree->add_tab_here(in_a);
		check(made != nullptr, "New Tab Here adds a tab beside the clicked row");

		// **The control.** Without it, "B stayed shut" passes for a function
		// that expands nothing at all -- including one that fails to reveal
		// the row it just made, which is the other way to get this wrong.
		check(open_in_view(fa),
		       "the folder it went into is opened, so the new row is visible");
		check(!open_in_view(fb),
		       "and a folder the gesture had nothing to do with is still shut");
	}

	section("a finished download outlives the window that downloaded it");
	{
		// **Nobody has ever tested this half.** `test_settings` proves
		// `download_manager`'s save against its own load, and the shell's
		// wiring -- read the file at construction, then hand the path over so
		// the manager writes by itself -- has no test at all. The symptom
		// reported from use is that history does not survive a restart, and
		// it survives every test of the codec, so this is where to look.
		//
		// XDG_DATA_HOME for the reason the zoom section above gives: the
		// window builds the path from AppDataLocation in its constructor, so
		// assigning anything afterwards would skip the code under test.
		QTemporaryDir dhome;
		check(dhome.isValid(), "a scratch XDG_DATA_HOME for the history");
		const QByteArray xdg_was = qgetenv("XDG_DATA_HOME");
		qputenv("XDG_DATA_HOME", dhome.path().toUtf8());
		const QString adir =
		  QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
		QDir().mkpath(adir);
		const QString hpath = QDir(adir).filePath("download-history.json");
		QFile::remove(hpath);

		{
			main_window w1(&factory, &policy, &filter);
			spin(120);
			auto *fs = new fake_download_source;
			w1.m_downloads->add_source(fs);
			QString err;
			const int id =
			  w1.m_downloads->enqueue(QUrl("http://x/e2e.bin"), "n", &err);
			check(id > 0, QString("a job is queued in the real window (%1)")
			                   .arg(err.isEmpty() ? QStringLiteral("ok") : err));
			fs->finish(id, true);
			spin(120);
			check(w1.m_downloads->jobs().size() == 1 &&
			         w1.m_downloads->jobs().first().terminal(),
			       "and it finishes");
			check(QFile::exists(hpath),
			       QString("the window's own manager wrote %1")
			           .arg(QFileInfo(hpath).fileName()));
		}
		{
			main_window w2(&factory, &policy, &filter);
			spin(120);
			check(w2.m_downloads->jobs().size() == 1,
			       QString("and the next window starts with it (%1 row(s))")
			           .arg(w2.m_downloads->jobs().size()));
			check(w2.m_downloads->jobs().size() == 1 &&
			         w2.m_downloads->jobs().first().url ==
			             QUrl("http://x/e2e.bin"),
			       "with the url it had");
		}

		if (xdg_was.isEmpty())
			qunsetenv("XDG_DATA_HOME");
		else
			qputenv("XDG_DATA_HOME", xdg_was);
	}

	section("a page download is a job, and outlives the window");
	{
		// **The gap this closes, reported from use as history disappearing.**
		// The engine keeps the transfer -- a `blob:` has no url to refetch and
		// a cookie-bound one gets a login page -- so the shell used to show a
		// status line and nothing else: no row in the downloads window and no
		// history, because there was never a job. Architecture doc sec 11.2
		// asks for one manager fed by two sources, and this is the one that
		// was missing.
		QTemporaryDir ehome;
		check(ehome.isValid(), "a scratch XDG_DATA_HOME for the page download");
		const QByteArray xdg_was = qgetenv("XDG_DATA_HOME");
		qputenv("XDG_DATA_HOME", ehome.path().toUtf8());
		const QString adir =
		  QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
		QDir().mkpath(adir);
		const QString hpath = QDir(adir).filePath("download-history.json");
		QFile::remove(hpath);

		{
			main_window w1(&factory, &policy, &filter);
			spin(120);
			check(w1.m_downloads->jobs().isEmpty(),
			       "no jobs before the engine says anything");

			web_view_factory::engine_download d;
			d.id       = 7;
			d.url      = QUrl("http://x/page.bin");
			d.path     = QDir(ehome.path()).filePath("page.bin");
			d.received = 0;
			d.total    = 100;
			factory.note_download(d);          // the engine has begun
			spin(80);
			check(w1.m_downloads->jobs().size() == 1,
			       QString("the engine's download is a job (%1)")
			           .arg(w1.m_downloads->jobs().size()));
			check(w1.m_downloads->jobs().size() == 1 &&
			         !w1.m_downloads->jobs().first().terminal(),
			       "and it is not finished yet, so the window can show it");
			// **Written while it is still running** (holder, 2026-12-15: a
			// hang lost the downloads list, which held finished ones only).
			{
				QFile f(hpath);
				const QByteArray text = f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
				check(text.contains("page.bin") && text.contains("\"waiting\""),
				      "it is written while still running, as waiting");
			}

			d.received = 100;
			d.finished = true;
			d.ok       = true;
			factory.note_download(d);          // and has finished
			spin(80);
			check(w1.m_downloads->jobs().size() == 1 &&
			         w1.m_downloads->jobs().first().status ==
			             download_state::done,
			       "the engine's finish retires the job as done");
			{
				QFile f(hpath);
				const QByteArray text = f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
				check(text.contains("\"done\"") && !text.contains("\"waiting\""),
				      "and its finish is written as done");
			}
		}
		{
			main_window w2(&factory, &policy, &filter);
			spin(120);
			check(w2.m_downloads->jobs().size() == 1 &&
			         w2.m_downloads->jobs().first().url ==
			             QUrl("http://x/page.bin"),
			       "and the next window opens with it in the list");
		}

		// **Cancel, which was a guard added without being seen to fail.**
		// The downloads window offers Cancel on every row, and for an engine
		// job it has to travel job id -> engine id -> the request. Nothing
		// exercised that, so a wrong mapping would have been a button that
		// silently did nothing -- and the engine would have kept downloading
		// while the row said cancelled.
		{
			factory.cancelled.clear();
			main_window w3(&factory, &policy, &filter);
			spin(120);
			web_view_download_cancel_case(w3, factory, ehome.path());
		}

		if (xdg_was.isEmpty())
			qunsetenv("XDG_DATA_HOME");
		else
			qputenv("XDG_DATA_HOME", xdg_was);
	}


	// == A typed domain goes over https, and over http only if that fails ==
	//
	// `typed_url` sends `example.org` to https first; a site with nothing
	// there fails the load, and the window tries http once and says so. Driven
	// through the bar as typed, against the fake engine.
	{
		std::printf("\n== a typed domain is tried over https first ==\n");
		fake_factory factory;
		policy_engine policy;
		request_filter filter(&policy);
		main_window w(&factory, &policy, &filter);
		node *tab = w.open_child_tab(w.m_model->root(), QUrl("https://start.example/"));
		emit w.m_tree->activated(w.m_proxy->mapFromSource(w.m_model->index_for_node(tab)));
		auto *v = tab ? static_cast<fake_view *>(w.m_views_by_id.value(tab->id, nullptr)) : nullptr;
		check(v != nullptr, "a tab to type into");
		if (v) {
			w.m_address->setText("plain.example");
			emit w.m_address->returnPressed();
			check(v->url() == QUrl("https://plain.example"),
			      QString("the typed domain goes to https (%1)").arg(v->url().toString()));
			v->finished_loading(false);
			check(v->url() == QUrl("http://plain.example"),
			      QString("a failed https load is tried over http (%1)").arg(v->url().toString()));
			check(w.m_status->currentMessage().contains("did not answer over HTTPS"),
			      QString("and the status line says so (%1)").arg(w.m_status->currentMessage()));
			v->finished_loading(false);
			check(v->url() == QUrl("http://plain.example"),
			      "only once: an http failure is not retried again");

			w.m_address->setText("secure.example");
			emit w.m_address->returnPressed();
			v->finished_loading(true);
			check(v->url() == QUrl("https://secure.example"),
			      QString("a site that answers over https stays there (%1)").arg(v->url().toString()));

			w.m_address->setText("http://asked.example");
			emit w.m_address->returnPressed();
			check(v->url() == QUrl("http://asked.example"),
			      "and an address typed with http:// is left as asked");
		}
	}

	// == Back walks up the tree before it leaves ==
	//
	// Architecture sec 19.4: web history, then the drawer, then up the tree,
	// never straight out. A child tab with no history left goes back to the
	// tab it was opened from; only a top-level tab with none lets Android have
	// the key. And the address editor, a panel rather than a dialog, closes
	// first.
	{
		std::printf("\n== Back walks up the tree before it leaves ==\n");
		fake_factory factory;
		policy_engine policy;
		request_filter filter(&policy);
		main_window w(&factory, &policy, &filter);
		node *parent = w.open_child_tab(w.m_model->root(), QUrl("https://parent.test/"));
		node *child = parent ? w.open_child_tab(parent, QUrl("https://child.test/")) : nullptr;
		check(parent && child && child->parent == parent, "a tab opened under another");
		if (parent && child) {
			auto showing = [&](node *n) {
				web_view_backend *v = w.m_views_by_id.value(n->id, nullptr);
				return v && w.m_stack->currentWidget() == v->widget();
			};
			emit w.m_tree->activated(w.m_proxy->mapFromSource(w.m_model->index_for_node(child)));
			auto *cv = static_cast<fake_view *>(w.m_views_by_id.value(child->id, nullptr));
			check(cv && showing(child), "the child is in front, opened from the tree");
			if (cv) {
				cv->history = true;
				// A window that stays open beside the page is over it on a
				// phone, and Back closes it before anything else moves.
				QMetaObject::invokeMethod(&w, "open_downloads");
				spin(50);
				check(w.m_downloads_ui && w.m_downloads_ui->isVisible(),
				      "the Downloads window is up, and not modal");
				check(w.handle_back() && !w.m_downloads_ui->isVisible(),
				      "Back closes it");
				check(w.handle_back() && showing(child),
				      "with history, Back stays in the tab (it goes back in it)");
				cv->history = false;
				check(w.handle_back() && showing(parent),
				      "with none left, Back goes up to the tab it came from");
				auto *pv = static_cast<fake_view *>(w.m_views_by_id.value(parent->id, nullptr));
				if (pv)
					pv->history = false;
				check(pv && !w.handle_back(), "and at a top-level tab with none, Android has it");

				// **A fullscreen video is left first, never the app** -- it
				// was missing from the list, so Back fell through to leaving.
				if (pv) {
					emit pv->fullscreen_requested(true);
					// In this window, never the kiosk stage
					// (#page-fullscreen-in-place).
					const auto full = [&] { return w.m_fs_in_place; };
					check(full(), "a page's fullscreen takes the screen");
					check(w.handle_back() && !full(), "and Back leaves it, keeping the app");
				}
			}
		}
	}

	// == the subscription reload is deferred, and debounced ==
	//
	// The holder reported the settings dialog FREEZING on the Trusted box
	// once the crash there was fixed. The reload it triggers re-reads and
	// re-parses every enabled list and re-injects into every live view, and
	// it ran inside the click -- so the mouse release did not return until
	// all of it had finished.
	//
	// Both halves are asserted, because each fails on its own axis: doing it
	// in the call is the freeze, and dropping it altogether would be a
	// settings page that stops reflecting what was ticked.
	{
		std::printf("\n== the subscription reload is deferred ==\n");
		fake_factory factory;
		policy_engine policy;
		request_filter filter(&policy);
		main_window w(&factory, &policy, &filter);
		w.new_tab();
		check(!factory.views.isEmpty(),
		       QString("a view exists to inject into (%1)")
		           .arg(factory.views.size()));
		if (!factory.views.isEmpty()) {
			int before = 0;
			for (fake_view *v : factory.views)
				before += v->script_removals;

			w.reload_subscriptions_soon();

			int during = 0;
			for (fake_view *v : factory.views)
				during += v->script_removals;
			check(during == before,
			       QString("the call itself injects nothing (%1 -> %2)")
			           .arg(before).arg(during));

			// Past the 250ms debounce, which is the point of the interval:
			// a tick and an untick inside it are one reload.
			QTest::qWait(500);
			int after = 0;
			for (fake_view *v : factory.views)
				after += v->script_removals;
			check(after > before,
			       QString("and the reload still lands afterwards (%1 -> %2)")
			           .arg(before).arg(after));
		}
	}

	section("a clicked web notification brings its site's tab forward");
	{
		// A service worker's `openWindow` goes nowhere in this engine, so the
		// shell takes the person to the site (#web-push): the tab of it seen
		// most recently, or a new one when none is open.
		QTemporaryDir scratch;
		const QString tree = scratch.path() + "/tree.txt";
		{
			QFile t(tree);
			t.open(QIODevice::WriteOnly | QIODevice::Text);
			t.write("- [na] unopened | A | https://a.invalid/x | created=2026-01-01T00:00:00 | seen=2026-01-01T00:00:00\n"
			        "- [nb] unopened | B, older | https://b.invalid/1 | created=2026-01-01T00:00:00 | seen=2026-01-02T00:00:00\n"
			        "- [nc] unopened | B, newer | https://b.invalid/2 | created=2026-01-01T00:00:00 | seen=2026-02-01T00:00:00\n");
		}
		main_window w(&factory, &policy, &filter);
		const auto shown_id = [&w] {
			for (auto i = w.m_views_by_id.cbegin(); i != w.m_views_by_id.cend(); ++i)
				if (i.value()->widget() == w.m_stack->currentWidget())
					return i.key();
			return QString();
		};
		check(w.load_tree(tree), "a tree with two tabs of one site and one of another");
		w.resize(900, 600);
		w.show();
		spin(300);
		w.notification_clicked(QUrl("https://b.invalid"));
		spin(300);
		const QString shown = shown_id();
		check(shown == "nc", QString("the site's tab seen most recently is shown (%1)").arg(shown));
		const int before = int(w.m_views_by_id.size());
		w.notification_clicked(QUrl("https://c.invalid"));
		spin(300);
		const node *opened = w.m_model->node_by_id(shown_id());
		check(opened && QUrl(opened->url).host() == "c.invalid" && w.m_views_by_id.size() > before,
		      QString("a site with no tab gets a new one (%1)").arg(opened ? opened->url : QString("none")));
	}

	// The holder's log, 2026-12-15: "ai: no provider (setting: local only): "
	// with no reason, at every Find Media -- the routine model was asked for
	// before anything had made the providers (since the AI component, 766a96a).
	section("the media lookup's routine model is asked of providers that exist");
	{
		main_window w(&factory, &policy, &filter);
		check(w.m_ai == nullptr, "a fresh window makes no providers");
		QString why;
		ai_provider *ai = w.routine_ai(&w, &why);
		check(w.m_ai != nullptr && (ai != nullptr || (!why.isEmpty() && !why.contains("were made"))),
		      QString("the first routine ask makes them, and a refusal says why (%1)").arg(why));
		if (ai && !ai_is_shared(w.m_ai, ai))
			delete ai;
	}

	// The holder, 2026-12-16: "yt-dlp now gets blocked from youtube, how to
	// avoid this? cookies from logged in?" (project.md, #youtube-bot-check).
	section("YouTube's bot check: the login is offered, and used only when said");
	{
		QTemporaryDir fake;
		QDir().mkpath(fake.filePath("yt_dlp"));
		const auto put = [&fake](const char *name, const QByteArray &text) {
			QFile f(fake.filePath(QLatin1String(name)));
			if (f.open(QIODevice::WriteOnly))
				f.write(text);
		};
		// Refuses everybody, and keeps a letter for each: g(uest), l(ogin).
		put("yt_dlp/__init__.py", "");
		put("yt_dlp/__main__.py",
		    "import sys, os\n"
		    "here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))\n"
		    "open(os.path.join(here, 'runs'), 'a').write('l' if '--cookies' in sys.argv else 'g')\n"
		    "sys.stderr.write('ERROR: [youtube] abc: Sign in to confirm you are not a bot.')\n"
		    "sys.exit(1)\n");
		const auto runs = [&fake] {
			QFile f(fake.filePath("runs"));
			return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
		};
		const auto settle = [&runs](const QString &want) {
			for (int waited = 0; waited < 15000 && runs() != want; waited += 20)
				QTest::qWait(20);
			QTest::qWait(700);   // what should not follow would have by then
			return runs();
		};
		qputenv("HYDRA_YTDLP", fake.path().toLocal8Bit());
		qputenv("HYDRA_YTDLP_RETRY_MS", "100");
		const bool updates = settings_store::ytdlp_auto_update(), by_itself = settings_store::ytdlp_youtube_login();
		settings_store::set_ytdlp_auto_update(false);   // no network here
		settings_store::set_ytdlp_youtube_login(false);
		check(!settings_store::ytdlp_youtube_login(), "off unless chosen");

		const auto cookie = [](const char *name) {
			QNetworkCookie c(name, "v");
			c.setDomain(".youtube.com");
			c.setPath("/");
			return c;
		};
		const auto in_dialog = [](main_window &w, const char *name) -> QWidget * {
			for (QWidget *top : QApplication::topLevelWidgets())
				if (auto *d = qobject_cast<media_dialog *>(top); d && d->parent() == &w && d->isVisible())
					return d->findChild<QWidget *>(QLatin1String(name));
			return nullptr;
		};
		const auto note = [&in_dialog](main_window &w) {
			auto *l = qobject_cast<QLabel *>(in_dialog(w, "media_lookup_note"));
			return l ? l->text() : QString();
		};
		{
			factory.jar = { cookie("VISITOR_INFO1_LIVE") };   // a guest has cookies too
			main_window w(&factory, &policy, &filter);
			w.show();
			w.open_url(QUrl("https://www.youtube.com/watch?v=guest"));
			QMetaObject::invokeMethod(&w, "open_media");
			const QString ran = settle("gg");
			QWidget *button = in_dialog(w, "media_try_login");
			check(ran == "gg" && button && !button->isVisible() && note(w).contains("Signed in to YouTube"),
			      QString("not signed in: two guests, no button, and how to get one is said (%1; %2)").arg(ran, note(w)));
		}
		QFile::remove(fake.filePath("runs"));
		factory.jar = { cookie("LOGIN_INFO"), cookie("SAPISID") };
		{
			main_window w(&factory, &policy, &filter);
			w.show();
			w.open_url(QUrl("https://www.youtube.com/watch?v=asked"));
			QMetaObject::invokeMethod(&w, "open_media");
			QString ran = settle("gg");
			auto *button = qobject_cast<QPushButton *>(in_dialog(w, "media_try_login"));
			check(ran == "gg" && button && button->isVisible(),
			      QString("signed in: the login is offered and not used (%1)").arg(ran));
			if (button)
				button->click();
			ran = settle("ggl");
			check(ran == "ggl" && button && !button->isVisible() && note(w).contains("refused your login"),
			      QString("pressed, it is used once; refused too, that is said (%1; %2)").arg(ran, note(w)));
		}
		QFile::remove(fake.filePath("runs"));
		settings_store::set_ytdlp_youtube_login(true);
		{
			main_window w(&factory, &policy, &filter);
			w.show();
			w.open_url(QUrl("https://www.youtube.com/watch?v=always"));
			QMetaObject::invokeMethod(&w, "open_media");
			check(settle("ggl") == "ggl", QString("with the setting on, used by itself after two guests, once (%1)").arg(runs()));
		}
		QFile::remove(fake.filePath("runs"));
		{
			main_window w(&factory, &policy, &filter);
			w.show();
			w.open_url(QUrl("https://video.example/watch?v=other"));
			QMetaObject::invokeMethod(&w, "open_media");
			check(settle("gg") == "gg", QString("and never for another site (%1)").arg(runs()));
		}
		// The holder, the same day: "can we try auto-update it when it fails?"
		// (project.md, #ytdlp-update-on-failure). Put in so that "by itself"
		// is the login's setting too, to see which comes first.
		settings_store::set_ytdlp_auto_update(true);
		const auto updater_for = [](main_window &w, bool brings_one, bool may_check) {
			auto *u = new failing_updater(&w);
			u->brings_one = brings_one;
			u->may_check = may_check;
			w.use_ytdlp_updater(u);
			return u;
		};
		// A check of a minute ago, so the day's own does not start: no network.
		QSettings ini(QSettings::IniFormat, QSettings::UserScope, "hydra", "hydra");
		const QVariant checked = ini.value("ytdlp/checked");
		ini.setValue("ytdlp/checked", QDateTime::currentDateTimeUtc().addSecs(-60));
		ini.sync();
		const auto one_lookup = [&](const char *id, bool brings_one, bool may_check, const QString &want, int *asked) {
			QFile::remove(fake.filePath("runs"));
			main_window w(&factory, &policy, &filter);
			failing_updater *u = updater_for(w, brings_one, may_check);
			w.show();
			w.open_url(QUrl(QString("https://www.youtube.com/watch?v=%1").arg(QLatin1String(id))));
			QMetaObject::invokeMethod(&w, "open_media");
			const QString ran = settle(want);
			*asked = u->asked;
			return ran;
		};
		int asked = 0;
		QString ran = one_lookup("newer", true, true, "ggggl", &asked);
		check(ran == "ggggl" && asked == 1,
		      QString("a newer yt-dlp is tried on the same page, before the login and once (%1, %2 check)").arg(ran).arg(asked));
		ran = one_lookup("latest", false, true, "ggl", &asked);
		check(ran == "ggl" && asked == 1, QString("with none newer, the failure goes on as it was (%1)").arg(ran));
		ran = one_lookup("lately", true, false, "ggl", &asked);
		check(ran == "ggl" && asked == 1, QString("checked lately, the same (%1)").arg(ran));
		settings_store::set_ytdlp_auto_update(false);
		ran = one_lookup("off", true, true, "ggl", &asked);
		check(ran == "ggl" && asked == 0, QString("and not at all with updates off (%1, %2 checks)").arg(ran).arg(asked));
		checked.isValid() ? ini.setValue("ytdlp/checked", checked) : ini.remove("ytdlp/checked");
		ini.sync();
		factory.jar.clear();
		settings_store::set_ytdlp_youtube_login(by_itself);
		settings_store::set_ytdlp_auto_update(updates);
		qunsetenv("HYDRA_YTDLP");
		qunsetenv("HYDRA_YTDLP_RETRY_MS");
	}

	// The design's "same completion notification" (sec 11.4; #download-notice).
	section("a download that ends while nobody is looking is said by the desktop");
	{
		main_window w(&factory, &policy, &filter);
		w.hide();
		QStringList told;
		const auto run = [&](qint64 took_ms, bool ok, bool cancel = false) {
			const int id = w.m_downloads->adopt(w.m_engine_src, QUrl("https://a.example/some-file.iso"), QString(), QUrl());
			w.m_followed_jobs[id].since -= took_ms;
			if (cancel)
				w.m_downloads->cancel(id);
			emit w.m_engine_src->finished(id, ok, ok ? QString() : QString("disk full"));
			QTest::qWait(50);
			if (w.m_download_notifier && told.isEmpty())
				QObject::connect(w.m_download_notifier, &qtkit_desktop_notifier::asked, &w,
				                 [&told](const QString &, const QString &summary, const QStringList &) { told << summary; });
		};
		check(QApplication::activeWindow() == nullptr, "(no window is in front)");
		run(60000, true);
		check(w.m_download_notifier != nullptr, "a long one that ended is said");
		run(60000, true);
		run(60000, false);
		check(told == QStringList({ "Download finished", "Download failed" }), "each by how it ended: " + told.join(", "));
		run(100, true);
		run(60000, false, true);
		check(told.size() == 2, "a short one is not, nor one the person cancelled");
		w.show();
		w.activateWindow();
		QTest::qWait(100);
		if (QApplication::activeWindow()) {
			run(60000, true);
			check(told.size() == 2, "nor one ending in front of them");
		}
		emit w.m_download_notifier->acted("1", "default");
		QTest::qWait(50);
		check(w.m_downloads_ui && w.m_downloads_ui->isVisible(), "a click on it shows the downloads");
	}

	// The default action of the design (sec 11.3), a key for it (#watch-key).
	section("Watch in Player: the page's best stream, once its lookup ends");
	{
		QTemporaryDir fake;
		QDir().mkpath(fake.filePath("yt_dlp"));
		const auto put = [&fake](const char *name, const QByteArray &text) {
			QFile f(fake.filePath(QLatin1String(name)));
			if (f.open(QIODevice::WriteOnly))
				f.write(text);
			f.close();
			f.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
		};
		put("yt_dlp/__init__.py", "");
		// A second to answer, and only for a page that has a video.
		put("yt_dlp/__main__.py",
		    "import sys, json, time\n"
		    "time.sleep(1)\n"
		    "if 'none' in sys.argv[-1]:\n"
		    "    sys.stderr.write('ERROR: Unsupported URL: x')\n"
		    "    sys.exit(1)\n"
		    "print(json.dumps({'title': 'T', 'id': 'a', 'webpage_url': sys.argv[-1], 'formats': [\n"
		    "  {'format_id': str(h), 'url': 'https://cdn.example/%d.mp4' % h, 'ext': 'mp4', 'protocol': 'https',\n"
		    "   'height': h, 'width': h, 'vcodec': 'avc1', 'acodec': 'mp4a'} for h in (360, 720)]}))\n");
		put("player", ("#!/bin/sh\necho \"$1\" >> " + fake.filePath("played") + "\n").toUtf8());
		const auto played = [&fake] {
			QFile f(fake.filePath("played"));
			return f.open(QIODevice::ReadOnly) ? int(f.readAll().count('\n')) : 0;
		};
		const auto until = [](int ms, const std::function<bool()> &f) {
			for (int waited = 0; waited < ms && !f(); waited += 20)
				QTest::qWait(20);
			return f();
		};
		qputenv("HYDRA_YTDLP", fake.path().toLocal8Bit());
		const bool updates = settings_store::ytdlp_auto_update();
		settings_store::set_ytdlp_auto_update(false);
		main_window w(&factory, &policy, &filter);
		w.show();
		w.m_players->set_custom_command(fake.filePath("player") + " %U");
		w.m_players->set_selected(player_launcher::custom_id());
		const auto press = [&w] { w.findChild<QAction *>("watch_in_player")->trigger(); };

		w.open_url(QUrl("https://video.example/watch?v=one"));
		press();
		QTest::qWait(300);
		check(played() == 0, "nothing is opened while the lookup runs");
		const bool one = until(15000, [&] { return played() == 1; });
		QTest::qWait(500);
		check(one && played() == 1, QString("then the player is, once (%1)").arg(played()));
		const bool listed = until(60000, [&] {
			const media_lookup *e = w.m_lookups.find(QUrl("https://video.example/watch?v=one"), QDateTime::currentDateTimeUtc());
			return e && e->st == media_lookup::state::done;
		});
		check(listed && played() == 1, "without waiting for a model, whose reading still comes, and plays nothing more");
		press();
		const bool two = until(3000, [&] { return played() == 2; });
		check(two, "asked again with the answer at hand, at once");

		w.open_url(QUrl("https://video.example/watch?v=left"));
		press();
		w.open_url(QUrl("https://elsewhere.example/"));
		QTest::qWait(3000);
		check(played() == 2, QString("somebody who has gone elsewhere gets no player (%1)").arg(played()));

		w.open_url(QUrl("https://nothing.example/none"));
		press();
		QTest::qWait(3000);
		QString said;
		for (QLabel *l : w.m_media_ui->findChildren<QLabel *>())
			said += l->text() + ' ';
		check(played() == 2 && said.contains("Nothing to watch"), "and a page with nothing says so");
		settings_store::set_ytdlp_auto_update(updates);
		qunsetenv("HYDRA_YTDLP");
	}

	// The holder, 2026-12-15: "activate facebook push, I don't know where
	// to do it" -- three places, now one button.
	section("Facebook's push turned on in one step");
	{
		const bool was = settings_store::push_messages();
		settings_store::set_push_messages(false);
		factory.push = false;
		main_window w(&factory, &policy, &filter);
		const int tabs_before = w.m_model->root()->children.size();
		w.turn_on_facebook_push();
		bool opened = false;
		std::function<void(node *)> walk = [&](node *n) {
			if (QUrl(n->url).host() == "www.facebook.com" && n->url.contains("tab=notifications"))
				opened = true;
			for (node *c : n->children)
				walk(c);
		};
		walk(w.m_model->root());
		check(settings_store::push_messages() && factory.push,
		      "the push service is on, and stored as chosen");
		check(policy.setting_for("www.facebook.com", policy::feature::notifications) == policy::setting::allow &&
		          policy.setting_for("www.messenger.com", policy::feature::notifications) == policy::setting::allow,
		      "facebook.com and messenger.com may show notifications");
		check(opened, QString("and Facebook's notification settings are open in a tab (%1 tabs before)")
		                .arg(tabs_before));
		policy.set_setting("www.facebook.com", policy::feature::notifications, policy::setting::unset);
		policy.set_setting("www.messenger.com", policy::feature::notifications, policy::setting::unset);
		settings_store::set_push_messages(was);
		factory.push = false;
	}

	section("push follows its setting, off unless chosen");
	{
		const bool was = settings_store::push_messages();
		settings_store::set_push_messages(false);
		factory.push = true;
		{
			main_window w(&factory, &policy, &filter);
			check(!factory.push, "an untouched setting turns push off");
		}
		settings_store::set_push_messages(true);
		factory.push = false;
		{
			main_window w(&factory, &policy, &filter);
			check(factory.push, "chosen, it is on from the start");
		}
		settings_store::set_push_messages(was);
		factory.push = false;
	}

	// **The end of a nested folder is the folder's** when the pointer says so
	// (`tab_tree_view::drop_gap`). Reported: a tab moved to the end of a
	// deeper level went to the top level. Under the last row of Inner the
	// gap is Inner's, Outer's and the top's at once, and Qt answered from a
	// few pixels of height. Here the distance from the left picks.
	section("following another browser is not ticked when there is nothing to follow");
	{
		// Found on a phone (2026-12-14): with no session file the item said
		// so and stayed ticked, claiming to follow nothing.
		QTemporaryDir empty_home;
		const QByteArray home_was = qgetenv("HOME");
		qputenv("HOME", empty_home.path().toUtf8());
		QStringList ticked;
		for (const char *label : { "Keep &Chromium Tabs in Sync", "Keep &Firefox Tabs in Sync" })
			for (QAction *a : w.findChildren<QAction *>())
				if (a->text() == QLatin1String(label)) {
					a->trigger();
					if (a->isChecked())
						ticked << a->text();
					a->setChecked(false);
				}
		qputenv("HOME", home_was);
		check(empty_home.isValid() && ticked.isEmpty(),
		      QString("neither stays ticked with no session to read (%1)").arg(ticked.join(", ")));
	}

	section("a drop under a nested folder's last row goes where the pointer says");
	{
		tab_tree_model tm;
		node *outer = tm.add_folder(nullptr, "Outer");
		node *inner = tm.add_folder(outer, "Inner");
		tm.add_tab(inner, "b", "https://b.test/");
		node *c = tm.add_tab(inner, "c", "https://c.test/");
		node *d = tm.add_tab(nullptr, "d", "https://d.test/");
		node *e = tm.add_tab(nullptr, "e", "https://e.test/");
		tree_sort_proxy proxy;
		proxy.setSourceModel(&tm);
		tab_tree_view tv;
		tv.setModel(&proxy);
		// As the window has it (main_window's constructor): the title
		// stretches, the history count takes what it needs at the right.
		tv.setHeaderHidden(true);
		tv.header()->setStretchLastSection(false);
		tv.header()->setSectionResizeMode(tab_tree_model::title_column, QHeaderView::Stretch);
		tv.header()->setSectionResizeMode(tab_tree_model::history_column,
		                                  QHeaderView::ResizeToContents);
		tv.resize(300, 400);
		tv.expandAll();
		tv.show();
		spin(60);
		auto at = [&](node *n) { return proxy.mapFromSource(tm.index_for_node(n)); };
		const QRect rc = tv.visualRect(at(c)), rd = tv.visualRect(at(d));
		const int step = tv.indentation();
		// The bottom edge of c, then the top edge of d: the same gap.
		const int ys[2] = { rc.bottom() - 1, rd.top() + 1 };
		struct want { int x; node *parent; const char *says; };
		const want wants[3] = {
			{ rc.left() + 4,            inner,     "Inner" },
			{ rc.left() - step + 4,     outer,     "Outer" },
			{ rc.left() - 2 * step + 4, nullptr,   "the top" },
		};
		for (int y : ys) {
			for (const want &w : wants) {
				QModelIndex parent;
				int row = -1;
				QRect line;
				const bool gap = tv.drop_gap(QPoint(w.x, y), &parent, &row, &line);
				node *got = parent.isValid()
				              ? tm.node_for_index(proxy.mapToSource(parent)) : tm.root();
				node *expect = w.parent ? w.parent : tm.root();
				check(gap && got == expect,
				      QString("at x %1, y %2 the gap is %3's (%4)").arg(w.x).arg(y)
				        .arg(w.says, got ? got->title : QStringLiteral("none")));
			}
		}
		// **Left of every row**, in the indent, and over the history column
		// at the right, which has rows of its own.
		{
			QModelIndex parent;
			int row = -1;
			check(tv.drop_gap(QPoint(2, rc.bottom() - 1), &parent, &row, nullptr) &&
			        !parent.isValid() && row == 1,
			      QString("at the far left of the gap it is the top's, before d (row %1)")
			        .arg(row));
			check(tv.drop_gap(QPoint(tv.viewport()->width() - 2, rc.bottom() - 1),
			                  &parent, &row, nullptr) &&
			        tm.node_for_index(proxy.mapToSource(parent)) == inner,
			      "and at the far right, over the history column, Inner's");
		}
		// Unambiguous gaps are left to Qt: between b and c, one level only.
		check(!tv.drop_gap(QPoint(rc.left() - 2 * step + 4, rc.top() + 1),
		                   nullptr, nullptr, nullptr),
		      "a gap at one level only is Qt's to answer");
		// **And the drop itself goes there**, through the events a drag sends.
		auto drop_at = [&](node *moving, const QPoint &p) {
			QMimeData *md = tm.mimeData({ tm.index_for_node(moving) });
			QDragEnterEvent enter(p, Qt::MoveAction, md, Qt::LeftButton, Qt::NoModifier);
			QApplication::sendEvent(tv.viewport(), &enter);
			QDragMoveEvent move(p, Qt::MoveAction, md, Qt::LeftButton, Qt::NoModifier);
			QApplication::sendEvent(tv.viewport(), &move);
			QDropEvent drop(QPointF(p), Qt::MoveAction, md, Qt::LeftButton, Qt::NoModifier);
			drop.setDropAction(Qt::MoveAction);   // a drag of a row is a move
			QApplication::sendEvent(tv.viewport(), &drop);
			delete md;
			spin(20);
		};
		drop_at(e, QPoint(rc.left() + 4, rd.top() + 1));
		check(e->parent == inner && inner->children.last() == e,
		      QString("e dropped indented at the top of d ends Inner (under %1)")
		        .arg(e->parent ? e->parent->title : QStringLiteral("none")));
		tv.expandAll();
		spin(20);
		const QRect rd2 = tv.visualRect(at(d));
		const QRect re2 = tv.visualRect(at(e));
		drop_at(e, QPoint(re2.left() - 2 * step + 4, rd2.top() + 1));
		check(e->parent == tm.root() && tm.root()->children.indexOf(e) == 1,
		      QString("and at the far left goes to the top, before d (row %1)")
		        .arg(tm.root()->children.indexOf(e)));
	}

	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail == 0 ? 0 : 1;
}
