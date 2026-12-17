#pragma once

#include "policy.h"

#include <QIcon>
#include <QObject>
#include <QUrl>
#include <QByteArray>
#include <QList>
#include <QString>

#include <functional>

class QAbstractListModel;

class QWidget;

// Per-page toggles the shell derives from the policy engine and hands down.
// Deliberately plain bools rather than engine settings: a backend applies what
// its engine supports and ignores the rest, which is the honest shape given
// Android's System WebView offers a reduced set (architecture doc sec 19.2).
struct view_settings {
	bool javascript = true;
	bool images     = true;
	bool autoplay   = true;
	bool popups     = false;
	bool scrollbars = true;   // kiosk mode turns these off (architecture doc sec 8)
	bool webrtc_local = false;   // WebRTC may offer local network addresses
	bool fingerprint_noise = true;   // readings of the machine carry noise
	bool local_scripts = false;  // scripts run in documents on this disk
};

// A document on this disk runs no script, unless somebody has said otherwise.
//
// The engine lets a local document read any other local file, and Qt's switch for
// that also refuses its images and stylesheets, which leaves a saved page unusable.
// Measured with it on: a page opened from disk read /etc/hostname, and text from an
// iframe and pixels from a canvas as well. Qt keeps such a page off the network for
// images, fetch and navigation, and not for a WebSocket, which carried what it read
// out with nobody touching anything. So what is taken away is the reader: without a
// script the page still shows its styles and pictures, and nothing can look at
// another file or say what it found.
//
// A directory listing and the PDF viewer are the engine's own pages rather than the
// file's, and are drawn by a script of Chromium's. A url ending in a slash is only
// ever a directory, and a `.pdf` goes to the viewer whatever is in it.
inline bool local_document_runs_no_scripts(const QUrl &url) {
	if (!url.isLocalFile())
		return false;
	const QString path = url.path();
	return !path.endsWith('/') && !path.endsWith(".pdf", Qt::CaseInsensitive);
}

// One rendered page.
//
// This is the seam described in architecture doc sec 19.2: the shell owns nodes,
// policy, and lifecycle, and a backend owns whatever engine actually draws a
// page. Qt WebEngine on desktop, the Android System WebView later -- the shell
// must never learn which, so nothing Qt-WebEngine-shaped may appear here.
class web_view_backend : public QObject {
	Q_OBJECT
public:
	// Answers a permission request, **eventually**. The shell supplies it.
	//
	// It returned `bool` and this comment used to say "synchronously... no UI
	// and no waiting", which was true and was the whole limitation: a bool
	// cannot say "ask the person and I will tell you". So a site set to `ask`
	// could not be honoured by any caller, and a refusal was silent -- the page
	// saw a rejected promise and nobody was told a decision had been made for
	// them.
	//
	// The answer callback may be invoked before this returns, which is what the
	// common case does: a policy that already says allow or block answers
	// immediately and nothing is posted anywhere. Callers must therefore cope
	// with being answered re-entrantly, which is why every call site below
	// captures what it needs by value rather than relying on a scope that may
	// already have gone.
	using permission_answer  = std::function<void(bool granted)>;
	using permission_decider =
	  std::function<void(const QUrl &origin, policy::feature f,
	                      permission_answer answer)>;


	explicit web_view_backend(QObject *parent = nullptr) : QObject(parent) {}

	// The widget to place in the shell's view stack. Owned by the backend.
	virtual QWidget *widget() = 0;

	virtual QUrl url() const = 0;
	virtual void load(const QUrl &url) = 0;
	virtual void back() = 0;
	virtual void forward() = 0;
	virtual void reload() = 0;

	// Reload past the cache -- Ctrl+Shift+R. **Not pure, and it degrades to a
	// plain reload rather than doing nothing**: a backend that cannot bypass
	// its cache still has a reload, and a slightly-less-forceful refresh is a
	// real answer where print() and mute() have none -- so there is no can_X()
	// to grey here, unlike those. Qt WebEngine bypasses the cache; Android's
	// WebView has no bypass action, so it inherits this default and reloads.
	virtual void reload_bypass_cache() { reload(); }

