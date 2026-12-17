#include "keepass.h"

#include "autofill_controller.h"
#include "autofill_script.h"
#include "credential_store.h"
#include "keepass_bridge.h"
#include "keepass_window.h"
#include "main_window.h"
#include "settings_dialog.h"
#include "settings_ui.h"
#include "vault.h"
#include "vault_window.h"
#include "web_view_backend.h"

#include <QAction>
#include <QCheckBox>
#include <QInputDialog>
#include <QMenu>
#include <QMessageBox>
#include <QStatusBar>
#include <QThreadPool>
#include <QToolBar>
#include <QUrl>
#include <QVBoxLayout>

using namespace settings_ui;

// Passwords from KeePassXC (Kconfig KEEPASS): everything the window did for
// it, moved here whole. What this needs of the window -- its status bar, the
// view in front, the policy engine -- it reaches as a friend.

static_assert(autofill_controller::k_https_only_default ==
                  settings_store::k_autofill_https_only_default,
              "the stored setting and the controller must agree on the default");

keepass_window::keepass_window(main_window *window)
    : QObject(window), m_window(window) {
	m_bridge = new keepass_bridge(this);
	m_vault  = new vault(this);
	connect(m_bridge, &keepass_bridge::associated_changed, this,
	         [this](bool ok, const QString &msg) {
		m_verified = ok;
		qInfo("keepass: the pairing %s (%s)", ok ? "is accepted" : "is not accepted",
		      m_bridge->pairing_refused() ? "KeePassXC refused it" : "no refusal");
		// Long enough to read when it carries a reason, as the one that the
		// pairing will not be kept does; six seconds was not (2026-11-12).
		say(tr("KeePassXC: %1").arg(msg), msg.size() > 60 ? 20000 : 6000);
		if (!ok && m_bridge->pairing_refused() && m_ask) {
			qInfo("keepass: refused, and somebody is here to answer: asking to pair again");
			m_ask = false;
			ask_to_pair();
			return;
		}
		settled();
	});
	// Once, here, and not per press: a start that never reached KeePassXC would
	// leave one behind each time, and the next success would run them all.
	connect(m_bridge, &keepass_bridge::ready, this, [this] {
		qInfo("keepass: connected to KeePassXC's socket");
		if (m_bridge->restore_pairing() || m_bridge->associated())
			m_bridge->test_association();
		else if (m_ask)
			ask_to_pair();
		else
			settled();
	});
	connect(m_bridge, &keepass_bridge::error, this, [this](const QString &msg) {
		m_verified = false;
		qWarning("keepass: KeePassXC said: %s", qPrintable(msg));
		say(tr("KeePassXC: %1").arg(msg), 8000);
	});
}

void keepass_window::say(const QString &text, int ms) {
	m_window->m_status->showMessage(text, ms);
}

void keepass_window::add_key(QToolBar *bar, const QIcon &icon) {
#ifdef Q_OS_ANDROID
	// **No page is filled on a phone**: there the bridge to a page's script
	// is the page's own to call, where the desktop's is in a world of its
	// own, and the platform's autofill is the way (#vault-file).
	Q_UNUSED(bar);
	Q_UNUSED(icon);
	return;
#endif
	// sec 13.2 asks for a key icon in the field or the toolbar, and now there is
	// one. This was a *text* action, on the argument that inventing a glyph for
	// one affordance would make it the odd one out -- true, and answered by not
	// inventing one: `dialog-password` is a standard freedesktop name that every
	// icon theme ships, so the key is the desktop's key, drawn to match the
	// arrows beside it.
	//
	// If a theme has neither name the icon comes back null and the action keeps
	// its word, which is what the whole toolbar did until today. An icon-only
	// button with nothing behind it would be worse than the text ever was.
	m_key = bar->addAction(tr("Key"));
	m_key->setIcon(icon);
	// An icon needs this in a way a word did not: with the label gone, the
	// tooltip is the only thing that says what the button is.
	m_key->setToolTip(tr("Fill a saved password"));
	m_key->setStatusTip(tr("Fill this site's login from KeePassXC or the open KeePass file"));
	// **Permanent, and disabled until this page has a login to fill.**
	//
	// It used to appear only when a page raised a form, which made the feature
	// invisible until the moment it was needed -- and something that appears
	// without being asked for is read as a notification rather than as a
	// control somebody can look for. A button that is always in the same place
	// can be found, and its enabled state answers "does this page have a login
	// at all" without anybody having to click.
	//
	// Disabled rather than live-and-explaining, because the honest failure
	// here is silence: with no fields on the page a fill has nothing to write,
	// so a live button would query the vault, offer a picker, and then appear
	// to do nothing. `blocked_reason` has no case for it and should not grow
	// one -- the page either has a form or it does not, and that is knowable
	// here without asking anybody.
	//
	// It also means a click is only possible when there is something to fill,
	// so the automatic request the page script makes on load
	// (`passwordFields().length` in `autofill_script.h`) is the only thing that
	// ever enables it. Nothing has to tell a manual click apart from a
	// detected form, because the disabled state makes the first impossible.
	reset_key();
	connect(m_key, &QAction::triggered, this, [this] {
		// Ask again, through the whole gate. Cheaper designs were available --
		// re-opening the last picker, or caching the entries -- and both mean
		// holding credentials for longer than the fill that asked for them.
		// Re-asking costs one round trip to a local socket and keeps sec 13.3.
		// Somebody whose passwords are in a file and not in KeePassXC: the
		// file is locked, and this is where they would be asked for.
		if (vault::supported() && m_vault->now() == vault::state::closed && !vault_window::last_path().isEmpty() &&
		    !m_bridge->associated() && (credential_store::answered() < 0 || !keepass_bridge::pairing_is_stored())) {
			show_vault();
			return;
		}
		if (autofill_controller *af = current_autofill()) {
			m_asked = af;
			af->fill_for_person();
		}
	});
}

