#include "qtwebengine_view.h"

#include "console_log.h"
#include "scheme_rules.h"
#include "unsent_script.h"

#include <algorithm>

#include "fingerprint_noise.h"
#include "permissions_shim.h"
#include "scriptlets.h"

#include <QDataStream>
#include <QIODevice>
#include <QPalette>
#include <QWebEngineView>
#include <QWebEngineContextMenuRequest>
#include <QAction>
#include <QContextMenuEvent>
#include <QMenu>
#include <QWebEnginePage>
#include <QWebEnginePermission>
#include <QAbstractItemModel>
#include <QWebEngineDesktopMediaRequest>
#include <QWebEngineProfile>
#include <QWebEngineFindTextResult>
#include <QWebEngineFullScreenRequest>
#include <QAuthenticator>
#include <QWebEngineCertificateError>
#include <QWebEngineClientCertificateSelection>
#include <QWebEngineFileSystemAccessRequest>
#include <QWebEngineRegisterProtocolHandlerRequest>
#include <QMessageBox>
#include <QMetaEnum>
#include <QPointer>
#include <QWebEngineLoadingInfo>
#include <QPushButton>
#include <QSslCertificate>
#include <QWebEngineHistory>
#include <QWebEngineNewWindowRequest>
#include <QWebEngineSettings>
#include <QWebEngineScript>
#include <QWebEngineUrlRequestInterceptor>
#include <atomic>
#include <QTimer>
#include <QApplication>
#include <QCursor>
#include <QEnterEvent>
#include <QMouseEvent>
#include <QKeyEvent>
#include <QInputMethodEvent>
#include <QEventLoop>
#include <QWebEngineFrame>
#include <QWebEngineScriptCollection>
#include <QWebChannel>
#include <QFile>
#include <QPrintDialog>
#include <QPrinter>

namespace {

// One QWebChannel per page, shared by every content script.
//
// Each script used to construct its own over the same `qt.webChannelTransport`.
// A QWebChannel takes ownership of that transport's `onmessage` when it is
// built, so the last one constructed received every reply and the others sat
// waiting for a handshake that had already been answered to someone else. It
// presented as `channel.execCallbacks[message.id] is not a function` in the
// console -- visible for as long as there have been two of these -- and as a
// script whose bridge simply never arrived. Adding a fourth script is what made
// it deterministic rather than a race that usually went the right way.
const char *k_channel_bootstrap = R"JS(
(function () {
  if (window.hydraChannel) return;
  var objects = null, waiting = [];
  window.hydraChannel = function (cb) {
    if (objects) return cb(objects);
    waiting.push(cb);
  };
  var start = function () {
    if (typeof QWebChannel === 'undefined' || !window.qt || !qt.webChannelTransport)
      return setTimeout(start, 50);
    new QWebChannel(qt.webChannelTransport, function (ch) {
      objects = ch.objects;
      var q = waiting; waiting = [];
      q.forEach(function (f) { try { f(objects); } catch (e) {} });
    });
  };
  start();
})();
)JS";

// --- the engine's passkey vocabulary, translated to this project's ----------
//
// Three switches that look like busywork and are the seam (architecture doc
// sec 19.2): `webauth_dialog` compiles on Android, where Qt WebEngine does not
// exist, so it cannot name a single one of these types. Each arm is written out
// rather than cast from the underlying value, because the two enumerations are
// only accidentally in the same order and a `static_cast` between them would go
// on compiling after Qt inserted a member.
//
// Every one of them ends with a fallback rather than relying on the switch
// being exhaustive: Qt's failure list has grown between releases, and a value
// this build has never seen has to arrive as `unknown` -- which the dialog
// turns into a sentence -- rather than as an uninitialised enum.

webauth_dialog::pin_reason to_pin_reason(
        QWebEngineWebAuthUxRequest::PinEntryReason reason) {
	using PR = QWebEngineWebAuthUxRequest::PinEntryReason;
	switch (reason) {
		case PR::Set:       return webauth_dialog::pin_reason::set;
		case PR::Change:    return webauth_dialog::pin_reason::change;
		case PR::Challenge: break;
	}
	return webauth_dialog::pin_reason::challenge;
}

webauth_dialog::pin_error to_pin_error(
        QWebEngineWebAuthUxRequest::PinEntryError error) {
	using PE = QWebEngineWebAuthUxRequest::PinEntryError;
	switch (error) {
		case PE::InternalUvLocked:   return webauth_dialog::pin_error::uv_locked;
		case PE::WrongPin:           return webauth_dialog::pin_error::wrong_pin;
		case PE::TooShort:           return webauth_dialog::pin_error::too_short;
		case PE::InvalidCharacters:
			return webauth_dialog::pin_error::invalid_characters;
		case PE::SameAsCurrentPin:
			return webauth_dialog::pin_error::same_as_current;
		case PE::NoError:            break;
	}
	return webauth_dialog::pin_error::none;
}

webauth_dialog::failure to_failure(
        QWebEngineWebAuthUxRequest::RequestFailureReason reason) {
	using FR = QWebEngineWebAuthUxRequest::RequestFailureReason;
	switch (reason) {
		case FR::Timeout:
			return webauth_dialog::failure::timeout;
		case FR::KeyNotRegistered:
			return webauth_dialog::failure::key_not_registered;
		case FR::KeyAlreadyRegistered:
			return webauth_dialog::failure::key_already_registered;
		case FR::SoftPinBlock:
			return webauth_dialog::failure::soft_pin_block;
		case FR::HardPinBlock:
			return webauth_dialog::failure::hard_pin_block;
		case FR::AuthenticatorRemovedDuringPinEntry:
			return webauth_dialog::failure::removed_during_pin_entry;
		case FR::AuthenticatorMissingResidentKeys:
			return webauth_dialog::failure::no_resident_keys;
		case FR::AuthenticatorMissingUserVerification:
			return webauth_dialog::failure::no_user_verification;
		case FR::AuthenticatorMissingLargeBlob:
			return webauth_dialog::failure::no_large_blob;
		case FR::NoCommonAlgorithms:
			return webauth_dialog::failure::no_common_algorithms;
		case FR::StorageFull:
			return webauth_dialog::failure::storage_full;
		case FR::UserConsentDenied:
			return webauth_dialog::failure::consent_denied;
		case FR::WinUserCancelled:
			return webauth_dialog::failure::cancelled_by_system;
	}
	return webauth_dialog::failure::unknown;
}

#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
// Qt's own spelling of a permission, for the ones this project's policy model
// has no word for.
//
// **The enum's key, never its number.** 6.8 renumbered this enumeration, and a
// log line carrying the number was quietly naming a different permission than
// the reader thought -- which the granted/denied line below already records
// paying for once. `valueToKey` reads the name out of the meta-object, so it
// stays right through a renumbering and answers for a member added after this
// was written.
const char *permission_type_name(QWebEnginePermission::PermissionType type) {
	const QMetaEnum spelled =
	  QMetaEnum::fromType<QWebEnginePermission::PermissionType>();
	const char *key = spelled.valueToKey(static_cast<int>(type));
	return key ? key : "an unnamed permission";
}
#endif

}  // namespace

// The engine's own page menu, with the one entry it cannot know of.
class page_widget : public QWebEngineView {
public:
	page_widget(QWidget *parent, std::function<void(const QUrl &)> open_privately, std::function<void()> inspect)
	  : QWebEngineView(parent), m_open_privately(std::move(open_privately)), m_inspect(std::move(inspect)) {}

protected:
	void contextMenuEvent(QContextMenuEvent *e) override {
		QMenu *menu = createStandardContextMenu();
		menu->setAttribute(Qt::WA_DeleteOnClose);
		const QWebEngineContextMenuRequest *asked = lastContextMenuRequest();
		const QUrl link = asked ? asked->linkUrl() : QUrl();
		const QString scheme = link.scheme();
		if (scheme == QLatin1String("http") || scheme == QLatin1String("https")) {
			auto *act = new QAction(qtwebengine_view::tr("Open link in private window"), menu);
			connect(act, &QAction::triggered, this, [this, link] { m_open_privately(link); });
			// After the engine's own ways to open it; at the end, should it
			// stop offering them.
			const QList<QAction *> all = menu->actions();
			const qsizetype at = all.indexOf(pageAction(QWebEnginePage::OpenLinkInNewWindow));
			QAction *before = at < 0 ? nullptr : all.value(at + 1);
			menu->insertAction(before, act);
		}
		// The engine offers this only with the tools open, which is too late.
		if (asked && !menu->actions().contains(pageAction(QWebEnginePage::InspectElement))) {
			menu->addSeparator();
			menu->addAction(qtwebengine_view::tr("Inspect"), this, [this] {
				m_inspect();
				triggerPageAction(QWebEnginePage::InspectElement);
			});
		}
		menu->popup(e->globalPos());
	}

private:
	std::function<void(const QUrl &)> m_open_privately;
	std::function<void()>             m_inspect;
};

// The one place a navigation can be refused before it happens.
//
// `acceptNavigationRequest` is a virtual on the page rather than a signal, so
// asking the question at all costs a subclass. It is worth one: the alternative
// is watching `urlChanged` and sending the view back afterwards, which loads
// the page you did not want, shows it, and then bounces -- visible, slower, and
// it puts an entry in the history for somewhere the tab was never meant to go.
class navigating_page : public QWebEnginePage {
public:
	navigating_page(QWebEngineProfile *profile, QObject *parent)
	  : QWebEnginePage(profile, parent) {}