	// Abandon whatever is loading. **Not pure**: a backend that cannot stop a
	// load does nothing, and the shell's Stop button is then a button that
	// does nothing -- which is why the shell only offers one while a load is
	// actually running.
	virtual void stop() {}

	// Leave fullscreen, when the shell is what ended it.
	//
	// **Both directions are needed or the two disagree.** The page asks to go
	// fullscreen and the shell presents it; but the shell can also come back on
	// its own -- Esc, or the presentation closing -- and a page never told that
	// still believes it is fullscreen, so its own control does nothing and the
	// video stays at the size it chose for a screen it no longer has.
	virtual void exit_fullscreen() {}

	// Put the page on paper, running whatever flow the platform provides.
	//
	// **The backend owns the whole flow, dialog included**, which is the one
	// place the shell deliberately does not own the UI. It is not squeamishness
	// about QPrintDialog: Android prints through the system PrintManager, which
	// presents its own chooser and cannot be driven from a QPrinter the shell
	// filled in. A seam that took a configured printer would be Qt's spelling
	// of printing written into every backend that ever implements this, which
	// is exactly what sec 19.2 exists to prevent. So the shell asks for a print
	// and the platform asks the questions.
	//
	// **Not pure, and the shell must ask before offering it.** A backend with
	// no printing does nothing here, so an unconditional menu entry would be a
	// second Stop button that silently fails -- the failure this seam already
	// records once. `can_print()` is what the shell greys the action on.
	virtual void print() {}
	// **Doing something for somebody though nobody is looking at it**: sound is
	// coming from it, or did a moment ago, or it was let use the camera, the
	// microphone or the screen. Not a page to put to sleep to save memory
	// (project.md #tabs-in-use).
	virtual bool in_use() const { return false; }
	virtual bool is_audible() const { return false; }
	// Where `in_use` is for text somebody typed, whether it is still there:
	// sent or deleted since, the page is not in use and `free` is called,
	// later. Otherwise nothing is.
	virtual void recheck_use(std::function<void()> free) { Q_UNUSED(free) }

	// **Whether this page may be closed, the person asked where it says it
	// holds work that is not saved** (its `beforeunload`; project.md
	// #unsent-work). Waits for the page, so anything may have changed when it
	// returns. A page nobody has touched is not asked, as in any browser, and
	// one that does not answer may be closed.
	virtual bool may_close() { return true; }

	// The engine's developer tools for this page, in a window of their own
	// (project.md #developer-tools); to the front if they are open already.
	virtual void inspect() {}
	virtual bool can_inspect() const { return false; }
	virtual bool can_print() const { return false; }

	// Silence this page's audio, per tab.
	//
	// **Not pure, and the shell must ask before offering it**, exactly as
	// print() does. A backend that cannot mute does nothing and reports itself
	// unmuted, so an unconditional menu entry would be a control that lies
	// about a tab's state. Qt WebEngine mutes the page; Android's system
	// WebView exposes no such control, so `android_view` keeps the page's
	// media elements muted by script instead (2026-12-14).
	virtual void set_muted(bool muted) { Q_UNUSED(muted) }
	virtual bool is_muted() const { return false; }
	virtual bool can_mute() const { return false; }

	// Save a copy of this page to disk.
	//
	// **Not pure, and greyed on `can_save_page()`** -- the same shape as
	// print() and for the same reason. Qt WebEngine saves the page as a single
	// MHTML file, which the profile's download handler receives like any other
	// download: it lands in the downloads folder, shows in the list and
	// persists, so there is no chooser here and none of print()'s dialog
	// ownership. Android's WebView is not wired to a page save, so there
	// `can_save_page()` is false and the entry is greyed rather than silent.
	//
	// Android has one since 2026-11-02: the WebView's own web archive, put
	// into the shared Downloads; that backend says where in `page_saved`.
	virtual void save_page() {}
	virtual bool can_save_page() const { return false; }