void keepass_window::show_vault() {
	if (!m_vault_window) {
		m_vault_window = new vault_window(m_vault, m_window);
		connect(m_vault_window, &vault_window::opened, this, [this] {
			// The form in front, if there is one, was waiting for this.
			if (autofill_controller *af = current_autofill(); af && m_form_seen) {
				m_asked = af;
				af->request_credentials(af->page_origin());
			}
		});
	}
	m_vault->refresh();
	m_vault_window->show();
	m_vault_window->raise();
	m_vault_window->activateWindow();
}

void keepass_window::add_menu(QMenu *tools_menu) {
	// A file opened here first, then everything KeePassXC in the order a
	// person meets it: pair, use, unpair.
#ifdef Q_OS_ANDROID
	// The file alone: KeePassXC itself is a desktop's.
	QAction *only = tools_menu->addAction(tr("KeePass F&ile..."), this, &keepass_window::show_vault);
	only->setObjectName("keepass_file");
	only->setEnabled(vault::supported());
	return;
#endif
	QMenu *pw_menu = tools_menu->addMenu(tr("&Passwords"));
	QAction *file = pw_menu->addAction(tr("KeePass F&ile..."), this, &keepass_window::show_vault);
	file->setObjectName("keepass_file");
	file->setEnabled(vault::supported());
	file->setStatusTip(vault::supported()
	                     ? tr("Open a .kdbx password file here, without KeePassXC, or make one")
	                     : tr("This build lacks what opening a KeePass file takes"));
	pw_menu->addSeparator();
	QAction *kp = pw_menu->addAction(tr("&Connect to KeePassXC…"), this,
	                                  &keepass_window::toggle);
	kp->setObjectName("keepass_connect");
	kp->setStatusTip(keepass_bridge::supported()
	                     ? tr("Pair with a running KeePassXC for autofill")
	                     : keepass_bridge::unavailable_reason());
	kp->setEnabled(keepass_bridge::supported());
	m_connect = kp;
	// **What state it is in, each time the menu opens.** The entry read
	// "Connect to KeePassXC" whatever had happened, and the only sign of a
	// pairing was a status line gone in six seconds: the holder connected,
	// 2026-11-12, and could not tell. Asked when the menu opens, so it is
	// never a copy of the state from when the menu was built.
	connect(pw_menu, &QMenu::aboutToShow, this, &keepass_window::refresh_menu);
	// Generating is triggered from here rather than from the page. A page could
	// be given a way to ask, and then a page could ask unprompted -- and a
	// browser that hands out passwords because a script requested one is a
	// browser with a new attack surface for no benefit. The shell asks, and the
	// injected script puts the answer in the field that wanted it.
	//
	// **KeePassXC answers with a window of its own, not with a password.**
	// From 2.7 its generator opens on its side and the reply comes only once
	// somebody presses Apply Password there (measured against 2.7.10 in the
	// hull rig, where nothing came back until the rig pressed it). So the
	// status bar says where the next step is, or the menu reads as having
	// done nothing. Said BEFORE asking, so a refusal -- which the controller
	// reports at once, through the status bar too -- replaces it rather than
	// being replaced by it.
	QAction *kpg = pw_menu->addAction(tr("&Generate Password"), this, [this] {
		if (autofill_controller *af = current_autofill()) {
			if (!m_vault->is_open())
				say(tr("Choose a password in KeePassXC's generator "
				       "and press Apply Password there."), 15000);
			m_asked = af;
			af->request_generated_password(af->page_origin());
		}
	});
	kpg->setStatusTip(tr("Put a new password, from the open KeePass file's generator or "
	                     "KeePassXC's, in this page's new-password field"));
	kpg->setEnabled(keepass_bridge::supported());
	pw_menu->addSeparator();
	// A pairing that is kept between runs has to be removable between runs, and
	// from here rather than from a keyring editor. It is the user's record of
	// having let this program at their vault; storing it silently and offering
	// no way back would be the wrong half of the feature to build.
	QAction *kpf = pw_menu->addAction(tr("&Forget Pairing"), this,
	                                   &keepass_window::forget_pairing);
	// **Nothing asked of the keyring here.** Both questions -- is there a
	// keyring, is a pairing kept in it -- are blocking calls on the session
	// bus, and with no Secret Service running the bus first tries to start
	// one: on a fresh profile the window took 23 s to appear (2026-12-11,
	// a new user's first start). The menu asks when it opens
	// (refresh_keepass_menu), which is when the answer is read.
	kpf->setStatusTip(tr("Remove the stored pairing; KeePassXC will ask "
	                     "again next time"));
	kpf->setEnabled(keepass_bridge::supported());
	m_forget = kpf;
	// And the keyring asked once now, off this thread, so the menu's first
	// opening finds the answer kept rather than waiting on the bus itself.
	// A second asker waits for this one (the answer is a function-local
	// static, whose initialisation C++ makes thread-safe).
	QThreadPool::globalInstance()->start([] { credential_store::available(); });
}