	// **Raised before the base destructor runs, which is the whole point.**
	// ~QWebEnginePage answers every script still pending, and it runs inside
	// ~QWebEngineView, while the backend -- a child of that widget -- is still
	// alive. So a QPointer to the backend says all is well, the callback asks
	// the view for its url, and QWebEngineView::page(), finding no page, builds
	// a new one on a half-destroyed widget and crashes. `try_crawler_copy`
	// probes every load, so closing a tab just after it loaded could reach
	// this; the hull rig caught it at exit, 1 run in 7 (2026-11-05).
	~navigating_page() override {
		if (gone)
			*gone = true;
	}
	std::shared_ptr<bool> gone;

	web_view_backend::navigation_decider decider;
	// Set while the shell asks whether the page may be closed: puts the
	// question itself, with the page named, and says what was answered.
	std::function<bool()> on_close_question;
	// Called before a navigation is accepted, so a per-site script can be in
	// place before the document it belongs to exists. `loadStarted` is too late
	// for a DocumentCreation script and `url_changed` is far too late.
	std::function<void(const QUrl &)> before_navigate;

	// Forwarded rather than emitted here: the signal belongs to the backend,
	// and this class is a page.
	std::function<void(int, const QString &, int, const QString &)> on_console;

protected:
	// The engine puts a page's "you have unsaved changes" through here too.
	bool javaScriptConfirm(const QUrl &origin, const QString &text) override {
		return on_close_question ? on_close_question() : QWebEnginePage::javaScriptConfirm(origin, text);
	}

	// **The only place the engine tells anybody why a script gave up.** A
	// request log shows what was asked for; it cannot show a script that
	// decided not to ask. See the note on `web_view_backend::console_message`.
	void javaScriptConsoleMessage(JavaScriptConsoleMessageLevel level,
	                               const QString &message, int line,
	                               const QString &source) override {
		if (on_console)
			on_console(int(level), message, line, source);
		// The page patches' report goes to the shell, which files it; the
		// default would also print it to stderr once per frame.
		if (message.startsWith(scriptlets::report_prefix()))
			return;
		// Not the engine's own printing, which writes the line whole: a
		// data: URL's payload cut, a repeat counted (console_log.h).
		QString print;
		if (!m_console_repeats.next(console_log::safe(message), &print))
			return;
		QWebEnginePage::javaScriptConsoleMessage(level, print, line, console_log::safe(source));
	}

private:
	console_log::repeats m_console_repeats;

protected:

	bool acceptNavigationRequest(const QUrl &url, NavigationType type,
	                              bool is_main_frame) override {
		if (decider) {
			// What counts as the user going somewhere. A typed address, a
			// clicked link and a submitted form are a person; a redirect and
			// whatever Qt calls Other are the page. Back and forward are a
			// person too, but of a navigation that already happened -- the
			// shell refuses those for a locked tab rather than spawning, and
			// greys the buttons so it does not come up.
			const bool user = type == NavigationTypeLinkClicked
			               || type == NavigationTypeTyped
			               || type == NavigationTypeFormSubmitted;
			if (!decider(url, is_main_frame, user))
				return false;
		}
		if (before_navigate && is_main_frame)
			before_navigate(url);
		return QWebEnginePage::acceptNavigationRequest(url, type, is_main_frame);
	}
};