	// **Show a document this program built**, in place of the page: reader
	// mode's (`reader_page.h`). `base` is the page's own address, so relative
	// links and pictures in the document resolve against it, and the tab's
	// address stays the page's rather than becoming a data url the tree would
	// record. Greyed on `can_show_html()`, which the default denies.
	virtual void show_html(const QString &html, const QUrl &base) {
		Q_UNUSED(html)
		Q_UNUSED(base)
	}
	virtual bool can_show_html() const { return false; }

	virtual void apply_settings(const view_settings &s) = 0;
	// What was last applied, for changing one of them and leaving the site's
	// own choices as they are.
	virtual view_settings applied_settings() const { return {}; }
	virtual void set_permission_decider(permission_decider fn) = 0;

	// Which screen or window a page may capture, chosen by the person.
	//
	// **A second question, after the permission.** The shield answers whether a
	// site may share at all, and that answer can be remembered; this answers
	// what to share *now*, and must not be. A site allowed to present last week
	// has not been allowed to present whatever is open today.
	//
	// The models are the engine's, and both are Core types -- so the dialog the
	// shell puts up is engine-neutral and can be built against fakes, which is
	// how it is measured at phone geometry without a compositor willing to hand
	// out a screen capture.
	//
	// `row < 0` means nothing was chosen, which is what closing the dialog
	// gives. Asynchronous for the same reason the decider is: the answer waits
	// for a person.
	using capture_answer =
	  std::function<void(bool is_screen, int row)>;
	using capture_chooser =
	  std::function<void(const QUrl &origin, QAbstractListModel *screens,
	                      QAbstractListModel *windows, capture_answer answer)>;
	virtual void set_capture_chooser(capture_chooser fn) = 0;

	// What became of a capability request, after the shield had its say.
	//
	// **The shield's answer is not the outcome, and the difference is the whole
	// diagnosis.** `filter_signals` already records what this browser decided,
	// which separates "we refused" from "we allowed"; it cannot separate "we
	// allowed and the operating system refused" from "everyone allowed and the
	// page is still complaining". Those are different faults with different
	// owners, and a report that cannot tell them apart sends somebody looking in
	// the wrong place.
	//
	// A note rather than a return value: it arrives late, possibly after a
	// dialog, and there is nothing to give it back to.
	// What the shield *would* answer for this origin, without asking anybody.
	//
	// A synchronous read of the policy, and deliberately not the decider: the
	// decider may put a dialog on the screen, and this is called while building
	// a page's scripts, where waiting for a person is not an option. It answers
	// the question "what is the standing rule", which is all the caller needs.
	using capability_peek =
	  std::function<policy::setting(const QUrl &origin, policy::feature f)>;
	virtual void set_capability_peek(capability_peek fn) { m_capability_peek = std::move(fn); }

	using capability_note =
	  std::function<void(const QUrl &origin, policy::feature f,
	                      const QString &outcome)>;
	virtual void set_capability_note(capability_note fn) { m_capability_note = std::move(fn); }

protected:
	capability_note m_capability_note;
	capability_peek m_capability_peek;

public:

	// Ask this tab's pages to treat it as a desktop browser, and reload.
	//
	// **Per tab, not per site, because that is what it is for.** A site that
	// refuses phones is opened as a desktop *this time*, by somebody who wants
	// that page; it is not a standing claim about the machine. Every mobile
	// browser draws the line in the same place, and remembering it would turn a
	// deliberate lie into a persistent one.
	//
	// The desktop build answers false and ignores the setter: its user agent
	// already says X11 Linux, so there is nothing to request.
	virtual void set_desktop_site(bool on) { Q_UNUSED(on) }
	virtual bool desktop_site() const { return false; }