void keepass_window::view_made(web_view_backend *view, const QString &address) {
#ifdef Q_OS_ANDROID
	Q_UNUSED(view);
	Q_UNUSED(address);
	return;
#endif
	// Autofill plumbing (architecture doc sec 13.2): the content script runs
	// in an isolated world and talks to a bridge object the shell owns.
	// The page never sets its own origin -- the shell does, on navigation.
	//
	// **One controller per view, because one shared one delivered a filled
	// credential to every open tab.** Its `credentials_ready` signal was
	// registered in every view's QWebChannel, and a QWebChannel publishes a
	// shared object's signal to every channel with a subscriber -- so a
	// password filled on the focused tab reached every other tab's script.
	// Confirmed on device; see project.md. Per view, the signal is on this
	// view's own object and reaches only this view's channel. The shared
	// keepass_bridge is still one, and tags are unique across controllers
	// (a static counter) so a reply reaches the view that asked.
	auto *autofill = new autofill_controller(m_bridge, m_window->m_policy, view);
	autofill->set_https_only(settings_store::autofill_https_only());
	autofill->set_page_origin(
	  QUrl::fromUserInput(address).adjusted(
	    QUrl::RemovePath | QUrl::RemoveQuery |
	    QUrl::RemoveFragment).toString());
	autofill->set_vault(m_vault);
	wire(autofill);
	view->set_script_bridge(autofill, "hydraAutofill");
	view->inject_script("hydra-autofill",
	                     QString::fromUtf8(autofill_script::source()));
	// This view's own autofill origin, and the current HTTPS-only setting,
	// on every navigation, so a fill asked for after a same-tab navigation
	// is gated for where the tab actually is now.
	connect(view, &web_view_backend::url_changed, autofill, [autofill](const QUrl &u) {
		autofill->set_page_origin(
		  u.adjusted(QUrl::RemovePath | QUrl::RemoveQuery |
		              QUrl::RemoveFragment).toString());
		autofill->set_https_only(settings_store::autofill_https_only());
	});
}

void keepass_window::settings_changed() {
	// A live controller configured from the old value, and the dialog is the
	// one place that can change it. Without this the setting would take
	// effect on the next launch, which for a control about where a password
	// may be typed is the wrong kind of surprise in both directions. The
	// current view's controller now; the others re-read on their next
	// navigation.
	if (autofill_controller *af = current_autofill())
		af->set_https_only(settings_store::autofill_https_only());
}