qtwebengine_view::qtwebengine_view(QWebEngineProfile *profile, QWidget *parent)
  : web_view_backend(nullptr) {
	m_view = new page_widget(parent, [this](const QUrl &link) { emit private_window_requested(link); },
	                         [this] { inspect(); });
	navigating_page *page = new navigating_page(profile, m_view);
	m_nav_page = page;
	m_page = page;
	page->gone = m_page_gone;
	m_view->setPage(m_page);

	// The backend is owned by the widget, not the other way round: the shell
	// removes the widget from its stack and deletes it, and this goes with it.
	setParent(m_view);
	m_view->installEventFilter(this);

	connect(m_view, &QWebEngineView::urlChanged, this, &qtwebengine_view::url_changed);
	// Qt WebEngine has no history-changed signal of its own -- QWebEngineHistory
	// emits nothing -- so it is derived from the two moments history can move:
	// a navigation committing, and a load ending. Answering from the history
	// object each time means no state is mirrored here to fall out of date.
	connect(m_view, &QWebEngineView::urlChanged, this,
	         [this](const QUrl &) { emit history_changed(); });
	connect(m_view, &QWebEngineView::loadFinished, this,
	         [this](bool) { emit history_changed(); });
	// Left empty when nobody answers, which is what Qt treats as a refusal --
	// the same outcome as before this existed, reached deliberately.
	connect(m_page, &QWebEnginePage::authenticationRequired, this,
	         [this](const QUrl &url, QAuthenticator *auth) {
		if (!m_authenticator || !auth)
			return;
		QString user, password;
		if (m_authenticator(url, auth->realm(), &user, &password)) {
			auth->setUser(user);
			auth->setPassword(password);
		}
	});

	// The proxy asking, which is a different question and gets a different
	// callback -- see the seam's note on why the two must not share one.
	connect(m_page, &QWebEnginePage::proxyAuthenticationRequired, this,
	         [this](const QUrl &, QAuthenticator *auth, const QString &host) {
		if (!m_proxy_authenticator || !auth)
			return;
		QString user, password;
		if (m_proxy_authenticator(host, auth->realm(), &user, &password)) {
			auth->setUser(user);
			auth->setPassword(password);
		}
	});

	// **A page asking to print itself**, which is `window.print()` and every
	// Print button a site draws in its own chrome. Nothing was connected, and
	// an unconnected `printRequested` is not an error anywhere -- the click
	// simply did nothing, which reads as a broken page rather than a browser
	// that never listened. File > Print worked the whole time, so the gap was
	// invisible to anyone who tested printing the way the menu offers it.
	//
	// Straight to the same `print()` the menu calls, so a page-initiated print
	// gets the same dialog, the same printer and the same status-bar answer.
	// The page does not get to choose a printer or skip the dialog: what it
	// asked for is a print, and which paper it comes out on is the user's.
	connect(m_page, &QWebEnginePage::printRequested, this,
	         [this] { print(); });

	// A site asking who you are, by certificate.
	//
	// **Answered while the signal runs.** Qt hands over a selection object that
	// the engine is waiting on; storing it and answering later answers a
	// request that has already been abandoned. Unconnected, Qt selects none --
	// so the outcome without a chooser was already "send nothing", and this
	// makes that a decision instead of the only thing available.
	//
	// The certificates are flattened to plain strings before they cross the
	// seam, because the shell must not learn what kind of engine produced
	// them (sec 19.2).
	connect(m_page, &QWebEnginePage::selectClientCertificate, this,
	         [this](QWebEngineClientCertificateSelection selection) {
		const QList<QSslCertificate> certs = selection.certificates();
		if (!m_certificate_chooser || certs.isEmpty()) {
			selection.selectNone();
			return;
		}
		QList<certificate_offer> offered;
		offered.reserve(certs.size());
		for (const QSslCertificate &c : certs) {
			certificate_offer o;
			o.subject     = c.subjectDisplayName();
			o.issuer      = c.issuerDisplayName();
			o.valid_until = c.expiryDate().toString(Qt::ISODate);
			o.serial      = QString::fromLatin1(c.serialNumber());
			offered << o;
		}
		const int pick = m_certificate_chooser(m_view->url(), offered);
		if (pick >= 0 && pick < certs.size())
			selection.select(certs.at(pick));
		else
			selection.selectNone();
	});

	// **Rejected, and said out loud.** Qt's default for an unhandled signal is
	// to reject, which is the right answer -- so this changes nothing about
	// what loads, only about what the person is told. Deliberately no
	// click-through: letting somebody past a certificate error is a security
	// decision this browser has not made, and adding one in passing would be
	// making it.
	connect(m_page, &QWebEnginePage::certificateError, this,
	         [this](QWebEngineCertificateError error) {
		error.rejectCertificate();
		emit certificate_rejected(error.url(), error.description());
	});

	// The request is answered by the shell rather than here: it becomes a tab
	// in the tree, which is this browser's whole answer to "another window".
	//
	// **This used to say `openIn` was deliberately not called**, on the
	// grounds that taking the url and opening it ourselves drops the opener
	// relationship "which a page can otherwise use to reach back into the
	// window that spawned it". That reasoning is sound and the protection is
	// real -- it is the tabnabbing vector -- but the cost was not stated and
	// turned out to be the whole of one class of site: a popup with no opener
	// cannot answer the page that opened it, so every OAuth sign-in flow
	// renders a blank window and nothing completes. Measured on a real one.
	//
	// So it is called now, and **only where the person asked for the window**.
	// A script-initiated popup that policy lets through still gets the old
	// treatment -- the url copied into a fresh page, no opener, nothing to
	// reach back through -- because that is where a window nobody asked for
	// comes from. The shell draws that line: it fills the adopting view in
	// only on the user-initiated branch, and leaves it null otherwise.
	// **Accepted here, presented by the shell.** The request must be answered
	// synchronously -- Chromium is waiting on it and a reply that arrives later
	// answers a request already abandoned, the same shape as the permission and
	// authentication deciders above. So accept it, then tell the shell which
	// way it went and let it decide what fullscreen looks like.
	//
	// Accepting is not the same as presenting: if the shell does nothing, the
	// page believes it is fullscreen and lays itself out for a viewport that
	// never changed. That is the shell's half of the contract.
	connect(m_page, &QWebEnginePage::fullScreenRequested, this,
	         [this](QWebEngineFullScreenRequest request) {
		const bool on = request.toggleOn();
		request.accept();
		emit fullscreen_requested(on);
	});

	connect(m_page, &QWebEnginePage::newWindowRequested, this,
	         [this](QWebEngineNewWindowRequest &request) {
		// **`openIn`, not "load the url somewhere else".** Handing the request
		// to a page is what makes Chromium wire the opener, and the opener is
		// what a popup exists to talk to. Reading `requestedUrl()` and loading
		// it into a fresh page looks identical in a screenshot and is a
		// different thing: `window.opener` is null, so a sign-in popup has
		// nowhere to post its answer and sits there blank.
		//
		// The receiver fills this in during the emit, because `request` is
		// only valid until this lambda returns.
		web_view_backend *adopt = nullptr;
		// Read from the request rather than inferred from the modifiers: the
		// engine has already decided what the gesture meant, and a second
		// reading of the keyboard here would be a different answer waiting to
		// disagree with it.
		const bool background =
		  request.destination() ==
		  QWebEngineNewWindowRequest::InNewBackgroundTab;
		emit new_window_requested(request.requestedUrl(),
		                           request.isUserInitiated(), background,
		                           &adopt);
		if (auto *view = qobject_cast<qtwebengine_view *>(adopt))
			request.openIn(view->m_page);
	});

	connect(m_page, &QWebEnginePage::windowCloseRequested, this,
	         [this] {
		if (m_close_answer)
			m_close_answer(true);
		else
			emit close_requested();
	});

	// One line, because the page already knows: Qt reports the link under the
	// pointer and an empty string when the pointer leaves it.
	connect(m_page, &QWebEnginePage::linkHovered, this,
	         [this](const QString &url) { emit link_hovered(QUrl(url)); });
	// Through the derived type: `m_page` is held as a `QWebEnginePage *` because
	// nothing else needs to know, and this is the one place that does.
	page->before_navigate = [this](const QUrl &u) {
		// Not a page, so the page stays: its shim and its script setting with it.
		if (!renders_as_page(u)) {
			m_handed_out.restart();
			return;
		}
		refresh_permissions_shim(u);
		// Here rather than from the shell's `url_changed`, which arrives once the
		// document exists and its first script may already have run.
		m_local_document = local_document_runs_no_scripts(u);
		apply_script_setting();
	};
	page->on_console = [this](int level, const QString &text, int line,
	                           const QString &source) {
		emit console_message(level, text, line, source);
	};
	// **Dark behind a page that has not painted, the default behind one that
	// painted nothing.** A tab used to open onto flat white for as long as
	// the document took to paint -- invisible on a light desktop, and on a
	// dark one the starkest version of the fault: measured `255/255/255
	// lo255 hi255` against a chrome of 43.
	//
	// Setting the background once and leaving it was measured and rejected,
	// because it also decides what is painted behind a page that states no
	// colours of its own: that page became black text on a 31 ground, about
	// 1.3:1 and unreadable. Both halves of that were real, which is why this
	// was an open question rather than an oversight.
	//
	// Doing it for the gap alone takes the first and not the second. Measured
	// 2026-09-22, dark appearance, against a fixture that forces the gap:
	//
	//     styled page        before  255 flat     after  21/37/54
	//                        now      31 flat     after  21/37/54
	//     page with no background     31 flat     at rest 253, black on white
	//
	// So the flash goes and the page that states nothing ends exactly where
	// it is today. `loadStarted` being early enough was the open question and
	// is the measured part: at `t+0`, 97 ms in, the page area is already 31.
	connect(m_page, &QWebEnginePage::recentlyAudibleChanged, this, [this](bool on) {
		// Muting a silent page says "not audible" too, which is no sound ending.
		if (on || m_sounding)
			m_heard.start();
		m_sounding = on;
		emit audible_changed(on);
	});
	connect(m_page, &QWebEnginePage::iconChanged, this, [this](const QIcon &icon) {
		if (!icon.isNull())   // null as the next page begins
			emit icon_changed(icon);
	});
	connect(m_view, &QWebEngineView::loadStarted, this, [this] {
		m_capturing = false;   // given to the page that was here
		m_view->page()->setBackgroundColor(
		  m_view->palette().color(QPalette::Base));
		// A page newly asked for, or a step through history (back()).
		m_new_page_loading = !m_history_step_asked;
		m_history_step_asked = false;
		emit load_progress(0);
	});
	connect(m_view, &QWebEngineView::loadFinished, this, [this](bool) { m_new_page_loading = false; });
	// **At the end of a load that worked, not the start of one**: a link that
	// turned out a download starts one too, and leaves the page as it was.
	connect(m_view, &QWebEngineView::loadFinished, this, [this](bool ok) {
		if (ok)
			m_touched = m_typed = false;
		if (QWidget *input = m_view->focusProxy())
			input->installEventFilter(this);
	});
	// The UA default, not the palette: a page that states no colours expects
	// black on white, and choosing otherwise for it is the thing that made
	// the simpler fix unacceptable.
	connect(m_view, &QWebEngineView::loadFinished, this,
	         [this](bool) { m_view->page()->setBackgroundColor(Qt::white); });
	connect(m_view, &QWebEngineView::loadProgress, this,
	         [this](int p) { emit load_progress(p); });
	// **A link handed to another app is not a page that failed.** Qt passes a
	// mailto: or tel: to the desktop and then ends the navigation as a failed
	// load, and the window said "could not be loaded" about a page that was
	// fine. Measured in try_route.
	//
	// **Nor is a load that stopped rather than failed.** Chromium ends a
	// navigation to a video or audio file with ERR_ABORTED and "stopped",
	// then plays the file in its own player -- measured with plain Qt
	// WebEngine on an .mp4 (2026-12-11), and the window said "could not be
	// loaded" over a video that was playing. Pressing Stop ends the same way,
	// and is not a failure either. Qt says loadFinished(false) *before*
	// loadingChanged says why, so a failure is decided on the next turn of
	// the event loop, once both have arrived.
	connect(m_view->page(), &QWebEnginePage::loadingChanged, this,
	        [this](const QWebEngineLoadingInfo &info) {
		if (info.status() == QWebEngineLoadingInfo::LoadStoppedStatus)
			m_load_stopped = true;
		else if (info.status() == QWebEngineLoadingInfo::LoadStartedStatus)
			m_load_stopped = false;
	});
	connect(m_view, &QWebEngineView::loadFinished, this, [this](bool ok) {
		const bool handed = m_handed_out.isValid() && m_handed_out.elapsed() < 3000;
		m_handed_out.invalidate();
		if (ok || handed) {
			emit load_finished(true);
			return;
		}
		QTimer::singleShot(0, this, [this] { emit load_finished(m_load_stopped); });
	});
	// Qt gives the page's own title, and falls back to the url when a document
	// has none -- which is the right label either way, so it is passed on as it
	// comes rather than second-guessed here.
	connect(m_view, &QWebEngineView::titleChanged, this,
	        &qtwebengine_view::title_changed);
	connect(m_view, &QWebEngineView::renderProcessTerminated, this,
	         [this](QWebEnginePage::RenderProcessTerminationStatus, int) {
		emit render_process_gone();
	});

	// Feature permissions (geo/cam/mic/notifications) answered from the decider
	// the shell installs.
	//
	// Two paths, because the API changed in 6.8 and **the old one stopped
	// working**. `featurePermissionRequested` is documented as deprecated but
	// functional; on 6.11 it is not, for geolocation: the signal never arrives,
	// so nothing answers, and the page's `getCurrentPosition` callback simply
	// never fires. That is worse than a refusal -- a refused page moves on, a
	// page waiting on a callback that will never come just stops. `try_permissions`
	// passes 11 of 11 against 6.8.2 and fails against 6.11 on exactly the checks
	// that need geolocation, which is how this was found rather than guessed.
	//
	// So: `QWebEnginePermission` where it exists, and the old signal below it for
	// the 6.4 floor the build still claims. Both answer the same decider, so the
	// shell above this file sees no difference.
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
	connect(m_page, &QWebEnginePage::permissionRequested, this,
	         [this](QWebEnginePermission perm) {
		using PT = QWebEnginePermission::PermissionType;
		const QUrl origin = perm.origin();
		policy::feature pf;
		switch (perm.permissionType()) {
			case PT::Geolocation:            pf = policy::feature::geolocation;   break;
			case PT::MediaAudioCapture:      pf = policy::feature::microphone;    break;
			case PT::MediaVideoCapture:
			case PT::MediaAudioVideoCapture: pf = policy::feature::camera;        break;
			case PT::Notifications:          pf = policy::feature::notifications; break;
			case PT::ClipboardReadWrite:     pf = policy::feature::clipboard_read; break;
			case PT::MouseLock:              pf = policy::feature::pointer_lock;   break;
			// **Nothing in `policy::feature` covers these, so they are refused
			// without the shield ever being asked** -- clipboard reading,
			// pointer lock, desktop capture, the local font list. That was
			// already true and is now written down: the arms are named
			// individually rather than swept into `default`, so a permission
			// the engine adds later shows up as a compiler warning about an
			// unhandled value instead of silently joining the refused pile.
			//
			// Clipboard reading and pointer lock have since been given the
			// features they were missing, and are answered above with the
			// rest. They earned them on the distinction `policy.h` draws
			// against `extractor_dom`: that one stays absent because the
			// *power* does not exist, so a permission for it would promise
			// something nobody delivers, while these two are real capabilities
			// the engine asks about and only had nowhere to record an answer.
			// Both default to block, so the behaviour is what it always was.
			//
			// **Desktop capture is not among what has no home, and this said
			// it was.** `screen_share` exists and answers it -- but through
			// `desktopMediaRequested` below rather than here, because a yes/no
			// cannot carry a surface and Qt splits the flow for that reason. So
			// these arms refuse a permission type that is not the route screen
			// sharing takes, and a reader who stopped at this comment would
			// conclude the capability is absent when the picker and its shield
			// question are twenty lines down.
			//
			// What genuinely has no home is the local font list. The refusal is
			// at least visible: the debug line is the same one the answered
			// permissions get, and without it "we refused" and "we granted and
			// the engine could not deliver" looked identical from the page's
			// side, which cost a diagnosis once already.
			//
			// **Except the one that follows a choice.** Selecting a surface is not
			// the end of the flow: the engine then asks this permission, and
			// refusing it stranded the stream. Granted only straight after a
			// pick, and spent there, so that it never stands for anything but a
			// surface somebody just chose. Asked any other way, it is refused.
			case PT::DesktopVideoCapture:
			case PT::DesktopAudioVideoCapture:
				if (*m_surface_chosen) {
					*m_surface_chosen = false;
					m_capturing = true;
					perm.grant();
					return;
				}
				[[fallthrough]];
			case PT::LocalFontsAccess:
			case PT::Unsupported:
			default:
				if (qEnvironmentVariableIsSet("HYDRA_PERM_DEBUG"))
					qWarning("permission: %s asked for %s -> denied, "
					          "no policy feature covers it",
					          qPrintable(origin.toString()),
					          permission_type_name(perm.permissionType()));
				perm.deny();
				return;
		}
		// **`perm` is a value and outlives this callback**, which is what lets
		// the answer wait for a dialog. Captured by value for that reason: the
		// lambda may run long after this scope is gone.
		auto settle = [perm, origin, pf, alive = QPointer<qtwebengine_view>(this)](bool grant) mutable {
			// What was asked and what was answered, on request. Without this
			// the only observable is what the page ends up seeing, and "we
			// refused" and "we granted and the engine could not deliver" look
			// identical from there -- which cost a diagnosis once already.
			//
			// Our feature name, not Qt's enum number. The number was readable
			// until 6.8 renumbered the enum underneath it, at which point a
			// driver matching on it was quietly asking about a different
			// permission than it thought.
			if (qEnvironmentVariableIsSet("HYDRA_PERM_DEBUG"))
				qWarning("permission: %s asked for %s -> %s",
				          qPrintable(origin.toString()),
				          policy::feature_name(pf),
				          grant ? "GRANTED" : "denied");
			if (grant) {
				if (alive && (pf == policy::feature::camera || pf == policy::feature::microphone))
					alive->m_capturing = true;
				perm.grant();
			} else {
				perm.deny();
			}
		};
		if (m_decider)
			m_decider(origin, pf, settle);
		else
			settle(false);
	});
#else
	connect(m_page, &QWebEnginePage::featurePermissionRequested, this,
	         [this](const QUrl &origin, QWebEnginePage::Feature f) {
		policy::feature pf;
		switch (f) {
			case QWebEnginePage::Geolocation:
				pf = policy::feature::geolocation; break;
			case QWebEnginePage::MediaAudioCapture:
				pf = policy::feature::microphone; break;
			case QWebEnginePage::MediaVideoCapture:
			case QWebEnginePage::MediaAudioVideoCapture:
				pf = policy::feature::camera; break;
			case QWebEnginePage::Notifications:
				pf = policy::feature::notifications; break;
			default:
				// Nothing the policy model covers -- pointer lock and desktop
				// capture, this enumeration having no clipboard member at all.
				// Refused rather than prompted, for the reasons written out
				// against the 6.8 branch above.
				//
				// **No debug line here, deliberately.** The branch cannot be
				// compiled on the Qt this tree builds against, so anything
				// added to it would ship unverified; the reasoning lives once,
				// where it can be built and read.
				m_page->setFeaturePermission(origin, f,
				  QWebEnginePage::PermissionDeniedByUser);
				return;
		}
		// **The page is held weakly, unlike the 6.8 branch above.** There a
		// `QWebEnginePermission` is a value that carries its own target, so an
		// answer arriving after the tab closed is inert. Here the answer has to
		// call back into a page this object owns, and an answer that waits for
		// a person can easily outlive the tab it was asked about -- so the
		// pointer is checked at answer time rather than assumed.
		QPointer<QWebEnginePage> page(m_page);
		auto settle = [page, origin, f, pf](bool grant) {
			if (qEnvironmentVariableIsSet("HYDRA_PERM_DEBUG"))
				qWarning("permission: %s asked for %s -> %s",
				          qPrintable(origin.toString()),
				          policy::feature_name(pf),
				          grant ? "GRANTED" : "denied");
			if (!page)
				return;
			page->setFeaturePermission(origin, f,
			  grant ? QWebEnginePage::PermissionGrantedByUser
			        : QWebEnginePage::PermissionDeniedByUser);
		};
		if (m_decider)
			m_decider(origin, pf, settle);
		else
			settle(false);
	});
#endif

	// **Sharing a screen, which was refused and said nothing.**
	//
	// `getDisplayMedia` arrives here, not through `permissionRequested`: Qt
	// splits it out because a yes/no is not a sufficient answer -- the page has
	// to be told *which* surface, and an unanswered request leaves the promise
	// pending for ever rather than rejected. Nothing was connected, so a meeting
	// could be joined and the Present button did nothing at all.
	//
	// Two questions in order, and they are different in kind. The shield answers
	// whether this site may share, which is about a site and can be remembered;
	// the picker answers what to share, which is about this moment and is asked
	// every time. Granting the first must not be allowed to imply the second --
	// a site allowed to present last week has not been allowed to present
	// whatever is open today.
	connect(m_page, &QWebEnginePage::desktopMediaRequested, this,
	         [this](const QWebEngineDesktopMediaRequest &request) {
		const QUrl origin = m_page ? m_page->url() : QUrl();
		const bool debug = qEnvironmentVariableIsSet("HYDRA_PERM_DEBUG");
		// **Every step says so, because this path has four places to stop and
		// three of them look identical from the page: the promise simply never
		// settles.** Reported as "shows the picker, but then, no error,
		// nothing", which is a description of exactly that ambiguity.
		if (debug) {
			auto *sm = request.screensModel();
			auto *wm = request.windowsModel();
			qWarning("capture: getDisplayMedia from %s, %d screen(s), %d window(s)",
			          qPrintable(origin.toString()),
			          sm ? sm->rowCount() : -1, wm ? wm->rowCount() : -1);
		}

		// **Cancelled on every path that is not a choice**, including the ones
		// that look like nothing happening: no chooser installed, a refusal from
		// the shield, an empty picker. `cancel()` is what rejects the page's
		// promise; without it the page waits, which reads to somebody trying to
		// present as the browser having frozen rather than having refused.
		auto give_up = [request, debug](const char *why) {
			if (debug)
				qWarning("capture: not sharing (%s)", why);
			request.cancel();
		};

		if (!m_decider) {
			give_up("no permission decider");
			return;
		}
		// **Copied out before the question is asked, rather than reached through
		// `this` after it is answered.** The decider may put a dialog on the
		// screen and return much later, and the 6.8 permission branch above
		// avoids `this` for exactly this reason -- it captures the request
		// itself, which is a value. A `std::function` is a value too, so the
		// same discipline costs one copy here and removes the question of
		// whether the view is still alive when somebody finally answers.
		const capture_chooser chooser = m_capture_chooser;
		const std::shared_ptr<bool> surface_chosen = m_surface_chosen;
		m_decider(origin, policy::feature::screen_share,
		           [request, origin, debug, give_up, chooser,
		            surface_chosen](bool granted) {
			if (!granted) {
				give_up("the shield refused this site");
				return;
			}
			if (!chooser) {
				give_up("no chooser installed");
				return;
			}
			chooser(
			  origin, request.screensModel(), request.windowsModel(),
			  [request, debug, give_up, surface_chosen](bool is_screen, int row) {
				if (row < 0) {
					give_up("nothing was chosen");
					return;
				}
				QAbstractListModel *model =
				  is_screen ? request.screensModel() : request.windowsModel();
				const QModelIndex at = model->index(row, 0);
				if (!at.isValid()) {
					// The list changed under the dialog -- a window closed while
					// somebody was reading. Refused rather than shifted along by
					// one, because the row that took its place is a different
					// surface and nobody chose it.
					give_up("the chosen row is gone");
					return;
				}
				if (debug)
					qWarning("capture: selecting %s row %d of %d",
					          is_screen ? "screen" : "window", row,
					          model->rowCount());
				*surface_chosen = true;
				if (is_screen)
					request.selectScreen(at);
				else
					request.selectWindow(at);
				// **Said after the call, not before.** "About to select" and
				// "selected" are the same line to a reader and different facts:
				// if the engine throws this away, the difference between them is
				// the whole diagnosis.
				if (debug)
					qWarning("capture: selection handed to the engine");
			});
		});
	});

	// **A page offering to handle a scheme itself** -- `registerProtocolHandler`,
	// which is how a webmail asks to take every `mailto:` link on the machine.
	// Nothing was connected, and Qt's answer to an unconnected one is to reject
	// it and say nothing: the site's "make this your mail handler" button did
	// nothing whatsoever, which is the same silent-nothing this seam already
	// records for fullscreen, window and print requests.
	//
	// **Answered while the signal runs**, like the certificate selection above.
	// The request holds a shared pointer to its controller and would survive
	// being stored, but the engine is waiting on it and the page will have moved
	// on; a modal question inside the slot is what Qt's own simplebrowser does.
	//
	// **Refusing stays the default**, and is what escape and the window's close
	// button answer. A scheme handler is a standing grant covering a whole class
	// of link, given once and used afterwards without asking.
	connect(m_page, &QWebEnginePage::registerProtocolHandlerRequested, this,
	         [this](QWebEngineRegisterProtocolHandlerRequest request) {
		// A page can ask in a loop, and each question runs a nested event loop
		// that the page keeps running underneath. One at a time, or a site can
		// stack modal windows over a window nobody can reach.
		if (m_prompting || !m_view) {
			request.reject();
			return;
		}
		const QString host = request.origin().host();
		QMessageBox box(m_view);
		box.setWindowTitle("Send links to this site?");
		box.setObjectName("protocol_handler_box");
		box.setIcon(QMessageBox::Question);
		box.setTextFormat(Qt::RichText);
		box.setText(QString("<b>%1</b> wants to open every <b>%2:</b> link.")
		                .arg(host.isEmpty() ? QStringLiteral("This site")
		                                     : host.toHtmlEscaped(),
		                      request.scheme().toHtmlEscaped()));
		box.setInformativeText("Allowing this means links of that kind open at "
		                        "the site instead of in whatever opens them now.");
		QPushButton *allow = box.addButton("&Allow", QMessageBox::AcceptRole);
		QPushButton *refuse = box.addButton("&Not now", QMessageBox::RejectRole);
		box.setDefaultButton(refuse);
		box.setEscapeButton(refuse);
		m_prompting = true;
		box.exec();
		m_prompting = false;
		if (box.clickedButton() == allow)
			request.accept();
		else
			request.reject();
	});

	// **A page asking to read or write a real file or folder** -- the File
	// System Access API, which is what an in-browser editor uses to open a file
	// from the disk and save back over it. Unconnected, Qt refuses, silently:
	// `showOpenFilePicker()` rejects its promise and the site reports whatever
	// it reports, with nothing from the browser to say a decision was made.
	//
	// Answered while the signal runs, for the same reason as the request above.
	connect(m_page, &QWebEnginePage::fileSystemAccessRequested, this,
	         [this](QWebEngineFileSystemAccessRequest request) {
		if (m_prompting || !m_view) {
			request.reject();
			return;
		}
		using fsa = QWebEngineFileSystemAccessRequest;
		const fsa::AccessFlags flags = request.accessFlags();
		const bool may_read  = flags.testFlag(fsa::Read);
		const bool may_write = flags.testFlag(fsa::Write);
		// **No `Q_UNREACHABLE` on a combination this build does not know**,
		// which is what Qt's example does here: that turns an engine which
		// grows a third flag into a browser that aborts. A word that says less
		// is a better answer than a crash, and the path is still named.
		QString doing = QStringLiteral("use");
		if (may_read && may_write)
			doing = QStringLiteral("read and change");
		else if (may_write)
			doing = QStringLiteral("change");
		else if (may_read)
			doing = QStringLiteral("read");

		const bool folder = request.handleType() == fsa::Directory;
		const QUrl where = request.filePath();
		// A local path where there is one. `toLocalFile` is empty for anything
		// that is not a `file:` url, and an empty line under a question about
		// which file is the one thing this box must not show.
		QString shown = where.toLocalFile();
		if (shown.isEmpty())
			shown = where.toString();

		const QString host = request.origin().host();
		QMessageBox box(m_view);
		box.setWindowTitle("Give this site access to your files?");
		box.setObjectName("file_access_box");
		box.setIcon(QMessageBox::Question);
		box.setTextFormat(Qt::RichText);
		box.setText(QString("<b>%1</b> wants to %2 a %3 on this computer.")
		                .arg(host.isEmpty() ? QStringLiteral("This site")
		                                     : host.toHtmlEscaped(),
		                      doing, folder ? QStringLiteral("folder")
		                                     : QStringLiteral("file")));
		// **The path is escaped and the break is a tag**, because the box is in
		// rich text mode: a file called `<b>` would otherwise be shown as
		// something other than its own name, in the one place the name is the
		// whole decision.
		QString detail = shown.toHtmlEscaped();
		if (folder)
			detail += "<br><br>A folder is granted whole: everything in it now, "
			           "and everything put there afterwards.";
		box.setInformativeText(detail);
		QPushButton *allow = box.addButton("&Allow", QMessageBox::AcceptRole);
		QPushButton *refuse = box.addButton("&Don't allow",
		                                     QMessageBox::RejectRole);
		box.setDefaultButton(refuse);
		box.setEscapeButton(refuse);
		m_prompting = true;
		box.exec();
		m_prompting = false;
		if (box.clickedButton() == allow)
			request.accept();
		else
			request.reject();
	});

	// **Passkeys.** See `webauth_dialog.h` for what was missing and what it
	// cost; this is the half that speaks to the engine.
	//
	// **The one request here that is not answered while the signal runs**, and
	// the exception is the API's rather than a choice: Qt hands over a QObject
	// with a state machine on it, and the conversation takes as long as a person
	// takes to find a security key. So the object is kept, and every reply is
	// guarded by a QPointer -- the engine owns it and may destroy it the moment
	// the request ends, which can happen while the window is still up.
	connect(m_page, &QWebEnginePage::webAuthUxRequested, this,
	         [this](QWebEngineWebAuthUxRequest *request) {
		if (!request || !m_view)
			return;
		// A second request arriving while one is outstanding. The engine should
		// only do that once the first has finished -- but "should" is doing the
		// work in that sentence, and an outstanding request nobody withdraws
		// holds the authenticator until it times out. So the old one is
		// cancelled by name rather than merely forgotten.
		if (m_webauth_request && m_webauth_request != request)
			m_webauth_request->cancel();
		drop_webauth_dialog();
		m_webauth_request = request;

		// **Parented to the view, not to its window.** Closing a tab deletes
		// the view and everything under it, this backend included; a dialog
		// parented to the top level would outlive both and go on calling into a
		// deleted object. A QDialog is a window whoever its parent is, so
		// parenting it low costs nothing on screen.
		auto *dialog = new webauth_dialog(request->relyingPartyId(), m_view);
		m_webauth_dialog = dialog;
		connect(dialog, &webauth_dialog::account_chosen, this,
		         [this](const QString &name) {
			if (m_webauth_request)
				m_webauth_request->setSelectedAccount(name);
		});
		connect(dialog, &webauth_dialog::pin_entered, this,
		         [this](const QString &pin) {
			if (m_webauth_request)
				m_webauth_request->setPin(pin);
		});
		connect(dialog, &webauth_dialog::retry_requested, this, [this] {
			if (m_webauth_request)
				m_webauth_request->retry();
		});
		connect(dialog, &webauth_dialog::cancelled, this, [this] {
			if (m_webauth_request)
				m_webauth_request->cancel();
		});
		connect(request, &QWebEngineWebAuthUxRequest::stateChanged, this,
		         &qtwebengine_view::show_webauth_state);

		// Whatever state it is already in, rather than assuming it starts at
		// the beginning: the signal is emitted once the engine has something to
		// ask, so the first question is usually already chosen by the time this
		// runs and waiting for a `stateChanged` that has been and gone would
		// leave an empty window.
		show_webauth_state(request->state());
	});
}