	// A site asking for a username and password. **Answered while the callback
	// runs**, which is why this is a decider rather than a signal: Qt hands
	// over an authenticator to fill in, and a request answered later has
	// already been abandoned. Returning false declines, which is what happens
	// today by default -- the difference is that declining becomes a choice
	// somebody made rather than the only thing the browser could do.
	using authenticator = std::function<bool(const QUrl &url, const QString &realm,
	                                          QString *user, QString *password)>;
	virtual void set_authenticator(authenticator fn) { Q_UNUSED(fn) }

	// The *proxy* asking for a username and password, which is a different
	// question from the site asking and must not be asked in the same words.
	//
	// **Separate from `authenticator` on purpose.** The two prompts look
	// identical and the credentials are not interchangeable: one is the
	// password for a site, the other for the network you are reaching it
	// through. A prompt that does not say which is asking invites typing the
	// site's password into the proxy's box, which hands it to a party that was
	// never entitled to it. So the shell gets a different callback, and can
	// therefore say a different thing.
	using proxy_authenticator = std::function<bool(const QString &proxy_host,
	                                                const QString &realm,
	                                                QString *user,
	                                                QString *password)>;
	//
	// **Not wired on Android, and the default discards the callback.** Said
	// here because the absence is otherwise invisible: `android_view` does not
	// override this, so a proxy demanding credentials is answered by nobody
	// and the load fails with no prompt. The WebView's own hook is
	// `onReceivedHttpAuthRequest`, whose `host`/`realm` pair covers the site
	// case that IS wired; telling the two apart is the work, and it is the
	// whole reason this callback is separate from `authenticator` above.
	virtual void set_proxy_authenticator(proxy_authenticator fn) { Q_UNUSED(fn) }

	// One certificate a site is willing to accept, described in plain strings.
	//
	// Strings rather than the engine's certificate type because this header is
	// the line the shell must not see an engine through (sec 19.2): a chooser that
	// took a QSslCertificate would put Qt Networking's spelling of a
	// certificate into every backend that ever implements this.
	struct certificate_offer {
		QString subject;      // who it identifies
		QString issuer;       // who vouches for it
		QString valid_until;  // when that stops being true
		QString serial;
	};

	// Which certificate to send, or **-1 to send none** -- and none is the
	// answer that must be reachable, because sending one identifies you to the
	// site by name. Qt aborts the selection when nothing is connected, so
	// before this existed the answer was always none; the difference is that
	// none becomes a decision rather than the only outcome available.
	//
	// Answered while the callback runs, like the two above: the engine is
	// waiting on the selection object and a choice made later arrives after it
	// has been abandoned.
	using certificate_chooser =
	  std::function<int(const QUrl &url, const QList<certificate_offer> &offered)>;
	//
	// **Not wired on Android either, and it fails closed rather than open.**
	// `android_view` does not override this, so the chooser is discarded and
	// the WebView's `onReceivedClientCertRequest` takes its default, which is
	// to cancel: a site asking for a client certificate is refused rather than
	// asked about. That is the safe direction -- nothing is sent -- but it is
	// the "none was the only outcome available" state the paragraph above says
	// this exists to end, so it is a gap rather than a decision.
	virtual void set_certificate_chooser(certificate_chooser fn) { Q_UNUSED(fn) }

	// Whether this view may go somewhere. **A decider and not a signal**, for
	// the reason the two above are: the engine asks while it is deciding, and
	// an answer that arrives afterwards answers a navigation that has already
	// been committed or dropped.
	//
	// Returning false leaves the view where it is. That is what a locked tab
	// needs (sec 5.5) -- the shell opens a sub-tab for the refused url and the
	// pinned page never moves -- but the seam does not know about locking, and
	// should not: it asks, the shell decides.
	//
	// `user_initiated` separates a click or a typed address from a redirect or
	// a script, because those deserve different answers, exactly as they do for
	// a window request. `in_main_frame` is false for an iframe navigating
	// itself, which is not the page going anywhere.
	//
	// A backend that cannot ask this simply never calls it and navigates as it
	// always did; the default here is no decider at all. Android's WebView has
	// the hook (`shouldOverrideUrlLoading`) and is not wired to it yet.
	using navigation_decider = std::function<bool(const QUrl &url,
	                                               bool in_main_frame,
	                                               bool user_initiated)>;
	virtual void set_navigation_decider(navigation_decider fn) { Q_UNUSED(fn) }