void keepass_window::toggle() {
	if (!keepass_bridge::supported()) {
		// The reason, not a guess at it: on a desktop without libsodium the
		// answer is to install it, and on Android there is nothing to install.
		say(keepass_bridge::unavailable_reason(), 8000);
		return;
	}
	link(/*ask=*/true, {});
}

// **Connect and the key share one way up**, since a connection does not outlive
// the program and a pairing does. `ask` is whether a person is here to answer
// KeePassXC's window: Connect is, and a page's login form is not, so a form can
// bring back a pairing but never ask for a new one.
//
// A stored pairing is tested rather than re-created, so nobody is asked to
// confirm on every launch (sec 13.1). A refused one is asked for again.
void keepass_window::link(bool ask, std::function<void()> then) {
	const bool running = bool(m_then);
	m_ask = m_ask || ask;
	m_then = [earlier = m_then, then] {
		if (earlier)
			earlier();
		if (then)
			then();
	};
	if (running) {
		qDebug("keepass: a link is already under way; this one waits on it");
		return;
	}
	if (m_bridge->connected()) {
		if (m_bridge->associated())
			m_bridge->test_association();
		else if (m_ask)
			ask_to_pair();
		else
			settled();
		return;
	}
	if (ask)
		say(tr("Connecting to KeePassXC…"), 4000);
	m_bridge->start();
	if (!m_bridge->connected()) {
		qInfo("keepass: KeePassXC's socket did not open (%s asked); forms will not try for 30 s",
		      ask ? "a person" : "a login form");
		m_failed.restart();
		m_then = nullptr;
		m_ask  = false;
	}
}

void keepass_window::settled() {
	const std::function<void()> then = std::move(m_then);
	m_then = nullptr;
	m_ask  = false;
	if (then)
		then();
}

// For a login form. Only where there is a pairing to bring back, or a browser
// that has never met KeePassXC would look for it on every form, and not again
// for a while after failing, or it would say so on every form as well.
bool keepass_window::link_for_form(std::function<void()> then) {
	if (!keepass_bridge::supported())
		return false;
	if (m_failed.isValid() && m_failed.elapsed() < 30000) {
		qDebug("keepass: a login form asked %lld ms after a failed link; not trying yet",
		       qint64(m_failed.elapsed()));
		return false;
	}
	// A keyring that has not answered yet is not asked here, on every login
	// form, in the window's thread: no pairing is assumed this time.
	if (!m_bridge->connected() && !m_bridge->associated() &&
	    (credential_store::answered() < 0 || !keepass_bridge::pairing_is_stored()))
		return false;
	link(/*ask=*/false, std::move(then));
	return true;
}

// **KeePassXC answers a pairing with a window of its own**, like its
// generator: it asks the person to name this connection and allow it. Said
// on the status bar first, so the request does not read as having done
// nothing while the answer waits in another program.
void keepass_window::ask_to_pair() {
	say(tr("KeePassXC is asking whether to allow this browser: "
	       "name the connection there and press Save."), 20000);
	m_bridge->associate();
}

void keepass_window::refresh_menu() {
	if (!m_connect || !keepass_bridge::supported())
		return;
	// **Not while the keyring has not answered**: asking would freeze the
	// menu on the bus for as long as the answer takes, 25 s with no Secret
	// Service running. Neutral entries until then; the next opening has it.
	if (credential_store::answered() < 0) {
		const bool live = m_bridge && m_bridge->connected() && m_bridge->associated() &&
		                  m_verified;
		m_connect->setCheckable(true);
		m_connect->setChecked(live);
		m_connect->setText(keepass_bridge::menu_label(
		    live, m_bridge && m_bridge->associated(), true,
		    m_bridge ? m_bridge->association_id() : QString()));
		m_connect->setStatusTip(tr(
		    "Pair with a running KeePassXC for autofill (still asking the keyring "
		    "whether the pairing can be kept)"));
		if (m_forget)
			m_forget->setEnabled(true);
		return;
	}
	const bool stored = keepass_bridge::pairing_is_stored();
	const bool live   = m_bridge && m_bridge->connected() &&
	                    m_bridge->associated() && m_verified;
	const QString name = m_bridge ? m_bridge->association_id() : QString();
	// Checked and named while it works; pressing it again only re-tests,
	// which is harmless and is what somebody wondering would want.
	const bool keepable = credential_store::available();
	m_connect->setCheckable(true);
	m_connect->setChecked(live);
	m_connect->setText(keepass_bridge::menu_label(
	    live, stored || (m_bridge && m_bridge->associated()), keepable, name));
	// Where it cannot be kept, why, from libsecret's own words: a session
	// whose message bus has gone looks exactly like a working one otherwise.
	m_connect->setStatusTip(!keepable
	  ? credential_store::unavailable_reason()
	  : live ? tr("Paired and answering; choose it to check again")
	         : tr("Pair with a running KeePassXC for autofill"));
	if (m_forget) {
		m_forget->setEnabled(stored);
		m_forget->setStatusTip(keepable
		  ? tr("Remove the stored pairing; KeePassXC will ask again next time")
		  : credential_store::unavailable_reason());
	}
}