// One state, one question. Shows the window as a side effect, because a state
// worth displaying is a state worth being able to see.
void qtwebengine_view::show_webauth_state(
        QWebEngineWebAuthUxRequest::WebAuthUxState state) {
	using ux = QWebEngineWebAuthUxRequest::WebAuthUxState;
	if (state == ux::Completed || state == ux::Cancelled) {
		// The conversation is over, however it ended. The window goes without
		// answering, and the request pointer goes with it -- the engine is free
		// to destroy the object now and a stale pointer here would be answered
		// into.
		drop_webauth_dialog();
		m_webauth_request = nullptr;
		return;
	}
	if (!m_webauth_dialog || !m_webauth_request)
		return;
	switch (state) {
		case ux::SelectAccount:
			m_webauth_dialog->ask_for_account(m_webauth_request->userNames());
			break;
		case ux::CollectPin: {
			const QWebEngineWebAuthPinRequest asked = m_webauth_request->pinRequest();
			webauth_dialog::pin_prompt prompt;
			prompt.reason     = to_pin_reason(asked.reason);
			prompt.error      = to_pin_error(asked.error);
			prompt.min_length = asked.minPinLength;
			// **Only after the key has refused a PIN.** That is where Qt's own
			// example reads this field, and it is the only place it is known to
			// mean anything: shown on a first prompt, a `remainingAttempts` of
			// zero would tell somebody their key is one mistake from locking
			// before they have made any, which is a sentence that stops people
			// typing.
			prompt.remaining_attempts =
			  prompt.error == webauth_dialog::pin_error::none
			    ? -1
			    : asked.remainingAttempts;
			m_webauth_dialog->ask_for_pin(prompt);
			break;
		}
		case ux::FinishTokenCollection:
			m_webauth_dialog->ask_for_touch();
			break;
		case ux::RequestFailed:
			m_webauth_dialog->report_failure(
			  to_failure(m_webauth_request->requestFailureReason()));
			break;
		case ux::NotStarted:
			// Nothing to ask yet, so nothing on screen. An empty window with a
			// Cancel button in it is worse than no window: it invites somebody
			// to cancel a request that has not begun.
			return;
		case ux::Cancelled:
		case ux::Completed:
			// Answered above; named here so the switch stays exhaustive and a
			// state added later is a compiler warning rather than a silence.
			return;
	}
	m_webauth_dialog->show();
	m_webauth_dialog->raise();
	m_webauth_dialog->activateWindow();
}