	// Reflow zoom -- the page re-lays out at the new scale. Kiosk mode's
	// reliable scaling path (architecture doc sec 8.1); every engine has this.
	virtual void set_zoom_factor(double factor) = 0;

	// What it is now. **Not pure, and it answers 1.0** for a backend that
	// cannot scale: a caller stepping up from "whatever it is" then starts
	// from the same place it would have anyway, and the shell can report a
	// level without keeping a second copy of it to fall out of step.
	virtual double zoom_factor() const { return 1.0; }

	// Run `source` in every page this view loads, in an isolated world so the
	// page cannot see or tamper with it (architecture doc sec 13.2). Android's
	// System WebView has its own injection mechanism, which is why this sits on
	// the seam instead of appearing as QWebEngineScript in the shell.
	// `subframes` defaults off and that default is the security one: a script
	// that fills credentials or reads a picked element must not run inside a
	// third-party iframe. The consent blocker is the exception, because the
	// thing it acts on is frequently *shipped* as one -- a CMP in an iframe is
	// the normal way vendors deliver them, and a top-frame-only script leaves
	// those banners standing.
	virtual void inject_script(const QString &name, const QString &source,
	                            bool subframes = false) = 0;

	// The same, but in the page's **own** world, and in every frame.
	//
	// Separate from inject_script() rather than a flag on it, because this is a
	// security escalation and should be greppable. An isolated world has its
	// own globals, so a script there cannot see or wrap the page's objects --
	// which is exactly why autofill and the picker live in one, and exactly why
	// a Media Source tap (sec 11.6) cannot. A script injected here is visible and
	// modifiable by the page, so it must hold nothing worth stealing and grant
	// nothing: no bridge, no tokens, no privileged calls. It reports by
	// dispatching DOM events that an isolated-world relay picks up.
	//
	// Frames matter too: on real sites the player is in a third-party iframe,
	// so a tap confined to the top frame would see nothing at all.
	virtual void inject_main_world_script(const QString &name,
	                                       const QString &source) = 0;

	// Expose `object` to injected scripts under `name`. Desktop wires this
	// through QWebChannel; Android would use addJavascriptInterface. Passing
	// nullptr withdraws it.
	virtual void set_script_bridge(QObject *object, const QString &name) = 0;

	// Take an injected script back out, by the name it was given.
	//
	// **Injection had no inverse, and one caller needed one.** Arming a media
	// capture injects a hook carrying the endpoint it should post to; stopping
	// closed the endpoint and left the hook in place, so it went on wrapping
	// `MediaSource` and posting to a closed address on every page that view
	// loaded afterwards, for the life of the view. Arming a second time added
	// a second hook beside the first rather than replacing it, each with a
	// different endpoint -- which is the hazard `refresh_permissions_shim`
	// carries a paragraph about, met by the injector next to it.
	//
	// Not pure: a backend with no notion of removing a script does nothing,
	// and the caller is no worse off than before this existed.
	virtual void remove_script(const QString &name) { Q_UNUSED(name) }

	// **What this view alone refuses to load** (site apps, project.md
	// *Site apps*). A page a site app reads is never shown, so its images,
	// fonts and media are weight with no reader -- on a social site most of
	// what it loads. A bit set of the kinds below; 0 loads everything, as
	// every other view does. The page's own document is never refused.
	// The request filter still runs first and still decides everything
	// else. Not pure: a backend that cannot refuse by kind loads everything,
	// which costs memory and changes nothing a person sees.
	enum diet_kind {
		diet_images = 1,   // pictures and favicons
		diet_fonts  = 2,
		diet_media  = 4,   // audio and video
	};
	virtual void set_resource_diet(int kinds) { Q_UNUSED(kinds) }
	virtual int  resource_diet() const { return 0; }