void keepass_window::forget_pairing() {
	if (!keepass_bridge::pairing_is_stored()) {
		say(credential_store::available()
		                          ? tr("No stored KeePassXC pairing.")
		                          : credential_store::unavailable_reason(),
		                      6000);
		return;
	}
	// Confirmed, because the cost of undoing it is the one step that needs a
	// human at the KeePassXC end -- this is cheap to click and not cheap to
	// reverse.
	if (QMessageBox::question(
	        m_window, tr("Forget KeePassXC pairing"),
	        tr("Remove the stored pairing?\n\nKeePassXC will ask you to confirm a "
	           "new connection the next time this browser asks for a password. "
	           "Nothing in your vault is changed.")) != QMessageBox::Yes)
		return;
	const bool gone = m_bridge->forget_pairing();
	qInfo("keepass: forgetting the stored pairing %s", gone ? "succeeded" : "failed");
	say(gone ? tr("KeePassXC pairing forgotten.")
	         : tr("Could not remove the stored pairing."),
	    6000);
}

autofill_controller *keepass_window::current_autofill() const {
	web_view_backend *v = m_window->current_view();
	return v ? v->findChild<autofill_controller *>() : nullptr;
}

// A per-view autofill controller's window-level signals, connected to the
// window. These are what the constructor connected to the single shared
// controller before it became per-view; the difference is that `credentials_ready`
// and `generated_password` are NOT here -- those go to the page, on this
// controller's own object and so its own view's channel, which is the fix.
// The captured `c` is the controller that raised each signal, so `choose` and
// `confirm_save` answer the one that asked; the picker and the prompt are
// modal and shown synchronously, so `c` is still the right one when they
// return.
void keepass_window::wire(autofill_controller *c) {
	c->set_link_helper([this](std::function<void()> then) {
		return link_for_form(std::move(then));
	});
	connect(c, &autofill_controller::choice_needed, this,
	         [this, c](const QStringList &labels) {
		bool ok = false;
		const QString pick = QInputDialog::getItem(
		    m_window, tr("Which login?"),
		    tr("More than one login is stored for this site:"), labels, 0,
		    /*editable=*/false, &ok);
		c->choose(ok ? labels.indexOf(pick) : -1);
	});
	// The key states below are the CURRENT view's: a background tab whose
	// script asks must not repaint the key for the tab in front. The dialogs
	// above and below are per-controller because they answer a specific
	// controller and are modal.
	connect(c, &autofill_controller::requested, this, [this, c] {
		if (c != current_autofill() || !m_key)
			return;
		m_form_seen = true;
		m_key->setEnabled(true);
		m_key->setText(tr("Key"));
		m_key->setToolTip(tr("This page has a login form. Click to fill it "
		                     "with a saved login."));
	});
	connect(c, &autofill_controller::refused, this,
	         [this, c](const QString &why) {
		if (c != current_autofill())
			return;
		if (m_key) {
			m_key->setEnabled(true);
			m_key->setText(tr("Key ✕"));
			m_key->setToolTip(why);
		}
		// **On the status bar only when somebody asked.** A page asks by
		// itself on load, so this used to flash on every login page -- "KeePassXC
		// is not connected" for everybody who does not use it, and on Android,
		// where there is nothing to connect to. The key carries it either way.
		if (c == m_asked) {
			m_asked = nullptr;
			say(why, 6000);
		}
	});
	connect(c, &autofill_controller::save_offered, this,
	         [this, c](const QString &login, const QString &host, const QString &where) {
		const QString who = login.isEmpty() ? tr("this login")
		                                     : login;
		const bool yes = QMessageBox::question(
		    m_window, tr("Save Password?"),
		    tr("Save the password for %1 at %2 to %3?")
		      .arg(who, host, where)) ==
		    QMessageBox::Yes;
		c->confirm_save(yes);
	});
	connect(c, &autofill_controller::unlock_wanted, this, &keepass_window::show_vault);
	// Only to retire the "press Apply Password there" line; the password
	// itself goes to the page on the controller's own channel, as above.
	connect(c, &autofill_controller::generated_password, this,
	         [this, c](const QString &) {
		if (c == m_asked)
			m_asked = nullptr;
		if (c == current_autofill())
			say(tr("The new password is in the new-password field."), 6000);
	});
	connect(c, &autofill_controller::save_finished, this,
	         [this](bool, const QString &message) {
		say(message, 6000);
	});
	connect(c, &autofill_controller::credentials_ready, this,
	         [this, c](const QString &) {
		if (c == m_asked)
			m_asked = nullptr;
		if (c != current_autofill() || !m_key)
			return;
		m_key->setEnabled(true);
		m_key->setText(tr("Key ✓"));
		m_key->setToolTip(tr("Filled with a saved login. Click to fill again."));
	});
}