void qtwebengine_view::drop_webauth_dialog() {
	if (!m_webauth_dialog)
		return;
	webauth_dialog *dialog = m_webauth_dialog;
	m_webauth_dialog = nullptr;
	// **Disconnected before it is taken down.** The dialog reports a closed
	// window as a cancellation, which is right when a person closed it and
	// wrong here: telling the engine to withdraw a request it has just
	// completed is a sign-in thrown away at the last step.
	disconnect(dialog, nullptr, this, nullptr);
	dialog->hide();
	// **`deleteLater`, not `delete`.** This is reached from `stateChanged`, and
	// the state can change inside `cancel()` -- which is called from one of the
	// dialog's own signal handlers. Deleting an object while a signal of its is
	// still being emitted is a use-after-free. Qt's own example deletes outright
	// and gets away with it only for as long as Chromium happens to answer
	// `cancel()` asynchronously, which is not a property this file should be
	// relying on.
	dialog->deleteLater();
}

QWidget *qtwebengine_view::widget() {
	return m_view;
}

// **Where the page thinks the pointer is, across a hide and a show.**
// Chromium learns the pointer from the events its widget is given, and a
// widget that is hidden is given none: switch tabs from the keyboard with the
// pointer on a video thumbnail, and the page went on believing the pointer was
// there -- the thumbnail's preview kept playing, came back playing when the tab
// came back with the pointer somewhere else entirely, and no `mouseleave` ever
// arrived to stop it (the holder, 2026-12-12; reproduced on Xvfb). Chrome
// tells the page on both edges, and so does this: hidden, the pointer has
// left; shown under the pointer, here is where it is.
void qtwebengine_view::recheck_use(std::function<void()> free) {
	if (!m_typed || !m_page)
		return;
	QPointer<qtwebengine_view> alive(this);
	const std::shared_ptr<bool> gone = static_cast<navigating_page *>(m_page)->gone;
	m_page->runJavaScript(QString::fromLatin1(k_unsent_script), QWebEngineScript::ApplicationWorld,
	                      [alive, gone, free](const QVariant &still) {
		// No answer at all, from a page that is busy, is not a "no".
		if ((gone && *gone) || !alive || !still.isValid() || still.toBool())
			return;
		alive->m_typed = false;
		if (free && !alive->in_use())
			free();
	});
}