	// **A page nobody looks at that must still work.** An unshown view's
	// page reports itself hidden, and the engine then throttles its timers
	// and stops its frames -- right for a background tab, wrong for a page
	// a site app reads, which has to go on paging and decrypting. On, the
	// page counts as visible while its widget stays hidden. Not pure: the
	// default leaves the page as the platform has it.
	virtual void set_background_active(bool on) { Q_UNUSED(on) }

	// **Let the engine throw the page away, keeping its address.** A
	// discarded page holds no renderer at all -- for a site app's hidden
	// page the whole of what it costs (project.md, #site-app-memory) -- and
	// comes back by loading its address again when it is made active
	// (set_background_active(true), or set_discarded(false)). Only for a page
	// nobody is looking at: what it had in memory, its scroll and its
	// script state, is gone. Not pure: the default keeps the page.
	virtual void set_discarded(bool on) { Q_UNUSED(on) }
	virtual bool discarded() const { return false; }

	// Run `source` once, now, in the current page's top frame and in an
	// isolated world, and hand back what its last expression evaluated to as
	// text. For a question asked at a moment -- the Annoyed button's "is an ad
	// on screen" -- rather than a script installed for every load.
	//
	// Isolated for the same reason `inject_script` is: the page cannot see the
	// question, so it cannot answer it differently from how it behaves. That
	// also means the script sees the DOM and not the page's globals.
	//
	// Not pure, and the default answers empty at once, which every caller
	// reads as "nothing could be looked at". `done` is called at most once,
	// and not at all if the view is destroyed first -- the engine drops the
	// callback with the page -- so a caller must not hold anything it needs
	// released on the answer arriving.
	virtual void run_probe(const QString &source,
	                       std::function<void(const QString &)> done) {
		Q_UNUSED(source)
		done(QString());
	}

	// The same in the page's own world, top frame only, for the one question
	// the isolated world cannot answer: what the page itself can see. The
	// page could notice being asked, which is why this is only done when a
	// person presses a button. The default answers empty, read as "could
	// not be asked".
	virtual void run_page_probe(const QString &source,
	                            std::function<void(const QString &)> done) {
		Q_UNUSED(source)
		done(QString());
	}

	// **The same question asked in every frame**, each answer with the
	// address of the frame that gave it, the main frame first. An ad is
	// usually served in a frame of its own, from another origin, and a probe
	// asked of the top document sees only that there is a frame -- which was
	// all the Annoyed window could tell the model about it. The default asks
	// the main frame alone, so a backend with no frames to enumerate still
	// answers. `done` is called at most once, and not if the view is gone.
	struct frame_answer {
		QUrl    url;
		bool    main = false;
		QString answer;
	};
	virtual void run_probe_in_frames(const QString &source,
	                                 std::function<void(const QList<frame_answer> &)> done) {
		const QUrl at = url();
		run_probe(source, [done, at](const QString &answer) {
			done({ frame_answer{ at, true, answer } });
		});
	}

	// Session state -- navigation history and whatever else the engine can
	// serialize. Opaque to the shell, which only stores and returns the blob
	// (state_store keys it by node id, architecture doc sec 4.2).
	virtual QByteArray save_state() const = 0;
	virtual bool       restore_state(const QByteArray &blob) = 0;

	// What the page currently calls itself, for a caller that needs it now
	// rather than on the next change. Not pure: a backend with no notion of a
	// title answers with nothing and callers fall back, which is the same thing
	// they do before a page has loaded.
	virtual QString page_title() const { return QString(); }