// The key's resting state: on the toolbar, greyed, saying why.
//
// One function so that creation and every navigation cannot drift apart. They
// did not have to agree while the button was hidden -- absent is absent -- and
// the moment it became permanent, two places had to describe the same state in
// the same words.
void keepass_window::reset_key() {
	if (!m_key)
		return;
	m_form_seen = false;
	m_key->setText(tr("Key"));
	// The platform's answer outranks the page's: where KeePassXC cannot be
	// reached at all, saying "no login form on this page" would send somebody
	// looking at the wrong thing.
	if (!keepass_bridge::supported()) {
		m_key->setEnabled(false);
		m_key->setToolTip(keepass_bridge::unavailable_reason());
		return;
	}
	m_key->setEnabled(false);
	m_key->setToolTip(tr("No login form on this page. This fills saved "
	                     "logins, from KeePassXC or an open KeePass file, when "
	                     "there is one."));
}

keepass_window *keepass_attach(main_window *window) {
	return new keepass_window(window);
}

void keepass_add_key(keepass_window *keepass, QToolBar *bar, const QIcon &icon) {
	if (keepass)
		keepass->add_key(bar, icon);
}

void keepass_add_menu(keepass_window *keepass, QMenu *tools_menu) {
	if (keepass)
		keepass->add_menu(tools_menu);
}

void keepass_view_made(keepass_window *keepass, web_view_backend *view,
                       const QString &address) {
	if (keepass)
		keepass->view_made(view, address);
}

void keepass_page_changed(keepass_window *keepass) {
	if (keepass)
		keepass->reset_key();
}

void keepass_settings_changed(keepass_window *keepass) {
	if (keepass)
		keepass->settings_changed();
}

QWidget *keepass_settings_rows(QWidget *page, QCheckBox **https_only) {
	const auto tr = [](const char *text) { return keepass_window::tr(text); };
	auto *rows = new QWidget(page);
	auto *v = new QVBoxLayout(rows);
	v->setContentsMargins(0, 0, 0, 0);
	// **The switch the autofill feature's own description already promised.**
	// `policy.cpp` says autofill is "limited to HTTPS pages unless that
	// requirement is turned off", and until this there was nothing to turn it
	// off with: `autofill_controller::set_https_only` existed and its only
	// caller in the tree was a test.
	//
	// On the privacy page rather than beside the permission tri-states,
	// because it is not a per-site answer -- it is one rule about where a
	// password may be typed at all, and the tri-state for autofill governs
	// *whether*, not *where*.
	v->addWidget(section_heading(tr("Autofill"), rows));
	auto *box = new QCheckBox(rows);
	box->setObjectName("autofill_https_only");
	v->addWidget(settings_row(
	  tr("Only fill passwords on HTTPS pages"),
	  tr("Filling a saved password into a page served over plain HTTP puts it on "
	     "the wire, where anything between you and the site can read it. Turn "
	     "this off only for something like a printer or a router on your own "
	     "network that offers no HTTPS at all."),
	  box, rows));
	*https_only = box;
	return rows;
}