bool qtwebengine_view::may_close() {
	if (!m_touched || !m_page || m_close_answer || discarded())
		return true;
	// The engine's own way: it runs the page's handler, asks through
	// `javaScriptConfirm` if that objects, and says the page may go with
	// `windowCloseRequested`.
	constexpr int k_answer_ms = 2000;   // of a page that hangs, which can be closed
	bool may = true, answered = false;
	QEventLoop wait;
	QTimer limit;
	limit.setSingleShot(true);
	QObject::connect(&limit, &QTimer::timeout, &wait, [&] {
		qInfo("close: %s does not answer, and is closed", qPrintable(url().host()));
		wait.quit();
	});
	m_close_answer = [&](bool yes) {
		if (answered)
			return;
		answered = true;
		may = yes;
		wait.quit();
	};
	QPointer<qtwebengine_view> alive(this);
	auto *page = static_cast<navigating_page *>(m_page);
	page->on_close_question = [&]() -> bool {
		limit.stop();
		const QString name = m_view->title().isEmpty() ? url().host() : m_view->title();
		QMessageBox box(QMessageBox::Question, tr("Close this page?"),
		                tr("\"%1\" says it has changes that are not saved.").arg(name), QMessageBox::NoButton,
		                m_view->window());
		box.setObjectName("unsaved_question");
		QPushButton *close = box.addButton(tr("Close Anyway"), QMessageBox::DestructiveRole);
		close->setObjectName("unsaved_close");
		QPushButton *stay = box.addButton(tr("Keep Open"), QMessageBox::RejectRole);
		stay->setObjectName("unsaved_keep");
		box.setDefaultButton(stay);
		box.setEscapeButton(stay);
		box.exec();
		const bool yes = box.clickedButton() == close;
		qInfo("close: a page with unsaved changes; %s", yes ? "closed anyway" : "kept");
		if (alive && alive->m_close_answer)
			alive->m_close_answer(yes);
		return yes;
	};
	// **Asked again until something answers**: straight after a page was kept
	// the engine drops the request, and silence closes a page (measured: a
	// third question within a moment of the second lost the text). One it has
	// taken is not disturbed by another.
	QTimer again;
	QObject::connect(&again, &QTimer::timeout, &wait, [&] {
		if (limit.isActive() && alive)
			m_page->triggerAction(QWebEnginePage::RequestClose);
	});
	again.start(300);
	limit.start(k_answer_ms);
	m_page->triggerAction(QWebEnginePage::RequestClose);
	if (!answered)
		wait.exec();
	if (alive) {
		m_close_answer = nullptr;
		page->on_close_question = nullptr;
	}
	return may;
}

bool qtwebengine_view::eventFilter(QObject *watched, QEvent *event) {
	// What somebody does to the page: the engine's widget under the view.
	if (watched != m_view) {
		if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::KeyPress)
			m_touched = true;
		const auto *w = qobject_cast<QWidget *>(watched);
		bool text = false;
		if (event->type() == QEvent::KeyPress) {
			const auto *key = static_cast<QKeyEvent *>(event);
			text = (!key->text().isEmpty() && key->text().at(0).isPrint()) || key->matches(QKeySequence::Paste);
		} else if (event->type() == QEvent::InputMethod) {
			text = !static_cast<QInputMethodEvent *>(event)->commitString().isEmpty();
		}
		// Into a box, and not a page's own keys: the engine takes text only
		// while the cursor is in one.
		if (text && w && w->inputMethodQuery(Qt::ImEnabled).toBool())
			m_typed = true;
	}
	if (watched == m_view && m_view &&
	    (event->type() == QEvent::Hide || event->type() == QEvent::Show)) {
		QWidget *input = m_view->focusProxy();
		if (input) {
			if (event->type() == QEvent::Hide) {
				QEvent leave(QEvent::Leave);
				QCoreApplication::sendEvent(input, &leave);
			} else {
				const QPoint at = input->mapFromGlobal(QCursor::pos());
				if (input->rect().contains(at) && input->isVisible() &&
				    QApplication::widgetAt(QCursor::pos()) == input) {
					QEnterEvent enter(at, input->mapTo(input->window(), at),
					                  QCursor::pos());
					QCoreApplication::sendEvent(input, &enter);
					QMouseEvent move(QEvent::MouseMove, at, input->mapTo(input->window(), at),
					                 QCursor::pos(), Qt::NoButton,
					                 QGuiApplication::mouseButtons(),
					                 QGuiApplication::keyboardModifiers());
					QCoreApplication::sendEvent(input, &move);
				}
			}
		}
	}
	return web_view_backend::eventFilter(watched, event);
}

QUrl qtwebengine_view::url() const {
	return m_view->url();
}

void qtwebengine_view::load(const QUrl &url) {
	m_view->setUrl(url);
}

// **Back while a page newly asked for is still loading stops it** (the
// holder, 2026-12-06: Back "misses/skips steps sometimes when loading is
// slow"). Chromium goes back from the last page shown and drops the one
// still coming, so at C, with D asked for and slow, Back landed on B --
// measured in test/live/try_back_forward. What the person means is to stay
// where they were, so the load is stopped and the page they asked from
// stays; the next Back goes on from there. A Back or Forward pressed while a
// history step is still loading counts as another step, as Chromium has it,
// and that is why the view remembers which kind of load it is in.
void qtwebengine_view::back() {
	if (m_new_page_loading) {
		m_new_page_loading = false;
		m_view->stop();
		return;
	}
	m_history_step_asked = true;
	m_view->triggerPageAction(QWebEnginePage::Back);
}

void qtwebengine_view::forward() {
	m_history_step_asked = true;
	m_view->triggerPageAction(QWebEnginePage::Forward);
}

void qtwebengine_view::reload() {
	m_history_step_asked = true;
	m_view->triggerPageAction(QWebEnginePage::Reload);
}

void qtwebengine_view::reload_bypass_cache() {
	m_history_step_asked = true;
	m_view->triggerPageAction(QWebEnginePage::ReloadAndBypassCache);
}

void qtwebengine_view::apply_script_setting() {
	m_page->settings()->setAttribute(
	  QWebEngineSettings::JavascriptEnabled,
	  m_local_document ? m_settings.local_scripts : m_settings.javascript);
}

void qtwebengine_view::apply_settings(const view_settings &s) {
	m_applied = s;
	m_settings = s;
	apply_script_setting();
	QWebEngineSettings *set = m_page->settings();
	set->setAttribute(QWebEngineSettings::AutoLoadImages, s.images);
	set->setAttribute(QWebEngineSettings::PlaybackRequiresUserGesture, !s.autoplay);
	set->setAttribute(QWebEngineSettings::JavascriptCanOpenWindows, s.popups);
	set->setAttribute(QWebEngineSettings::ShowScrollBars, s.scrollbars);
	set->setAttribute(QWebEngineSettings::WebRTCPublicInterfacesOnly, !s.webrtc_local);
	// Into every frame from the next document on; a page already open keeps
	// what it was created with, as its scripts already hold what they read.
	if (s.fingerprint_noise != m_noise_installed) {
		m_noise_installed = s.fingerprint_noise;
		if (s.fingerprint_noise)
			inject_main_world_script(QStringLiteral("hydra-fingerprint-noise"),
			                         fingerprint_noise::source(fingerprint_noise::run_secret()));
		else
			forget_script(QStringLiteral("hydra-fingerprint-noise"));
	}
	// **Not a per-page policy, so it is set here rather than plumbed through
	// view_settings.** Qt defaults this off, and with it off the engine refuses
	// `requestFullscreen()` before the shell is ever asked -- which is why a
	// site's own fullscreen button did nothing at all, on every page, with no
	// error anywhere. Whether the shell then *grants* a request is the shell's
	// decision and is made on the signal below; this only makes the request
	// reach it.
	set->setAttribute(QWebEngineSettings::FullScreenSupportEnabled, true);
	// **A site's Copy button, which did nothing.** Off by default in Qt, and
	// off it refuses `navigator.clipboard.writeText` even in a click, which is
	// how they all copy now. On, as measured in 6.10.2, it is what other
	// browsers do: a click may write, a page by itself may not, and reading
	// still asks the shield (project.md #clipboard-write).
	set->setAttribute(QWebEngineSettings::JavascriptCanAccessClipboard, true);
	// **The same shape as the line above, and it cost more.** Off by default, and
	// with it off a selection comes back from the engine as INVALID_STATE: the
	// picker opened, the choice was handed over, and the page got an error. That
	// read as a Qt defect for weeks. It decides nothing about any site: a request
	// still goes through the shield and the picker.
	set->setAttribute(QWebEngineSettings::ScreenCaptureEnabled, true);
	// **A PDF is shown, not silently saved.** Qt's built-in viewer needs
	// plugins on, and Qt defaults them off -- so every PDF opened in a tab
	// became a download into ~/Downloads while the tab stayed blank. Found on
	// a bank's e-invoice (`dcp.se/dip/View_invoice.action` through Nordea's
	// netbank), which "has probably never worked": it was in the downloads
	// folder all along. In Qt 6 the viewer is the only plugin there is, so
	// this enables nothing else. A response sent as an attachment is still a
	// download, which is the server's choice and the right one.
	set->setAttribute(QWebEngineSettings::PluginsEnabled, true);
	set->setAttribute(QWebEngineSettings::PdfViewerEnabled, true);
}