	// Whether the page's history has anywhere to go. **Not pure, and the
	// default is yes**: a backend that does not track history should keep the
	// buttons it has always had rather than have them switched off on a guess.
	// A backend that does know says so, and the shell greys them accordingly.
	// Find text on the page. **Not pure**: a backend with no search does
	// nothing and reports no matches, which is exactly what the bar then
	// shows. `fresh` says the term changed, so the engine restarts rather than
	// advancing to the next match.
	virtual void find_text(const QString &text, bool forward, bool fresh,
	                        bool case_sensitive) {
		Q_UNUSED(text) Q_UNUSED(forward) Q_UNUSED(fresh)
		Q_UNUSED(case_sensitive)
		emit find_result(0, 0);
	}

	// Something in the shell is covering this view; get out of the way.
	//
	// **A no-op wherever the page is drawn by Qt**, because Qt's own stacking
	// already handles it -- which is why it defaults to nothing rather than
	// being pure virtual. It exists for a backend whose surface is not Qt's.
	//
	// On Android the page is a real `android.webkit.WebView` added to the
	// Activity's view hierarchy, so it composites above everything Qt paints
	// and `raise()` on a Qt widget cannot reach over it. The tab drawer slid
	// out *underneath* the page and was invisible: the widget was where it
	// should be, the right size and `isVisible()`, and none of that mattered.
	// `android_view` already knew the shape of this problem for modal dialogs
	// and hid the native view while one was up; the drawer is the same
	// problem arriving from the shell rather than from a QDialog.
	virtual void set_obscured(bool) {}

	virtual bool can_go_back() const { return true; }
	virtual bool can_go_forward() const { return true; }

signals:
	void url_changed(const QUrl &url);

	// What the page calls itself. The seam had no title at all, so a tab was
	// labelled with whatever the tree file said or somebody typed, for ever --
	// browsing to another page left the old name in place. A backend that has
	// no notion of a title simply never emits this.
	void title_changed(const QString &title);

	// The page's own icon, once the engine has it (project.md #site-icons).
	void icon_changed(const QIcon &icon);
	// Sound has begun to come from the page, or has stopped.
	void audible_changed(bool on);

	// A link in the page, to be opened in a private window: chosen from the
	// page's own menu, which only the desktop's engine has.
	void private_window_requested(const QUrl &url);

	// History moved: something was pushed onto it, or the position within it
	// changed. Separate from `url_changed` because the two do not coincide --
	// going back changes the url *and* what is now reachable, while a fragment
	// jump changes the url and nothing else -- and because a backend can know
	// one without the other.
	void history_changed();

	// How far a page has got, 0 to 100, and whether it arrived. **The seam had
	// no notion of loading at all**, so nothing in the window could say that a
	// slow site was working rather than broken, and a load that failed outright
	// said nothing whatsoever. A backend that cannot report progress simply
	// never emits these, and the shell shows no bar.
	// How many matches the page holds and which one is showing, 1-based. Zero
	// matches and zero active is "nothing found", which the bar says out loud.
	void find_result(int matches, int active);

	void load_progress(int percent);
	void load_finished(bool ok);

	// A TLS certificate was refused, and why. **The refusal is not the news** --
	// rejecting a bad certificate is correct and is what happened before this
	// existed. The news is that it happened at all: unreported, the page simply
	// failed, and "could not be loaded" is indistinguishable from a site being
	// down when the real answer is that its identity could not be established.
	void certificate_rejected(const QUrl &url, const QString &reason);