void qtwebengine_view::set_permission_decider(permission_decider fn) {
	m_decider = std::move(fn);
}

void qtwebengine_view::set_capture_chooser(capture_chooser fn) {
	m_capture_chooser = std::move(fn);
}


void qtwebengine_view::set_zoom_factor(double factor) {
	m_view->setZoomFactor(factor);
}

QByteArray qtwebengine_view::save_state() const {
	QByteArray blob;
	QDataStream ds(&blob, QIODevice::WriteOnly);
	ds << *m_view->history();
	return blob;
}

bool qtwebengine_view::restore_state(const QByteArray &blob) {
	QByteArray copy = blob;
	QDataStream ds(&copy, QIODevice::ReadOnly);
	ds >> *m_view->history();
	// **A history of nothing restores perfectly, and shows nothing.** That is
	// what a tab put to sleep during its first load leaves: no page is in it
	// until one has come, so quitting right after opening one brought it back
	// blank, its address forgotten by the view (2026-12-17). Said as a
	// failure, which the caller answers by loading the address.
	return ds.status() == QDataStream::Ok && m_view->history()->count() > 0;
}

// **Every injector replaces by name**, which is what its callers already
// assume and what `QWebEngineScriptCollection` does not do for them: it keeps
// every script inserted into it, so a second call with the same name leaves
// two scripts running on the next page and the loser is whichever was
// inserted first. `refresh_permissions_shim` learned that and did it locally;
// the two injectors beside it did not, and the media capture hook paid for it.
void qtwebengine_view::forget_script(const QString &name) {
	if (!m_page)
		return;
	for (const QWebEngineScript &old : m_page->scripts().find(name))
		m_page->scripts().remove(old);
}

void qtwebengine_view::remove_script(const QString &name) {
	forget_script(name);
}

void qtwebengine_view::run_probe(const QString &source,
                                  std::function<void(const QString &)> done) {
	m_page->runJavaScript(source, QWebEngineScript::ApplicationWorld,
	                      [done, gone = m_page_gone](const QVariant &v) {
		if (!*gone)
			done(v.toString());
	});
}

void qtwebengine_view::run_page_probe(const QString &source,
                                       std::function<void(const QString &)> done) {
	m_page->runJavaScript(source, QWebEngineScript::MainWorld,
	                      [done, gone = m_page_gone](const QVariant &v) {
		if (!*gone)
			done(v.toString());
	});
}

void qtwebengine_view::run_probe_in_frames(
    const QString &source, std::function<void(const QList<frame_answer> &)> done) {
	// Every frame, to a bound: a page of embeds can hold dozens, and each is
	// a script run. Breadth first, so the frames a person sees -- the top
	// document's own -- are asked before those nested inside them.
	static constexpr int k_max_frames = 32;
	QList<QWebEngineFrame> frames;
	QList<QWebEngineFrame> queue{ m_page->mainFrame() };
	while (!queue.isEmpty() && frames.size() < k_max_frames) {
		const QWebEngineFrame f = queue.takeFirst();
		if (!f.isValid())
			continue;
		frames << f;
		queue << f.children();
	}
	struct gather {
		QList<frame_answer> got;
		int  waiting = 0;
		bool sent    = false;
		std::function<void(const QList<frame_answer> &)> done;
	};
	auto g = std::make_shared<gather>();
	g->done    = std::move(done);
	g->waiting = int(frames.size());
	auto finish = [g] {
		if (g->sent)
			return;
		g->sent = true;
		std::stable_sort(g->got.begin(), g->got.end(),
		                 [](const frame_answer &a, const frame_answer &b) {
			return a.main && !b.main;
		});
		g->done(g->got);
	};
	if (frames.isEmpty()) {
		finish();
		return;
	}
	for (QWebEngineFrame &f : frames) {
		const QUrl at   = f.url();
		const bool main = f.isMainFrame();
		f.runJavaScript(source, QWebEngineScript::ApplicationWorld,
		                [g, at, main, finish, gone = m_page_gone](const QVariant &v) {
			if (*gone)
				return;
			g->got << frame_answer{ at, main, v.toString() };
			if (--g->waiting == 0)
				finish();
		});
	}
	// A frame that goes away while asked may never answer; what the others
	// said is still worth saying. On this view, so a closed view says nothing.
	QTimer::singleShot(4000, this, finish);
}

void qtwebengine_view::inject_script(const QString &name, const QString &source,
                                      bool subframes) {
	forget_script(name);
	QWebEngineScript s;
	s.setName(name);
	s.setSourceCode(source);
	// Document creation, so the script is in place before the page's own code
	// runs; and an isolated world so the page cannot read or rewrite it (sec 13.2).
	s.setInjectionPoint(QWebEngineScript::DocumentCreation);
	s.setWorldId(QWebEngineScript::ApplicationWorld);
	// Off by default: credentials and picked elements must not be reachable from
	// a third-party iframe. Where it is on, the script has to survive without a
	// bridge -- Qt installs `qt.webChannelTransport` in the main frame alone, so
	// a content script in a subframe has nothing to connect a QWebChannel to and
	// must talk to the top frame instead. Measured; see project.md.
	s.setRunsOnSubFrames(subframes);
	m_page->scripts().insert(s);
}

void qtwebengine_view::refresh_permissions_shim(const QUrl &origin) {
	if (!m_page || !m_capability_peek || origin.isEmpty())
		return;
	// **No operating-system gate on the desktop**, so the shield's answer is the
	// whole answer: what it says is what would happen. On Android the same
	// function has a second term, because Android can still refuse.
	auto word = [this, &origin](policy::feature f) {
		switch (m_capability_peek(origin, f)) {
			case policy::setting::allow: return QStringLiteral("granted");
			case policy::setting::block: return QStringLiteral("denied");
			default:                     return QStringLiteral("prompt");
		}
	};

	// Replaced rather than added to. `QWebEngineScriptCollection` keeps every
	// script inserted into it, so leaving the old one behind would mean two
	// overrides racing on the next page, and the loser would be whichever was
	// inserted first -- a per-site answer carried onto the wrong site.
	const QString name = QStringLiteral("hydra-permissions");
	forget_script(name);

	QWebEngineScript s;
	s.setName(name);
	s.setSourceCode(permissions_shim::source(word(policy::feature::camera),
	                                          word(policy::feature::microphone)) +
	                 permissions_shim::device_labels());
	s.setInjectionPoint(QWebEngineScript::DocumentCreation);
	s.setWorldId(QWebEngineScript::MainWorld);
	s.setRunsOnSubFrames(true);
	m_page->scripts().insert(s);
}

void qtwebengine_view::inject_main_world_script(const QString &name,
                                                 const QString &source) {
	forget_script(name);
	QWebEngineScript s;
	s.setName(name);
	s.setSourceCode(source);
	s.setInjectionPoint(QWebEngineScript::DocumentCreation);
	// MainWorld and every frame -- see the comment on the seam. Both are
	// required rather than convenient: an isolated world cannot wrap the page's
	// MediaSource, and on real sites the player lives in an iframe.
	s.setWorldId(QWebEngineScript::MainWorld);
	s.setRunsOnSubFrames(true);
	m_page->scripts().insert(s);
}

QString qtwebengine_view::page_title() const {
	return m_view ? m_view->title() : QString();
}

void qtwebengine_view::set_script_bridge(QObject *object, const QString &name) {
	if (!object) {
		m_page->setWebChannel(nullptr);
		return;
	}
	if (!m_channel)
		m_channel = new QWebChannel(this);
	m_channel->registerObject(name, object);
	// Same world the content script runs in, or the two cannot see each other.
	m_page->setWebChannel(m_channel, QWebEngineScript::ApplicationWorld);

	// qwebchannel.js ships with Qt as a resource; the page-side script needs it
	// before it can construct a QWebChannel. Inject it exactly once -- more than
	// one bridge object registers here, and a second copy of the transport
	// would run the whole setup twice in the same page.
	if (!m_channel_api_injected) {
		QFile api(":/qtwebchannel/qwebchannel.js");
		if (api.open(QIODevice::ReadOnly)) {
			inject_script("qwebchannel", QString::fromUtf8(api.readAll()));
			inject_script("hydra-channel", QString::fromUtf8(k_channel_bootstrap));
			m_channel_api_injected = true;
		}
	}
}

bool qtwebengine_view::can_go_back() const {
	return m_view && m_view->history()->canGoBack();
}

bool qtwebengine_view::can_go_forward() const {
	return m_view && m_view->history()->canGoForward();
}

// `fresh` is not passed to Qt, and does not need to be: `findText` restarts
// when the term differs from the last one and advances when it matches, which
// is the same distinction arrived at from the other side.
void qtwebengine_view::find_text(const QString &text, bool forward, bool fresh,
                                  bool case_sensitive) {
	Q_UNUSED(fresh)
	if (!m_view)
		return;
	QWebEnginePage::FindFlags flags;
	if (!forward)
		flags |= QWebEnginePage::FindBackward;
	if (case_sensitive)
		flags |= QWebEnginePage::FindCaseSensitively;
	m_view->findText(text, flags, [this](const QWebEngineFindTextResult &r) {
		emit find_result(r.numberOfMatches(), r.activeMatch());
	});
}

double qtwebengine_view::zoom_factor() const {
	return m_view ? m_view->zoomFactor() : 1.0;
}

void qtwebengine_view::stop() {
	if (m_view)
		m_view->stop();
}

// Tell the engine the page is no longer fullscreen. `ExitFullScreen` is the
// action Chromium fires for its own Esc handling, so the page sees exactly what
// it would have seen had the user pressed Esc inside it.
void qtwebengine_view::exit_fullscreen() {
	if (m_page)
		m_page->triggerAction(QWebEnginePage::ExitFullScreen);
}

bool qtwebengine_view::is_audible() const {
	return m_page && m_page->recentlyAudible();
}

bool qtwebengine_view::in_use() const {
	// The pause between two songs, or a lull in a call, is not the end of it.
	constexpr qint64 k_lull_ms = 60000;
	return m_capturing || m_typed || is_audible() || (m_heard.isValid() && m_heard.elapsed() < k_lull_ms);
}

void qtwebengine_view::inspect() {
	if (m_inspector) {
		m_inspector->raise();
		m_inspector->activateWindow();
		return;
	}
	// The tab's child, so that they end together, and a window all the same.
	// **On the engine's default profile, which keeps nothing**: the tools are
	// a page of the engine's own, and the site rules of ours are not for it.
	auto *tools = new QWebEngineView(m_view);
	tools->setWindowFlag(Qt::Window);
	tools->setAttribute(Qt::WA_DeleteOnClose);
	tools->setObjectName("developer_tools");
	tools->setPage(new QWebEnginePage(QWebEngineProfile::defaultProfile(), tools));
	tools->resize(1000, 640);
	const auto name = [this, tools] {
		const QString page = m_view->title().isEmpty() ? m_view->url().host() : m_view->title();
		tools->setWindowTitle(tr("Developer tools: %1").arg(page));
	};
	name();
	connect(m_view, &QWebEngineView::titleChanged, tools, name);
	tools->page()->setInspectedPage(m_view->page());
	// The close button the tools draw themselves.
	connect(tools->page(), &QWebEnginePage::windowCloseRequested, tools, &QWidget::close);
	m_inspector = tools;
	qInfo("developer tools: opened for %s", qPrintable(m_view->url().host()));
	tools->show();
}

bool qtwebengine_view::can_print() const {
	return m_view != nullptr;
}

// **The dialog is modal and the printing is not**, which is the trap here.
// `QWebEngineView::print` hands the job to the render process and returns
// immediately, so the QPrinter has to outlive the call: a stack one is
// destroyed while a spool is still reading it. It is heap-allocated and freed
// when `printFinished` says the job is over.
//
// **Freed by hand, because a QPrinter is not a QObject.** It derives from
// QPagedPaintDevice, so there is no `deleteLater` and no parent to own it --
// which the first version of this assumed both of, and the compiler said so.
// Deleting inside the handler is safe rather than merely convenient: the
// signal is what marks the engine finished with it.
//
// `Qt::SingleShotConnection` disconnects after the first emission, so a second
// print cannot re-enter this lambda and free a printer the first job is still
// using. Doing it by hand wanted a heap-allocated QMetaObject::Connection to
// disconnect itself from inside its own callback, which is a lifetime puzzle
// in exchange for nothing.
//
// The dialog runs first and synchronously, because a cancelled dialog must not
// start a job at all -- and cancelling is reported as a finish that produced
// nothing, since from the shell's side "you did not print" is one outcome
// however it was reached.
// **A print that dies with its view is still a print that did not happen.**
// The shell turns `print_finished` into "Printed." or "Nothing was printed.",
// and without this the second sentence is the one nobody gets: the waiting
// connection is disconnected rather than delivered, so a tab suspended by the
// live-view cap while printing takes the paper *and* the report with it.
//
// Emitted from this body rather than left to `~QObject`, which is what makes
// it work: connections are still live until the base destructor runs.
qtwebengine_view::~qtwebengine_view() {
	if (m_printing)
		emit print_finished(false);
}

void qtwebengine_view::print() {
	if (!m_view)
		return;
	// A page that calls window.print() twice, or calls it while the dialog is
	// already up, must not get two print runs: Qt drops the second with a
	// warning and the first one's `printFinished` then answers for both.
	if (m_printing)
		return;

	// **Held by this object, not by the lambda.** The waiting connection is
	// made with `this` as its context, so a view destroyed mid-print never
	// delivers `printFinished` and the `delete` that used to live in the
	// lambda never ran. That is not a theoretical death: the live-view cap
	// suspends the least recently used tab, and a tab stops being current the
	// moment somebody switches away from it while it prints.
	m_printer = std::make_unique<QPrinter>(QPrinter::HighResolution);
	QPrintDialog dialog(m_printer.get(), m_view);
	dialog.setWindowTitle("Print Page");
	if (dialog.exec() != QDialog::Accepted) {
		m_printer.reset();
		emit print_finished(false);
		return;
	}

	m_printing = true;
	connect(m_view, &QWebEngineView::printFinished, this,
	         [this](bool ok) {
		m_printing = false;
		m_printer.reset();
		emit print_finished(ok);
	}, Qt::SingleShotConnection);
	m_view->print(m_printer.get());
}

void qtwebengine_view::set_muted(bool muted) {
	if (m_page)
		m_page->setAudioMuted(muted);
}

bool qtwebengine_view::is_muted() const {
	return m_page && m_page->isAudioMuted();
}

// The page is what carries audio, so a backend with a page can always mute.
bool qtwebengine_view::can_mute() const {
	return m_page != nullptr;
}

// SavePage triggers a download the profile's downloadRequested handler
// receives -- named, placed in the downloads folder and noted -- exactly like
// any other download, so the save shares that whole path rather than owning a
// chooser. The default format is a single MHTML file.
void qtwebengine_view::save_page() {
	if (m_page)
		m_page->triggerAction(QWebEnginePage::SavePage);
}

void qtwebengine_view::show_html(const QString &html, const QUrl &base) {
	// `setHtml` goes through a data url with `base` as the address Chromium
	// shows and keeps in history, which is the property the seam promises.
	// Its own limit is 2 MB of encoded data; the extractor stops well short.
	if (m_view)
		m_view->setHtml(html, base);
}

bool qtwebengine_view::can_save_page() const {
	return m_page != nullptr;
}

void qtwebengine_view::set_authenticator(authenticator fn) {
	m_authenticator = std::move(fn);
}

void qtwebengine_view::set_navigation_decider(navigation_decider fn) {
	if (m_nav_page)
		m_nav_page->decider = std::move(fn);
}

void qtwebengine_view::set_proxy_authenticator(proxy_authenticator fn) {
	m_proxy_authenticator = std::move(fn);
}

void qtwebengine_view::set_certificate_chooser(certificate_chooser fn) {
	m_certificate_chooser = std::move(fn);
}

// **The resource diet, per page.** A page's interceptor "is called after any
// interceptors on the profile" (Qt's QWebEnginePage::setUrlRequestInterceptor
// documentation) -- after the request filter -- so everything the filter
// refuses stays refused, and this only refuses more, for this page.
// The kinds are read on whichever thread the engine calls from, hence atomic.
class diet_interceptor : public QWebEngineUrlRequestInterceptor {
public:
	using QWebEngineUrlRequestInterceptor::QWebEngineUrlRequestInterceptor;
	std::atomic<int> kinds{ 0 };
	std::atomic<int> refused{ 0 };

	void interceptRequest(QWebEngineUrlRequestInfo &info) override {
		const int k = kinds.load();
		if (!k)
			return;
		bool refuse = false;
		switch (info.resourceType()) {
			case QWebEngineUrlRequestInfo::ResourceTypeImage:
			case QWebEngineUrlRequestInfo::ResourceTypeFavicon:
				refuse = k & web_view_backend::diet_images;
				break;
			case QWebEngineUrlRequestInfo::ResourceTypeFontResource:
				refuse = k & web_view_backend::diet_fonts;
				break;
			case QWebEngineUrlRequestInfo::ResourceTypeMedia:
				refuse = k & web_view_backend::diet_media;
				break;
			default:
				break;
		}
		if (refuse) {
			info.block(true);
			refused.fetch_add(1);
		}
	}
};

void qtwebengine_view::set_resource_diet(int kinds) {
	if (!m_diet) {
		if (!kinds)
			return;
		m_diet = new diet_interceptor(this);
		m_page->setUrlRequestInterceptor(m_diet);
	}
	m_diet->kinds.store(kinds);
}

int qtwebengine_view::resource_diet() const {
	return m_diet ? m_diet->kinds.load() : 0;
}

void qtwebengine_view::set_background_active(bool on) {
	// QWebEnginePage's `visible` is the Page Lifecycle API's notion, separate
	// from the widget's: set, the renderer runs as for a shown tab.
	m_page->setVisible(on);
	if (on)
		m_page->setLifecycleState(QWebEnginePage::LifecycleState::Active);
}

void qtwebengine_view::set_discarded(bool on) {
	if (on) {
		// The engine refuses to discard a page it counts as visible.
		m_page->setVisible(false);
		m_page->setLifecycleState(QWebEnginePage::LifecycleState::Discarded);
	} else {
		m_page->setLifecycleState(QWebEnginePage::LifecycleState::Active);
	}
}

bool qtwebengine_view::discarded() const {
	return m_page->lifecycleState() == QWebEnginePage::LifecycleState::Discarded;
}