	// A page asked for a new window: a target="_blank" link, or window.open.
	// **Nothing handled this at all**, and an unhandled request in Qt is not a
	// refusal -- it is a click that silently does nothing, which is the worst
	// outcome of the three available. `user_initiated` separates a click from
	// a script, because those deserve different answers.
	// A page asked to open a window.
	//
	// **`adopt` is an out-parameter and the whole point of this signal.** A
	// receiver that wants the new window to be a real child of the opener sets
	// `*adopt` to the backend that should take it over, synchronously, before
	// the emit returns -- the engine's request object is only valid for the
	// duration of the call. Leaving it null means "I have handled the url
	// myself", which is what a receiver that merely files a bookmark does.
	//
	// The distinction is not cosmetic. Loading the requested url into a fresh
	// page is *not* the same as opening the window: `window.opener` is null in
	// the copy, so the popup has nothing to talk back to. Every OAuth popup
	// works that way -- Google Identity Services posts the credential to the
	// opener and never redirects -- which is why signing in to claude.ai with
	// Google produced a blank tab and no session.
	// **`background` is the engine's own answer, which nothing was reading.**
	// Chromium reports four destinations and a middle-click or Ctrl+click is
	// `InNewBackgroundTab` -- the one request that says "give me a tab and do
	// not take me to it". Without it a middle-click was indistinguishable
	// from a foreground one and yanked the person to the new page, which is
	// the standard gesture for a background tab behaving as its opposite.
	void new_window_requested(const QUrl &url, bool user_initiated,
	                           bool background, web_view_backend **adopt);

	// Something should be saved: a link the page answered with a file rather
	// than a page, or "Save Link" and "Save Image" from Android's long-press
	// menu (`link_menu.h`). `headers` are what the fetch has to send to be the
	// same request -- the WebView's cookie, user agent and referer -- because
	// the download is made again by this program rather than handed over by
	// the engine. The desktop engine hands its downloads over through the
	// profile instead, so only the Android backend emits this.
	// `file_name` is the one the server gave, or empty.
	void download_requested(const QUrl &url, const QMap<QString, QString> &headers,
	                        const QString &file_name);

	// Where the link under the pointer would take you. An empty url means the
	// pointer left one. **This is the browser's oldest security affordance**:
	// the only way to see where a link goes before committing to it, and the
	// only check on link text that says one thing and points at another.
	void link_hovered(const QUrl &url);

	// The engine's render process died. Kiosk mode's watchdog reloads on this
	// so an unattended screen self-heals (architecture doc sec 8.3).
	// The page asked to close its own window -- `window.close()`.
	//
	// **The popup half of the opener work.** A sign-in popup finishes by
	// closing itself; with nothing connected here it stays open, blank or
	// reading "you may close this window", and the person cannot tell whether
	// it worked. Chromium only honours `window.close()` for a window script
	// opened, so obeying it cannot be used to shut a tab somebody opened
	// themselves.
	void close_requested();

	void render_process_gone();

	// **What the page said to its own console.**
	//
	// Added for a player that fails only when embedded: on the watch page it
	// printed "Failed to setup player" and never issued its first API call,
	// while the same player loaded directly issued it immediately. Blocked
	// requests still reach the observers, so the request log said nothing --
	// the call was absent rather than refused, and a request log cannot see
	// why a script stopped before making one. `project.md` records that
	// investigation as unresolved and names console capture as the next step.
	//
	// `level` is an int rather than the engine's enum, which does not cross
	// this seam: 0 info, 1 warning, 2 error, matching the order Qt uses.
	//
	// **Not wired on Android**, where the page is a native View and its
	// console goes to logcat.
	void console_message(int level, const QString &text, int line,
	                      const QString &source);

	// The page asked to fill the screen, or to stop. **Nothing handled this at
	// all**, and an unhandled fullscreen request is not a refusal the page can
	// see: `requestFullscreen()` is rejected by the engine before the shell is
	// consulted, so a site's own fullscreen button did nothing whatsoever and
	// said nothing about why. That is the worst of the three outcomes
	// available, and it is the one this seam already records for window
	// requests.
	//
	// `on` is false when the page is asking to come back, which it does for
	// its own Esc handling and when a video ends.
	void fullscreen_requested(bool on);

	// A print run ended, and whether paper came out of it. Emitted for a
	// cancelled dialog as well as a failed spool, because from the shell's side
	// those are the same event: the page was not printed. It exists so the
	// status bar can say so -- printing is one of the few things a browser does
	// whose outcome is invisible from inside the window.
	void print_finished(bool ok);
	// A save that does not go through the download list -- Android's --
	// says how it went: `where` is the saved copy, empty when nothing was
	// saved.
	void page_saved(const QString &where);
};
