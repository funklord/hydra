#include "model_tally.h"
#include "touch_scroll.h"
#include "settings_dialog.h"
#include "claude_provider.h"
#include "download_manager.h"
#include "download_route.h"
#include "flow_layout.h"
#include "autofill_controller.h"
#include "main_window.h"
#include "model_picker_dialog.h"
#include "ollama_provider.h"
#include "player_launcher.h"
#include "ytdlp_resolver.h"
#include "ytdlp_updater.h"
#include "torrent_download_source.h"
#include "web_view_factory.h"

#include <QHeaderView>
#include <QTimer>
#include <QAbstractButton>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFont>
#include <QFrame>
#include <QPalette>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QAbstractButton>
#include <QCheckBox>
#include <QComboBox>
#include <QResizeEvent>
#include <QFormLayout>
#include <QGroupBox>
#include <QLocale>
#include <QInputDialog>
#include <QTreeWidget>
#include <QPushButton>
#include "filter_list.h"
#include "consent_blocker.h"

#include <QClipboard>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QMessageBox>
#include <QGuiApplication>
#include <QListWidget>
#include <QMouseEvent>
#include <QPointer>
#include <QStackedWidget>
#include "policy_engine.h"
#include "settings_bundle.h"
#include "theme.h"
#include <QHBoxLayout>
#include <QScreen>
#include <QFrame>
#include <QPalette>
#include <QFont>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QSettings>
#include <QSpinBox>
#include <QTabWidget>
#include <QVBoxLayout>

namespace {

QSettings open_settings() {
	// Explicit scope rather than relying on application metadata, so where this
	// lands does not change if the app or organisation name is ever edited.
	return QSettings(QSettings::IniFormat, QSettings::UserScope, "hydra", "hydra");
}

// **The kiosk group was written somewhere else, by nobody's decision.**
// `kiosk()` and `set_kiosk()` used a default-constructed `QSettings` while
// every other accessor here went through `open_settings()`. Nothing sets an
// organisation name, so the default constructor resolves to
// `<config>/Unknown Organization/Hydra.conf` -- measured on this machine, where
// that file exists and holds exactly the nine keys `set_kiosk` writes, while
// `<config>/hydra/hydra.ini` holds every other setting and no `[kiosk]` group
// at all.
//
// Two things about it are worth writing down, because both are the opposite of
// what the symptom suggests:
//
//   * **It worked.** The file is there and reads come back correct. The defect
//     is the location, not a failure -- so a fix that just moved the accessor
//     would silently strand a working configuration.
//   * **`status()` is `AccessError` on that object, before and after a
//     successful read.** So a migration that gated on the status would refuse
//     to migrate exactly the case it exists for. It gates on there being keys.
//
// Carried over rather than reset, once, on the first read that finds the new
// location empty. A kiosk configuration is somebody's deployment -- a home url,
// a design size, possibly `allowEscape=false` on a screen with no keyboard --
// and losing it silently costs more than a few lines here. The old file is left
// where it is: it is not ours to delete, it is harmless once nothing reads it,
// and leaving it means an operator who wants to check the values still can.
void migrate_kiosk_group(QSettings &to) {
	to.beginGroup("kiosk");
	const bool here = !to.childKeys().isEmpty();
	to.endGroup();
	if (here)
		return;

	QSettings from;                // the wrong location, spelled the wrong way
	from.beginGroup("kiosk");
	const QStringList keys = from.childKeys();
	if (keys.isEmpty())
		return;
	for (const QString &key : keys)
		to.setValue("kiosk/" + key, from.value(key));
	from.endGroup();
	to.sync();
}

}  // namespace

// --------------------------------------------------------------- the store --

namespace settings_store {

// **A key in this file is a choice, and its absence is the choice to follow.**
// Everything here is stored through this. A value that did not change writes
// nothing, so a dialog's OK cannot pin the defaults of the build it ran on, and
// a key already there stays there, so a choice holds when the default moves.
// Put back to the default it goes, and follows again: Firefox's preferences have
// worked this way for twenty years, and these controls are plain ones like
// theirs. The security defaults, whose default has moved and will, have a
// "Default" entry instead (`policy_engine`).
void store_choice(QSettings &s, const QString &key, const QVariant &value,
                  const QVariant &fallback) {
	// As strings: the file gives back text, and 800 is not "800" to QVariant.
	if (value.toString() == s.value(key, fallback).toString())
		return;
	if (value.toString() == fallback.toString())
		s.remove(key);
	else
		s.setValue(key, value);
}

kiosk_config kiosk() {
	QSettings st = open_settings();
	migrate_kiosk_group(st);
	kiosk_config c;
	st.beginGroup("kiosk");
	c.home = QUrl(st.value("home").toString());
	const int w = st.value("designWidth", 0).toInt();
	const int h = st.value("designHeight", 0).toInt();
	// An invalid size means "whatever the screen is", which is the useful
	// default and cannot be spelled as a number.
	if (w > 0 && h > 0)
		c.design_size = QSize(w, h);
	c.scale = static_cast<scale_mode>(
	  qBound(0, st.value("scale", int(scale_mode::reflow)).toInt(), 2));
	c.fit = static_cast<fit_mode>(
	  qBound(0, st.value("fit", int(fit_mode::contain)).toInt(), 3));
	// **Stored as the two axes rather than as the flag word**, because
	// `Qt::Alignment` is a bit field whose numeric value is Qt's to change and
	// this file is meant to be read and repaired by a person. Left/centre/right
	// and top/centre/bottom is also what the setting *is*.
	//
	// It was in neither this function nor `set_kiosk` for as long as the field
	// existed, so a knob the controller honours -- `aligned_rect` places the
	// design inside the stage with it -- was fixed at centre with no way to
	// reach it, while the `fit` setting that makes it matter was on the page.
	{
		const int h_align = qBound(0, st.value("alignH", 1).toInt(), 2);
		const int v_align = qBound(0, st.value("alignV", 1).toInt(), 2);
		static const Qt::Alignment hs[] = { Qt::AlignLeft, Qt::AlignHCenter,
		                                     Qt::AlignRight };
		static const Qt::Alignment vs[] = { Qt::AlignTop, Qt::AlignVCenter,
		                                     Qt::AlignBottom };
		c.alignment = hs[h_align] | vs[v_align];
	}
	c.hide_cursor = st.value("hideCursor", true).toBool();
	c.idle_reset_seconds = qMax(0, st.value("idleReset", 0).toInt());
	c.watchdog = st.value("watchdog", true).toBool();
	// Defaults to true even though the stored value may say otherwise: see
	// set_kiosk. Escape is how someone gets out.
	c.allow_escape = st.value("allowEscape", true).toBool();
	// Defaults to false, and a stored value is the only thing that turns it on.
	// It deletes the browser's cookies -- see `kiosk_config` for why that is
	// asked for rather than assumed.
	c.clear_between_sessions = st.value("clearBetweenSessions", false).toBool();
	st.endGroup();
	return c;
}

void set_kiosk(const kiosk_config &c) {
	QSettings st = open_settings();
	st.beginGroup("kiosk");
	const kiosk_config d;
	const auto axis_h = [](Qt::Alignment a) {
		return a.testFlag(Qt::AlignLeft) ? 0 : a.testFlag(Qt::AlignRight) ? 2 : 1;
	};
	const auto axis_v = [](Qt::Alignment a) {
		return a.testFlag(Qt::AlignTop) ? 0 : a.testFlag(Qt::AlignBottom) ? 2 : 1;
	};
	store_choice(st, "home", c.home.toString(), d.home.toString());
	store_choice(st, "designWidth", c.design_size.isValid() ? c.design_size.width() : 0, 0);
	store_choice(st, "designHeight", c.design_size.isValid() ? c.design_size.height() : 0, 0);
	store_choice(st, "scale", int(c.scale), int(d.scale));
	store_choice(st, "fit", int(c.fit), int(d.fit));
	store_choice(st, "hideCursor", c.hide_cursor, d.hide_cursor);
	store_choice(st, "idleReset", c.idle_reset_seconds, d.idle_reset_seconds);
	store_choice(st, "watchdog", c.watchdog, d.watchdog);
	store_choice(st, "allowEscape", c.allow_escape, d.allow_escape);
	store_choice(st, "clearBetweenSessions", c.clear_between_sessions,
	             d.clear_between_sessions);
	store_choice(st, "alignH", axis_h(c.alignment), axis_h(d.alignment));
	store_choice(st, "alignV", axis_v(c.alignment), axis_v(d.alignment));
	st.endGroup();
	// Written through, like every other setter here. The default-constructed
	// QSettings this used to use was destroyed at the end of the call and
	// synced on the way out; `open_settings()` returns a value that is too, but
	// saying it keeps this the same shape as `set_appearance` and friends.
	st.sync();
}

theme::choice appearance() {
	// Stored as the word rather than a number, because these files are meant to
	// be read: "appearance=dark" says what it is where "appearance=2" does not.
	return theme::from_name(
	  open_settings().value("ui/appearance", "system").toString());
}

void set_appearance(theme::choice c) {
	QSettings s = open_settings();
	store_choice(s, "ui/appearance", theme::name_of(c), QStringLiteral("system"));
	s.sync();
}

QString search_engine() {
	// **DuckDuckGo by default, and the default is a decision rather than a
	// pick.** This is the only setting in the program that sends what somebody
	// typed to a third party, so the shipped answer should be the one that
	// asks least of them: no account, no profile built from the queries, and
	// no redirect through a tracker on the way to the result. A browser that
	// blocks trackers on every page and then routes its own address bar
	// through one would be arguing with itself.
	//
	// Stored as the whole template rather than an engine name from a list, so
	// changing it needs no code here -- a self-hosted SearxNG or a company
	// search is one line in the settings file, and neither would ever be worth
	// adding to a menu.
	QSettings s = open_settings();
	return s.value("ui/searchEngine", default_search_engine()).toString();
}

QString default_search_engine() {
	return QStringLiteral("https://duckduckgo.com/?q=%1");
}

int live_view_cap() {
	QSettings s = open_settings();
	return s.value("tabs/liveViews", main_window::k_default_live_views).toInt();
}

void set_live_view_cap(int n) {
	QSettings s = open_settings();
	store_choice(s, "tabs/liveViews", qBound(1, n, 64), main_window::k_default_live_views);
	s.sync();
}

bool ytdlp_auto_update() {
	return open_settings().value("ytdlp/auto_update", true).toBool();
}

void set_ytdlp_auto_update(bool on) {
	QSettings s = open_settings();
	store_choice(s, "ytdlp/auto_update", on, true);
	s.sync();
}

bool preload_background_tabs() {
	QSettings s = open_settings();
	// **On by default**, because off is what was reported as the problem: a
	// background tab that is never fetched until it is clicked makes every
	// slow site slow twice over. It costs nothing on top of the live-views
	// budget, which already decides how many engine views may exist.
	return s.value("tabs/preloadBackground", true).toBool();
}

void set_preload_background_tabs(bool on) {
	QSettings s = open_settings();
	store_choice(s, "tabs/preloadBackground", on, true);
	s.sync();
}

bool save_mix_files() {
	return open_settings().value("media/mixFiles", true).toBool();
}

void set_save_mix_files(bool on) {
	QSettings s = open_settings();
	store_choice(s, "media/mixFiles", on, true);
	s.sync();
}

bool ask_before_delete() {
	QSettings s = open_settings();
	// **Off by default** (holder, 2026-11-03): Undo brings a deleted row back
	// where it was, so a question before every delete guards nothing Undo
	// does not, and taxes the common case.
	return s.value("tabs/askBeforeDelete", false).toBool();
}

void set_ask_before_delete(bool on) {
	QSettings s = open_settings();
	store_choice(s, "tabs/askBeforeDelete", on, false);
	s.sync();
}

bool messenger_let_wait() {
	QSettings s = open_settings();
	// **Off by default** (holder, 2026-12-03): on, a message can show up five
	// minutes late, and when a message is seen is the person's to trade.
	return s.value("siteApps/messengerLetWait", false).toBool();
}

void set_messenger_let_wait(bool on) {
	QSettings s = open_settings();
	store_choice(s, "siteApps/messengerLetWait", on, false);
	s.sync();
}

bool messenger_notify() {
	QSettings s = open_settings();
	// **Off by default** (holder, 2026-12-03): a notification interrupts,
	// and puts who wrote on a screen others may see.
	return s.value("siteApps/messengerNotify", false).toBool();
}

void set_messenger_notify(bool on) {
	QSettings s = open_settings();
	store_choice(s, "siteApps/messengerNotify", on, false);
	s.sync();
}

// On the desktop only (#android-hidden-page): it was asked for and built
// there, Android is deferred until the desktop is done, and on a phone it
// would load Facebook every few minutes, on its data and battery, behind a
// cookie prompt nobody could answer.
#ifdef Q_OS_ANDROID
constexpr bool k_messenger_background_default = false;
#else
constexpr bool k_messenger_background_default = true;
#endif

bool messenger_background() {
	QSettings s = open_settings();
	// **On by default** (holder, 2026-12-14: Hydra "should" read and
	// download in the background; #messenger-download). It was off, as the
	// two above, since Facebook's page is loaded every few minutes whether
	// or not anybody opened Messenger; nobody who chose either keeps less.
	return s.value("siteApps/messengerBackground", k_messenger_background_default).toBool();
}

void set_messenger_background(bool on) {
	QSettings s = open_settings();
	store_choice(s, "siteApps/messengerBackground", on, k_messenger_background_default);
	s.sync();
}

bool messenger_sending() {
	QSettings s = open_settings();
	// **Off by default, and until it has been tried** (holder, 2026-12-03:
	// built, not sent yet). Writing into somebody's real conversations is the
	// one thing a site app does that cannot be taken back.
	return s.value("siteApps/messengerSending", false).toBool();
}

void set_messenger_sending(bool on) {
	QSettings s = open_settings();
	store_choice(s, "siteApps/messengerSending", on, false);
	s.sync();
}

bool messenger_keep_unsent() {
	QSettings s = open_settings();
	// **Off by default** (2026-12-08): it keeps a copy of words someone chose
	// to take back, the most sensitive thing a conversation holds, and most
	// unsent messages were already seen anyway.
	return s.value("siteApps/messengerKeepUnsent", false).toBool();
}

void set_messenger_keep_unsent(bool on) {
	QSettings s = open_settings();
	store_choice(s, "siteApps/messengerKeepUnsent", on, false);
	s.sync();
}

bool feed_acting() {
	QSettings s = open_settings();
	// Off by default and until tried, as Messenger's replies are.
	return s.value("siteApps/feedActing", false).toBool();
}

void set_feed_acting(bool on) {
	QSettings s = open_settings();
	store_choice(s, "siteApps/feedActing", on, false);
	s.sync();
}

bool autofill_https_only() {
	QSettings s = open_settings();
	return s.value("autofill/httpsOnly",
	                autofill_controller::k_https_only_default).toBool();
}

void set_autofill_https_only(bool on) {
	QSettings s = open_settings();
	store_choice(s, "autofill/httpsOnly", on, autofill_controller::k_https_only_default);
	s.sync();
}

bool push_messages() {
	QSettings s = open_settings();
	// **Off by default**: once a site subscribes, the browser holds a
	// connection to Google's push service for as long as it runs.
	return s.value("sites/pushMessages", false).toBool();
}

void set_push_messages(bool on) {
	QSettings s = open_settings();
	store_choice(s, "sites/pushMessages", on, false);
	s.sync();
}

void set_search_engine(const QString &tmpl) {
	QSettings s = open_settings();
	store_choice(s, "ui/searchEngine", tmpl, default_search_engine());
	s.sync();
}

ai_choice ai_mode() {
	const QString v = open_settings().value("ai/mode", "automatic").toString();
	if (v == "local_only")
		return ai_choice::local_only;
	if (v == "external")
		return ai_choice::external;
	return ai_choice::automatic;
}

void set_ai_mode(ai_choice mode) {
	QSettings s = open_settings();
	store_choice(s, "ai/mode",
	             QString(mode == ai_choice::local_only ? "local_only"
	                     : mode == ai_choice::external ? "external" : "automatic"),
	             QStringLiteral("automatic"));
	s.sync();
}

// **Routine tasks have their own backend**, by the holder's choice of
// 2026-10-22: work that runs often and asks little -- reading what a video
// is, each time Find Media looks one up -- is not worth sending out, and
// most people will keep it local. Local only by default, whatever the main
// setting says.
ai_choice routine_ai_mode() {
	const QString v = open_settings().value("ai/routine_mode", "local_only").toString();
	if (v == "automatic")
		return ai_choice::automatic;
	if (v == "external")
		return ai_choice::external;
	return ai_choice::local_only;
}

void set_routine_ai_mode(ai_choice mode) {
	QSettings s = open_settings();
	store_choice(s, "ai/routine_mode",
	             QString(mode == ai_choice::local_only ? "local_only"
	                     : mode == ai_choice::external ? "external" : "automatic"),
	             QStringLiteral("local_only"));
	s.sync();
}

QString routine_ollama_model() {
	return open_settings().value("ai/routine_ollama_model").toString().trimmed();
}

void set_routine_ollama_model(const QString &model) {
	QSettings s = open_settings();
	store_choice(s, "ai/routine_ollama_model", model.trimmed(), QString());
	s.sync();
}

int ai_load() {
	return qBound(10, open_settings().value("ai/load", 100).toInt(), 100);
}

void set_ai_load(int percent) {
	QSettings s = open_settings();
	store_choice(s, "ai/load", qBound(10, percent, 100), 100);
	s.sync();
}

void load_tally(model_tally *tally) {
	if (!tally)
		return;
	QSettings s = open_settings();
	tally->load(s);
}

void save_tally(const model_tally &tally) {
	QSettings s = open_settings();
	tally.save(s);
	s.sync();
}

void load_into(player_launcher *players, download_manager *downloads,
                torrent_download_source *torrents, ollama_provider *local_ai,
                claude_provider *external_ai) {
	QSettings s = open_settings();

	if (players) {
		players->set_custom_command(s.value("player/custom_command").toString());
		players->set_terminal_command(s.value("player/terminal").toString());
		players->set_custom_in_terminal(s.value("player/custom_in_terminal", false).toBool());
		const QString id = s.value("player/selected").toString();
		if (!id.isEmpty())
			players->set_selected(id);
		// refresh() re-resolves the default if the saved player has since been
		// uninstalled, which is the case worth handling: a machine that lost
		// mpv should fall back rather than silently fail to launch anything.
		players->refresh();
	}

	// Before the torrent source below, whose session follows it.
	download_route::shared().set_interface_name(
	  s.value("downloads/interface").toString());

	if (downloads) {
		const QString dir = s.value("downloads/directory").toString();
		if (!dir.isEmpty())
			downloads->set_directory(dir);
	}

	if (torrents) {
		torrents->set_connection_limits(
		  s.value("torrent/connections_global", 800).toInt(),
		  s.value("torrent/connections_per_torrent", 200).toInt());
		torrents->set_seed_ratio(s.value("torrent/seed_ratio", 1.0).toDouble());
		torrents->set_listen_interfaces(
		  s.value("torrent/listen_interfaces").toString());
		torrents->set_sequential(s.value("torrent/sequential", false).toBool());
		torrents->set_port_mapping(s.value("torrent/port_mapping", true).toBool());
	}

	if (local_ai) {
		local_ai->set_endpoint(QUrl(s.value("ai/ollama_endpoint",
		                                     "http://localhost:11434").toString()));
		local_ai->set_model(s.value("ai/ollama_model", "llama3").toString());
		local_ai->set_model_chosen(s.contains("ai/ollama_model"));
		local_ai->set_probe_timeout(
		  s.value("ai/probe_timeout_ms", 2500).toInt());
	}
	if (external_ai) {
		const QString model = s.value("ai/claude_model").toString();
		if (!model.isEmpty())
			external_ai->set_model(model);
		// The API key is deliberately absent: this file is plain INI, and
		// claude_provider states the key is held in memory only. Writing it
		// here would quietly break that, so the key comes from the environment
		// or is typed for one session.
	}
}

void save_from(player_launcher *players, download_manager *downloads,
                torrent_download_source *torrents, ollama_provider *local_ai,
                claude_provider *external_ai) {
	QSettings s = open_settings();

	if (players) {
		// What this machine would pick: measured, so re-derived rather than kept.
		player_launcher fresh;
		fresh.refresh();
		store_choice(s, "player/selected", players->selected(), fresh.selected());
		store_choice(s, "player/custom_command", players->custom_command(), QString());
		store_choice(s, "player/terminal", players->terminal_command(), QString());
		store_choice(s, "player/custom_in_terminal", players->custom_in_terminal(), false);
	}
	if (downloads) {
		download_manager fresh;
		store_choice(s, "downloads/directory", downloads->directory(), fresh.directory());
	}
	store_choice(s, "downloads/interface", download_route::shared().interface_name(),
	             QString());
	if (torrents) {
		torrent_download_source fresh;
		store_choice(s, "torrent/connections_global", torrents->connection_limit_global(), 800);
		store_choice(s, "torrent/connections_per_torrent",
		             torrents->connection_limit_per_torrent(), 200);
		store_choice(s, "torrent/seed_ratio", torrents->seed_ratio(), 1.0);
		store_choice(s, "torrent/listen_interfaces", torrents->listen_interfaces(),
		             fresh.listen_interfaces());
		store_choice(s, "torrent/sequential", torrents->sequential(), false);
		store_choice(s, "torrent/port_mapping", torrents->port_mapping(), true);
	}
	if (local_ai) {
		store_choice(s, "ai/ollama_endpoint", local_ai->endpoint().toString(),
		             QStringLiteral("http://localhost:11434"));
		store_choice(s, "ai/ollama_model", local_ai->model(), QStringLiteral("llama3"));
		store_choice(s, "ai/probe_timeout_ms", local_ai->probe_timeout(), 2500);
	}
	if (external_ai) {
		claude_provider fresh;
		store_choice(s, "ai/claude_model", external_ai->model(), fresh.model());
	}
	s.sync();
}

}  // namespace settings_store

// -------------------------------------------------------------- the dialog --

namespace {

// **Put a value in a box and show its beginning.**
//
// Qt leaves the cursor at the end of the text, for both `setText` and the
// constructor that takes one -- measured, 50 of 50 either way -- and a line
// edit scrolls to keep the cursor in view. So a value longer than the box
// displays its tail: the kiosk home page read `.1:39873/home?idle-home` at
// phone width, which is the end of a url whose host is the part that matters.
// Seen in the pictures try_phone takes of the settings pages.
//
// Every field here that can hold something longer than itself goes through
// this -- a path, a url, a command line, an interface list. Left alone are the
// boxes a person is typing into, which this is never called on: these are the
// load, refresh and restore-defaults paths, where the cursor has no user
// meaning yet.
void put_value(QLineEdit *box, const QString &value) {
	if (!box)
		return;
	box->setText(value);
	box->setCursorPosition(0);
}

// Which page a per-site feature belongs on, and in which group.
//
// Grouped by hand because the order is an editorial judgement -- Firefox puts
// cookie-banner handling directly after site data and before permissions, and
// that is the right adjacency: the banner is about cookies, and permissions are
// a different question. But the *fallback* matters more than the table: a
// feature not listed here still appears, under "Other". A settings screen that
// silently omits a switch because nobody updated a list is worse than one with
// an untidy last section, and this project has added four features to that enum
// in a week.
struct feature_group { policy::feature f; const char *group; };

constexpr feature_group k_privacy_layout[] = {
	{ policy::feature::javascript,          "Content" },
	{ policy::feature::images,              "Content" },
	{ policy::feature::autoplay,            "Content" },
	{ policy::feature::popups,              "Content" },
	{ policy::feature::desktop_site,        "Content" },
	{ policy::feature::ads,                 "Content" },
	{ policy::feature::sponsor_skip,        "Content" },
	{ policy::feature::cookies,             "Cookies and site data" },
	{ policy::feature::third_party_cookies, "Cookies and site data" },
	{ policy::feature::cookie_notices,      "Cookies and site data" },
	{ policy::feature::geolocation,         "Permissions" },
	{ policy::feature::camera,              "Permissions" },
	{ policy::feature::microphone,          "Permissions" },
	{ policy::feature::notifications,       "Permissions" },
	// **Three capabilities that had no row here at all.**
	//
	// This table is hand-written and shorter than the enum, and nothing reports
	// the difference -- a feature added and forgotten simply stops appearing on
	// this page, silently, because no assertion can fail about a row nobody
	// wrote. `site_policy_dialog`'s equivalent has a guard that says so, and it
	// is what caught `screen_share` missing from that one.
	//
	// Two of these mattered less while they were permanently blocked. They do
	// not any more: `pointer_lock` now asks, and a capability that asks and
	// cannot be configured from the settings page is one whose prompt somebody
	// will want to stop and cannot. `clipboard_read` is still blocked for a
	// reason of its own -- the engine gates it -- and belongs here beside them
	// rather than being the one that stays hidden.
	{ policy::feature::clipboard_read,      "Permissions" },
	{ policy::feature::pointer_lock,        "Permissions" },
	{ policy::feature::screen_share,        "Permissions" },
	{ policy::feature::referer,             "Sent with requests" },
	{ policy::feature::webrtc_local,        "Sent with requests" },
	{ policy::feature::fingerprinting,      "Sent with requests" },
	{ policy::feature::autofill,            "Passwords" },
};

// **Deliberately not on this page, each for a stated reason.**
//
// The list exists so that leaving a feature off is a decision somebody wrote
// down, rather than the silence that has already cost this table four missing
// rows. A feature added to the enum and put in neither place now says so.
constexpr policy::feature k_not_on_this_page[] = {
	// Belongs with the extractor's own settings, where the tier it governs is
	// explained; a bare "Extractor may fetch" here means nothing to anybody who
	// has not read that page.
	policy::feature::extractor_fetch,
	// A per-site judgement about one site's traffic, which is what the shield is
	// for. A global default for it would be a switch that turns the media badge
	// off everywhere, and that is not a thing anybody has asked for.
	policy::feature::media_detect,
};

// Every feature either has a row here or is excused above -- exactly one of the
// two, exactly once.
//
// `site_policy_dialog` has had this check for a while and it has now caught two
// features in a day. This page had no equivalent, and the comment beside that
// one said so: a feature added to the enum simply stopped appearing here,
// silently, because no assertion can fail about a row nobody wrote.
constexpr bool privacy_layout_is_complete() {
	bool seen[static_cast<size_t>(policy::feature::count)] = {};
	for (const feature_group &fg : k_privacy_layout) {
		const size_t i = static_cast<size_t>(fg.f);
		if (i >= std::size(seen) || seen[i])
			return false;      // out of range, or listed twice
		seen[i] = true;
	}
	for (const policy::feature f : k_not_on_this_page) {
		const size_t i = static_cast<size_t>(f);
		if (i >= std::size(seen) || seen[i])
			return false;      // excused and also listed
		seen[i] = true;
	}
	for (const bool one : seen)
		if (!one)
			return false;
	return true;
}

// A compile error rather than a warning nobody reads, for the reason the
// shield's own copy of this now gives: the page is built when somebody opens
// the settings window, the message goes to stderr, and being wrong costs a
// setting that silently cannot be reached.
static_assert(privacy_layout_is_complete(),
               "every policy::feature needs a row in k_privacy_layout or an "
               "entry in k_not_on_this_page, and exactly one of the two");

}  // namespace

settings_dialog::settings_dialog(player_launcher *players,
                                  download_manager *downloads,
                                  torrent_download_source *torrents,
                                  ollama_provider *local_ai,
                                  claude_provider *external_ai,
                                  policy_engine *policy, filter_list *filters,
                                  const QString &filters_path,
                                  consent_blocker *consent,
                                  const QString &rules_path, QWidget *parent,
                                  web_view_factory *views,
                                  annoyance_log *annoyances)
  : QDialog(parent), m_policy(policy), m_filters(filters),
    m_filters_path(filters_path), m_consent(consent), m_views(views),
    m_annoyances(annoyances),
    m_rules_path(rules_path), m_players(players),
    m_downloads(downloads), m_torrents(torrents), m_local_ai(local_ai),
    m_external_ai(external_ai) {
	setWindowTitle("Settings");
	// **Room for the explanations**, which are most of what is here: at
	// 660 wide they wrapped into a narrow column beside each control
	// (2026-12-11, read as a new user would). No larger than the screen
	// leaves, so a phone still gets one that fits.
	QSize want(820, 700);
	if (const QScreen *s = screen())
		want = want.boundedTo(s->availableGeometry().size() - QSize(40, 60));
	resize(want);

	// A category list beside a stack, not tabs. Every browser that outgrew four
	// preference tabs made this move -- Firefox, Chrome and Vivaldi all present a
	// list -- and for a plain reason: tab strips run out of width and start
	// eliding or wrapping, while a vertical list has room for a name that says
	// what is inside. Hydra passed four the moment site defaults arrived.
	auto *outer = new QVBoxLayout(this);

	// Firefox and Chrome both let preferences be searched, and it is what makes
	// a category list scale: six pages is already more than anyone will read
	// through to find one switch.
	//
	// **Above** the pages, which is where both of them put it and where a reader
	// looks first. It was below, under the page stack and next to the OK button,
	// which is where a filter for a *result list* would go -- and it read as one.
	// Nothing asserted the position and nothing could: it took looking at a
	// screenshot, which is why this driver now takes them.
	m_search = new QLineEdit(this);
	m_search->setObjectName("settings_search");
	m_search->setPlaceholderText("Find a setting…");
	// A placeholder is not a name -- the same gap the sidebar's search box
	// had, and the reason this one was found is that it was hiding inside
	// this dialog's known-gap marker for an unrelated width fault.
	m_search->setAccessibleName("Find a setting");
	m_search->setClearButtonEnabled(true);
	outer->addWidget(m_search);

	auto *split = new QHBoxLayout;
	outer->addLayout(split, 1);

	m_categories = new QListWidget(this);
	m_categories->setObjectName("categories");
	m_categories->setMaximumWidth(190);
	split->addWidget(m_categories);

	// **The same list, as a dropdown, for when there is no room for a
	// sidebar.** 190 pixels of permanent category list is a fair trade on a
	// desktop and a bad one on a 360-pixel screen, where it leaves about 150
	// for the settings themselves -- enough to wrap every description to two
	// words a line and still clip the controls off the right edge.
	//
	// Sits under the search box so it reads as saying which page is below it,
	// and stays hidden until `update_layout_mode` says otherwise. Populated by
	// `add_page` alongside the list, so the two cannot fall out of step.
	m_category_pick = new QComboBox(this);
	m_category_pick->setObjectName("categories_narrow");
	// It replaces the category LIST on a narrow window, and a list announces
	// what it is by being one. A combo announces its current item, so without
	// this a phone heard "Privacy & security" with nothing saying it was the
	// section picker rather than a setting.
	m_category_pick->setAccessibleName("Settings section");
	m_category_pick->hide();
	outer->insertWidget(outer->indexOf(m_search) + 1, m_category_pick);

	auto *stack = new QStackedWidget(this);
	stack->setObjectName("pages");
	split->addWidget(stack, 1);
	connect(m_categories, &QListWidget::currentRowChanged,
	         stack, &QStackedWidget::setCurrentIndex);
	// Both directions, so whichever one is on screen stays right and the other
	// is already correct when the width changes under it. `setCurrentIndex` on
	// an unchanged index emits nothing, so there is no loop between them.
	connect(m_category_pick, &QComboBox::currentIndexChanged, this,
	         [this](int i) { m_categories->setCurrentRow(i); });
	connect(m_categories, &QListWidget::currentRowChanged, this,
	         [this](int i) { m_category_pick->setCurrentIndex(i); });

	// **Named, because a diagnostic that says "QWidget" names nothing.**
	// `try_phone` reports the widest children of a dialog that will not fit a
	// phone screen, and on this one the answer came back as four anonymous
	// QWidgets -- which is the question again, not an answer.
	auto *privacy_page = new QWidget;
	auto *appearance_page = new QWidget;
	auto *tabs_page  = new QWidget(stack);
	auto *kiosk_page  = new QWidget;
	auto *filter_page = new QWidget;
	auto *player_page = new QWidget;
	auto *dl_page     = new QWidget;
	auto *ai_page     = new QWidget;
	privacy_page->setObjectName("page_privacy");
	appearance_page->setObjectName("page_appearance");
	kiosk_page->setObjectName("page_kiosk");
	filter_page->setObjectName("page_filters");
	player_page->setObjectName("page_players");
	dl_page->setObjectName("page_downloads");
	ai_page->setObjectName("page_ai");
	build_privacy_page(privacy_page);
	build_appearance_page(appearance_page);
	build_tabs_page(tabs_page);
	build_kiosk_page(kiosk_page);
	build_filter_page(filter_page);
	build_player_page(player_page);
	build_download_page(dl_page);
	build_ai_page(ai_page);

	// Each page scrolls. These pages carry explanatory text, and text height
	// depends on the system font and the user's scaling -- any fixed dialog
	// height is a guess that silently clips the explanation on somebody's
	// machine, which is worse than a scrollbar.
	auto wrap = [stack](QWidget *page) {
		auto *area = new QScrollArea(stack);
		area->setWidget(page);
		area->setWidgetResizable(true);
		area->setFrameShape(QFrame::NoFrame);
		enable_touch_scroll(area);
		// Never sideways. Everything on these pages wraps or is a control, so a
		// horizontal scrollbar can only ever mean the layout is a few pixels
		// out -- and that is exactly how it appeared: the vertical scrollbar
		// arrives, takes ~15px off the viewport, and content laid out at the
		// wider size then overflows by that much. The result was a full-width
		// scrollbar whose slider filled its own track, scrolling nothing, on
		// pages that measured as fitting comfortably.
		area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		// A gutter, set here so every page gets the same one rather than each
		// remembering to. Without it a right-aligned control ends exactly where
		// the vertical scrollbar begins, which reads as clipping -- it was
		// mistaken for clipping here, and the difference is a margin rather
		// than a layout fault.
		if (QLayout *lay = page->layout())
			lay->setContentsMargins(16, 12, 22, 16);
		return area;
	};
	// Privacy first, because it is the one page that is about what the browser
	// refuses to do on your behalf and the others are about conveniences.
	auto add_page = [&](QWidget *w, const QString &name) {
		stack->addWidget(w);
		m_categories->addItem(name);
		m_category_pick->addItem(name);
	};
	// A QListWidgetItem draws its text literally -- no mnemonics -- so "&&"
	// arrived on screen as two ampersands. The escape belongs to menus and
	// buttons, not here.
	add_page(wrap(privacy_page), "Privacy & security");
	add_page(wrap(appearance_page), "Appearance");
	add_page(wrap(player_page), "Media & players");
	add_page(wrap(dl_page), "Downloads");
	add_page(wrap(filter_page), "Filters");
	add_page(wrap(tabs_page), "Tabs");
	add_page(wrap(kiosk_page), "Kiosk");

	// The AI page scrolls, but its status line does not. It is the answer to
	// the button directly above it, and a result that has scrolled out of
	// sight is the same as no result -- pressing Check now would appear to do
	// nothing at all.
	auto *ai_tab = new QWidget(stack);
	auto *ai_col = new QVBoxLayout(ai_tab);
	ai_col->setContentsMargins(0, 0, 0, 0);
	ai_col->addWidget(wrap(ai_page), 1);
	ai_col->addWidget(m_ai_status);
	add_page(ai_tab, "AI");
	m_categories->setCurrentRow(0);

	// Indexed after the pages are built, so what is searchable is whatever was
	// actually put on them.
	for (int i = 0; i < stack->count(); ++i)
		index_pages(stack->widget(i), i);

	m_results = new QListWidget(this);
	m_results->setObjectName("settings_results");
	// **Eight rows**, and 140 was exactly eight of them at this font
	// (8 x 17 + 4), so this is the number it already was, said in the units
	// it was chosen in. See the note on the exceptions list above for why a
	// pixel height stops meaning what it meant when the font moves.
	m_results->setMaximumHeight(8 * m_results->fontMetrics().height() + 4);
	m_results->hide();
	// Directly under the box that fills it, which is now index 1.
	outer->insertWidget(1, m_results);
	connect(m_search, &QLineEdit::textChanged, this, &settings_dialog::run_search);
	connect(m_results, &QListWidget::itemActivated, this,
	         [this](QListWidgetItem *it) {
		const int page = it->data(Qt::UserRole).toInt();
		m_categories->setCurrentRow(page);
		// Show the control, not merely its page. A result that drops you at the
		// top of a long page has answered a different question than the one
		// asked.
		if (auto *w = it->data(Qt::UserRole + 1).value<QWidget *>()) {
			w->setFocus(Qt::OtherFocusReason);
			// **The scroll area is found by walking up from the widget**, not
			// by casting the category list's parent -- which is a different
			// widget and was never what needed scrolling.
			//
			// That cast used to sit above this loop as an `if` whose only
			// guarded statement was `Q_UNUSED` on its own result, so the loop
			// ran either way and the condition decided nothing. Harmless, and
			// invisible until an indentation pass lined the loop up under it
			// and the compiler pointed out that the shape was a lie
			// (-Wmisleading-indentation). Removed rather than re-indented:
			// re-indenting would have preserved a condition that has no effect
			// and no meaning.
			for (QWidget *p = w->parentWidget(); p; p = p->parentWidget())
				if (auto *sa = qobject_cast<QScrollArea *>(p)) {
					sa->ensureWidgetVisible(w);
					break;
				}
		}
	});
	connect(m_results, &QListWidget::itemClicked, m_results,
	         &QListWidget::itemActivated);

	auto *buttons = new QDialogButtonBox(
	  QDialogButtonBox::Ok | QDialogButtonBox::Cancel |
	    QDialogButtonBox::RestoreDefaults,
	  this);
	connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

	// One button, in the standard place, that names the page it acts on.
	//
	// Firefox puts a "Restore Defaults" inside each section and Chrome has one
	// global reset; this is the middle, and the middle is here because a global
	// reset of a browser that holds per-site rules and learned filters is a
	// bigger hammer than anyone reaches for on purpose. Naming the page in the
	// label is what makes one button unambiguous.
	m_restore = buttons->button(QDialogButtonBox::RestoreDefaults);
	m_restore->setObjectName("restore_defaults");
	connect(m_restore, &QPushButton::clicked, this, [this] {
		restore_page_defaults(m_categories->currentRow());
	});
	connect(m_categories, &QListWidget::currentRowChanged, this,
	         &settings_dialog::update_restore_button);
	// After the button exists, not when the first page is selected: that happens
	// while the button box is still being built, so the call landed on a null
	// pointer and the label kept Qt's generic "Restore Defaults".
	update_restore_button();
	// **On a narrow screen, Restore on a row of its own.** Beside OK and
	// Cancel it named its page -- "Restore Privacy & security defaults" --
	// and the three needed 394 points where a folded Galaxy Z Fold3 has 320,
	// so the dialog ran off the right edge and OK with it. The holder,
	// 2026-10-22. Measured with `try_store_view settings` on a 320-point
	// screen. A desktop keeps the one row, in the platform's order.
	const QScreen *screen = QGuiApplication::primaryScreen();
	if (screen && screen->availableGeometry().width() < k_narrow_screen) {
		buttons->removeButton(m_restore);
		auto *restore_row = new QHBoxLayout;
		restore_row->addWidget(m_restore);
		restore_row->addStretch(1);
		outer->addLayout(restore_row);
	}
	outer->addWidget(buttons);

	// Opening a settings window must not reach out to the network by itself:
	// the endpoint may be remote, may be wrong, and may be mid-edit. The probe
	// is a button, and until it is pressed nothing is claimed either way.
	if (m_local_ai) {
		connect(m_local_ai, &ollama_provider::probe_finished, this,
		         [this](bool reachable) {
			m_probe_state = reachable ? probe_state::reachable
			                          : probe_state::unreachable;
			m_check_local->setEnabled(true);
			update_ai_state();
		});
	}

	load();
	load_kiosk();
}

void settings_dialog::fill_route_choices(const QString &current) {
	m_route->clear();
	m_route->addItem(QStringLiteral("Any connection, like browsing"), QString());
	bool found = current.isEmpty();
	const auto choices = download_route::choices();
	for (const download_route::choice &c : choices) {
		m_route->addItem(c.tunnel ? c.name + QStringLiteral(" (looks like a VPN)")
		                          : c.name, c.name);
		found = found || c.name == current;
	}
	if (!found)
		m_route->addItem(current + QStringLiteral(" (not connected)"), current);
	m_route->setCurrentIndex(m_route->findData(current));
}

void settings_dialog::index_pages(QWidget *page, int page_index) {
	// Labels, group titles, checkboxes and the labels QFormLayout attaches to a
	// control: between them that is every word a person could search for. The
	// widget recorded is the thing to reveal, which for a form row is the
	// control rather than its label.
	for (QWidget *w : page->findChildren<QWidget *>()) {
		QString text;
		if (auto *b = qobject_cast<QAbstractButton *>(w))       text = b->text();
		else if (auto *g = qobject_cast<QGroupBox *>(w))        text = g->title();
		else if (auto *l = qobject_cast<QLabel *>(w))           text = l->text();
		if (text.trimmed().isEmpty() || text.size() > 120)
			continue;
		text.remove('&');
		QWidget *target = w;
		if (auto *l = qobject_cast<QLabel *>(w)) {
			if (l->buddy())
				target = l->buddy();
			// A wall of explanatory prose is not a setting. Anything long is
			// indexed for its words but points at itself, which is fine.
		}
		m_index.append({ text.simplified(), page_index, target });
	}
}

void settings_dialog::run_search(const QString &text) {
	const QString q = text.trimmed();
	m_results->clear();
	if (q.size() < 2) {
		m_results->hide();
		return;
	}
	QSet<QString> seen;
	for (const searchable &s : m_index) {
		if (!s.text.contains(q, Qt::CaseInsensitive))
			continue;
		const QString key = s.text + "|" + QString::number(s.page);
		if (seen.contains(key))
			continue;
		seen.insert(key);
		auto *it = new QListWidgetItem(
		  QString("%1  —  %2").arg(s.text.left(70),
		                            m_categories->item(s.page)->text()),
		  m_results);
		it->setData(Qt::UserRole, s.page);
		it->setData(Qt::UserRole + 1, QVariant::fromValue(s.widget));
		if (m_results->count() >= 12)
			break;
	}
	m_results->setVisible(m_results->count() > 0);
}


// --- browser-shaped rows ---------------------------------------------------
//
// A settings row here is what Firefox and Chrome both settled on: the name of
// the thing, one line under it saying what the thing *is*, and the control on
// the right. The alternative -- a QFormLayout of "Label:" and a combo -- fits
// more rows on the screen and tells you nothing, so the reader has to already
// know what "Referer header" means before the page can help them.
//
// The description is dimmed and one step smaller, which is the whole visual
// grammar: it says "context, not another setting" without needing a rule about
// it.
namespace {

QLabel *dim_label(const QString &text, QWidget *parent) {
	auto *l = new QLabel(text, parent);
	// Named so a test can find every description and check it is legible,
	// whatever it is being coloured by -- searching for the colouring itself
	// would stop finding them the moment the colouring is what broke.
	l->setObjectName("help");
	l->setWordWrap(true);
	QFont f = l->font();
	f.setPointSizeF(f.pointSizeF() * 0.92);
	l->setFont(f);
	// Dimmed by *role*, not by writing a colour in. Setting a palette on the
	// widget freezes it: these labels are built once, and a colour computed
	// under the theme that happened to be current stays put when the theme
	// changes. That is not hypothetical -- lightening the text worked in dark
	// and left white-on-white the moment the scheme went light, which is what
	// the live preview in this very dialog does.
	//
	// PlaceholderText is the role Qt already keeps a legible dimmed foreground
	// in, and asking for it by name means the style recomputes it on every
	// palette change for free.
	// Dimmed by *role*, not by writing a colour in. Setting a palette on the
	// widget freezes it: these labels are built once, and a colour computed
	// under whichever theme was current stays put when the theme changes. Not
	// hypothetical -- lightening the text read fine in dark and went white on
	// white the moment the scheme went light, which is exactly what the live
	// preview in this dialog does. PlaceholderText is the role Qt already keeps
	// a legible dimmed foreground in, and asking for it by name means the style
	// recomputes it on every palette change for free.
	l->setForegroundRole(QPalette::PlaceholderText);
	return l;
}

// A section heading: bold, with a hairline under it. Not a QGroupBox -- a box
// around every three rows is a lot of furniture for something whose only job is
// to say "these belong together".
QWidget *section_heading(const QString &text, QWidget *parent) {
	auto *holder = new QWidget(parent);
	auto *v = new QVBoxLayout(holder);
	v->setContentsMargins(0, 14, 0, 4);
	v->setSpacing(4);
	auto *title = new QLabel(text, holder);
	QFont f = title->font();
	f.setBold(true);
	title->setFont(f);
	v->addWidget(title);
	auto *line = new QFrame(holder);
	line->setFrameShape(QFrame::HLine);
	line->setFrameShadow(QFrame::Plain);
	v->addWidget(line);
	return holder;
}

// **A tap on a check box's words is a tap on the box.** On a phone the box is
// about 20 pixels -- a sixth of the 48 dp Android asks of a touch target --
// and on the emulator a tap on the row's title changed nothing (2026-11-03).
// A whole row being the target is what a phone's own settings do, and a
// desktop toggles a check box from its label too. A description holding a
// link keeps its clicks for the link.
class tap_toggles : public QObject {
public:
	tap_toggles(QAbstractButton *box, QObject *parent)
	  : QObject(parent), m_box(box) {}

protected:
	bool eventFilter(QObject *, QEvent *e) override {
		if (e->type() != QEvent::MouseButtonRelease || !m_box ||
		    !m_box->isEnabled() ||
		    static_cast<QMouseEvent *>(e)->button() != Qt::LeftButton)
			return false;
		m_box->click();
		return true;
	}

private:
	QPointer<QAbstractButton> m_box;
};

// One row. `control` is adopted; `help` may be empty for settings whose name is
// the whole story.
// `wide` is for controls that hold text rather than a choice -- a path, a
// hostname. A combo box wants its own width and looks wrong stretched; a line
// edit squeezed to its size hint shows the *end* of a path and nothing else,
// which is the half nobody needs.
QWidget *settings_row(const QString &title, const QString &help,
                       QWidget *control, QWidget *parent, bool wide = false) {
	auto *row = new QWidget(parent);
	auto *h = new QHBoxLayout(row);
	h->setContentsMargins(0, 6, 0, 6);
	h->setSpacing(12);

	auto *text_col = new QVBoxLayout;
	text_col->setSpacing(2);
	auto *name = new QLabel(title, row);
	name->setWordWrap(true);
	text_col->addWidget(name);
	QLabel *help_label = nullptr;
	if (!help.isEmpty()) {
		help_label = dim_label(help, row);
		text_col->addWidget(help_label);
	}
	h->addLayout(text_col, wide ? 1 : 2);
	if (auto *box = qobject_cast<QCheckBox *>(control)) {
		auto *toggles = new tap_toggles(box, row);
		name->installEventFilter(toggles);
		if (help_label && !help.contains(QLatin1String("href")))
			help_label->installEventFilter(toggles);
	}

	// The control keeps to its own width and sits against the right edge, so a
	// column of them lines up however long the descriptions are -- unless it is
	// one of the wide ones, which take a share of the row instead.
	control->setParent(row);
	if (wide)
		h->addWidget(control, 1, Qt::AlignTop);
	else
		h->addWidget(control, 0, Qt::AlignRight | Qt::AlignTop);

	// So search can jump to the control rather than to its name.
	name->setBuddy(control);
	return row;
}

// Turn a clear's report into something a person can read.
//
// **Each store gets its own sentence**, because the interesting outcome is a
// mixed one: cookies counted and gone, the cache still running, visited links
// asked for and unconfirmable. A single "Done" would flatten all three into
// the most optimistic of them, which is the summary that makes a report
// useless.
QString describe_clear(const web_view_factory::clear_report &r) {
	using state = web_view_factory::clear_state;
	auto say = [](const QString &name, state s, const QString &extra) {
		switch (s) {
		case state::not_asked:   return QString();
		case state::done:        return name + ": cleared" + extra + ".";
		case state::unconfirmed: return name + ": requested, not confirmed"
			                                 + extra + ".";
		case state::refused:     return name + ": not cleared" + extra + ".";
		}
		return QString();
	};

	QStringList lines;
	lines << say("Cookies", r.cookies,
	              r.cookies_removed >= 0
	                ? QString(" -- %1 removed").arg(r.cookies_removed)
	                : QString());
	lines << say("Cached files", r.cache, QString());
	lines << say("Visited links", r.visited_links, QString());
	lines.removeAll(QString());
	lines += r.notes;
	return lines.join("\n");
}

}  // namespace

// **Its own page, because it was on the wrong one.** The colour scheme sat at
// the top of Privacy & security, under that page's own opening line -- "what
// every site is allowed to do unless you have said otherwise" -- which is not
// what a colour scheme is. It was put there to be findable rather than because
// it belonged, and a page of its own is more findable still.
//
// It also fixes something that followed from the misplacement: "Restore Privacy
// & security defaults" never touched the scheme, so the one setting on that
// page which was not a permission was also the one its restore button ignored.

// **Through the watcher, not straight to `theme::apply`.** The scheme has two
// writers -- the desktop through the portal, and this dialog -- and only the
// first went through the object that remembers which choice is in force. So
// picking Dark here repainted the window and left the watcher believing the
// choice was whatever it had been at launch, and the next thing the desktop
// did reapplied THAT: a machine that switches at sunset took an explicit Dark
// away again. The same staleness runs the other way through `m_last`, where a
// value left over from launch makes the next genuine change a no-op.
//
// `theme::apply` remains the fallback for a process with no watcher, which is
// every suite that builds this dialog.
static void choose_scheme(theme::choice c) {
	if (theme::watcher *w = theme::active())
		w->set_choice(c);
	else
		theme::apply(c);
}

void settings_dialog::build_appearance_page(QWidget *page) {
	auto *v = new QVBoxLayout(page);
	v->setSpacing(0);

	auto *intro = new QLabel(
	  "How Hydra itself looks. Everything else in here is about what pages are "
	  "allowed to do; this is about the window around them.", page);
	intro->setWordWrap(true);
	v->addWidget(intro);

	v->addWidget(section_heading("Appearance", page));
	m_appearance = new QComboBox(page);
	m_appearance->setObjectName("appearance");
	m_appearance->addItem("Follow the desktop", int(theme::choice::system));
	m_appearance->addItem("Light", int(theme::choice::light));
	m_appearance->addItem("Dark", int(theme::choice::dark));
	const theme::choice now = settings_store::appearance();
	m_appearance->setCurrentIndex(m_appearance->findData(int(now)));
	// Applied as it is chosen rather than on OK: this one is visible, so seeing
	// it is how you decide whether you want it. Cancel puts back what was
	// stored, which is what makes trying one safe.
	connect(m_appearance, &QComboBox::currentIndexChanged, this, [this] {
		choose_scheme(
		  static_cast<theme::choice>(m_appearance->currentData().toInt()));
	});
	v->addWidget(settings_row(
	  "Colour scheme",
	  "Following the desktop is the default, and it keeps following: a system "
	  "that switches at sunset takes Hydra with it. Web pages pick this up when "
	  "Hydra next starts — the engine reads it once, at launch.",
	  m_appearance, page));

	v->addStretch(1);
}

// **The only control on this dialog that does something the moment you press
// it**, and the divergence is deliberate rather than an oversight.
//
// Everything else here is pending until OK, so that Cancel is the undo. That
// contract cannot be kept for a deletion: there is no undo for a cookie, so
// "pending until OK" would only mean the user pressed a button and could not
// tell whether anything had happened. A confirmation before, and a report of
// what actually went afterwards, are what stand in for Cancel here.
void settings_dialog::build_clear_section(QVBoxLayout *v, QWidget *page) {
	v->addWidget(section_heading("Clear browsing data", page));

	v->addWidget(dim_label(
	  "The settings above decide what sites may store from now on. This is the "
	  "only thing in Hydra that deletes what they have stored already, and it "
	  "cannot be undone. Your tabs, their history and the tree are not touched.",
	  page));

	if (!m_views) {
		v->addWidget(new QLabel("No web engine was supplied, so there is "
		                         "nothing here to clear.", page));
		return;
	}

	// Cookies and cache are on because they are what "clear browsing data"
	// means to almost everybody who goes looking for it. Visited links is off
	// because it is the one whose loss is purely cosmetic to most people and
	// genuinely wanted by some -- the purple-link trail is a readable list of
	// where you have been.
	m_clear_cookies = new QCheckBox(page);
	m_clear_cookies->setObjectName("clear_cookies");
	m_clear_cookies->setChecked(true);
	v->addWidget(settings_row(
	  "Cookies",
	  "Every site's cookies, which is every login the browser is holding. "
	  "Site storage -- localStorage, IndexedDB, service workers -- is not "
	  "included; the report below says where it is and why.",
	  m_clear_cookies, page));

	m_clear_cache = new QCheckBox(page);
	m_clear_cache->setObjectName("clear_cache");
	m_clear_cache->setChecked(true);
	v->addWidget(settings_row(
	  "Cached files",
	  "Pages, images and scripts kept on disk to make a revisit fast. Costs "
	  "nothing but a slower reload.",
	  m_clear_cache, page));

	// **Its own control, and off by default, because it is not a trace.**
	// `main_window::forget_shell_caches` states the rule this follows:
	// forgetting is about what browsing left behind, not about undoing
	// decisions -- and an annoyance report is something a person went to the
	// trouble of filing. So it is never swept along with cookies.
	//
	// It is here at all because it holds the host and the address that was
	// open, which is a record of where somebody has been by this project's own
	// description of it, and there was no way to remove one from inside Hydra:
	// `clear_host` and `clear_all` had no caller outside the tests.
	if (m_annoyances) {
		m_clear_reports = new QCheckBox(page);
		m_clear_reports->setObjectName("clear_reports");
		v->addWidget(settings_row(
		  "Reports of sites that annoyed you",
		  "What the Annoyed button recorded: the site, the page you were on "
		  "and what you chose to do. Yours rather than something a site left, "
		  "so it is never cleared unless you ask here.",
		  m_clear_reports, page));
	}

	m_clear_links = new QCheckBox(page);
	m_clear_links->setObjectName("clear_visited_links");
	v->addWidget(settings_row(
	  "Visited links",
	  "The record that colours a link as already followed. On a shared screen "
	  "it is a readable list of where the last person went.",
	  m_clear_links, page));

	m_clear_go = new QPushButton("&Clear now…", page);
	m_clear_go->setObjectName("clear_now");
	connect(m_clear_go, &QPushButton::clicked, this,
	         &settings_dialog::clear_browsing_data);
	auto *go_row = new QHBoxLayout;
	go_row->addStretch(1);
	go_row->addWidget(m_clear_go);
	v->addLayout(go_row);

	// Starts empty and is only ever filled by a completed clear. A label that
	// said something before anything had been done would be the blind claim
	// this whole section is written to avoid.
	m_clear_note = dim_label(QString(), page);
	v->addWidget(m_clear_note);
}

void settings_dialog::clear_browsing_data() {
	if (!m_views || !m_clear_cookies)
		return;

	web_view_factory::browsing_data what;
	what.cookies       = m_clear_cookies->isChecked();
	what.cache         = m_clear_cache->isChecked();
	what.visited_links = m_clear_links->isChecked();
	const bool reports = m_clear_reports && m_clear_reports->isChecked();
	if (!what.any() && !reports) {
		m_clear_note->setText("Nothing was ticked, so nothing was cleared.");
		return;
	}

	// Named one by one rather than "the selected items", because the whole
	// value of a confirmation is that it repeats the decision back in words.
	QStringList named;
	if (what.cookies)
		named << "cookies, and with them every login";
	if (what.cache)
		named << "cached files";
	if (what.visited_links)
		named << "the record of which links you have followed";
	if (reports)
		named << "every report you filed with the Annoyed button";

	QMessageBox box(this);
	box.setIcon(QMessageBox::Warning);
	box.setWindowTitle("Clear browsing data");
	box.setText("This deletes " + named.join(", ") + ".");
	box.setInformativeText(
	  "It applies to every site and cannot be undone. Your tabs, their history "
	  "and the tree are left alone.");
	box.setStandardButtons(QMessageBox::Yes | QMessageBox::Cancel);
	box.button(QMessageBox::Yes)->setText("Clear");
	// Cancel is the default button: the safe answer is the one a stray Return
	// lands on.
	box.setDefaultButton(QMessageBox::Cancel);
	if (box.exec() != QMessageBox::Yes)
		return;

	m_clear_go->setEnabled(false);
	m_clear_note->setText("Clearing…");

	// **Guarded, because the answer outlives the window.** None of these
	// stores empties synchronously, and this dialog is created on the stack
	// and exec()'d -- pressing Clear and then OK destroys it while the
	// deletion is still in flight. The factory is not, so the clear itself
	// finishes either way; what the guard prevents is writing the result into
	// a label that has been freed.
	// **Said before the backend answers, not after.** The shell's own caches
	// are cleared synchronously and the report may never arrive -- a store can
	// answer `unconfirmed` or nothing at all -- so hanging this off the
	// callback would make forgetting depend on a backend being talkative.
	emit browsing_data_cleared();
	if (reports)
		emit annoyance_reports_cleared();

	// **Nothing to ask the engine when only the reports were ticked.** Those
	// are the shell's own file; handing the backend an empty request would
	// make it answer about a clear it was never given.
	if (!what.any()) {
		m_clear_go->setEnabled(true);
		m_clear_note->setText("Your Annoyed reports were cleared.");
		return;
	}

	QPointer<settings_dialog> alive(this);
	m_views->clear_browsing_data(what, [alive](
	    const web_view_factory::clear_report &r) {
		if (!alive)
			return;
		alive->m_clear_go->setEnabled(true);
		alive->m_clear_note->setText(describe_clear(r));
	});
}

void settings_dialog::build_privacy_page(QWidget *page) {
	auto *v = new QVBoxLayout(page);

	auto *intro = new QLabel(
	  "What every site is allowed to do unless you have said otherwise for "
	  "that site. The shield in the toolbar sets exceptions per site, and an "
	  "exception always wins over what is chosen here.", page);
	intro->setWordWrap(true);
	v->addWidget(intro);

	if (!m_policy) {
		v->addWidget(new QLabel("No policy engine was supplied.", page));
		v->addStretch(1);
		return;
	}

	m_feature_combos.clear();
	for (int i = 0; i < policy::feature_count(); ++i)
		m_feature_combos.append(nullptr);

	// Build the groups in the order the table declares them, then sweep up
	// anything the table does not mention. The sweep is the part that matters:
	// it is what stops a newly added feature from being invisible here.
	QStringList order;
	for (const feature_group &fg : k_privacy_layout)
		if (!order.contains(QString::fromUtf8(fg.group)))
			order << QString::fromUtf8(fg.group);
	order << "Other";

	// Clearing goes directly under the cookie policy, which is where Firefox
	// puts it and for the reason the table above already gives: the question
	// "what may a site keep" and the question "get rid of what it kept" arrive
	// together, and until now this page could only answer the first.
	//
	// The name is matched against the table, so it follows the group if the
	// group is renamed -- and the flag is what stops it *vanishing* if the
	// group is renamed. A section that silently fails to appear because
	// somebody edited a string in a table is the same failure the "Other"
	// sweep below exists to prevent.
	bool clear_section_placed = false;

	// Checked rather than trusted, for the reason the shield's twin gives: the
	// cost of the table being short by one is a setting that silently cannot be
	// reached from this page, which is invisible from inside it.
	for (const QString &group_name : order) {
		QList<policy::feature> in_group;
		for (int i = 0; i < policy::feature_count(); ++i) {
			const auto f = static_cast<policy::feature>(i);
			QString mine = "Other";
			for (const feature_group &fg : k_privacy_layout)
				if (fg.f == f)
					mine = QString::fromUtf8(fg.group);
			if (mine == group_name)
				in_group << f;
		}
		if (in_group.isEmpty())
			continue;

		v->addWidget(section_heading(group_name, page));
		for (policy::feature f : in_group) {
			auto *combo = new QComboBox(page);
			// Global defaults are always allow or block. "Default" is what a
			// *site* says when it has no opinion and falls through to here, so
			// offering it at this level would be a setting that points at itself.
			// **"Default" is a choice too: the choice not to have one.** First,
			// saying what it means today, as Group Policy's "Not Configured" and
			// Chrome's "Block (default)" do. It follows the build, and only the
			// entries below it are written down, whatever they equal.
			const policy::setting built_in = m_policy->built_in_default(f);
			combo->addItem(QString("Default (%1)")
			                 .arg(built_in == policy::setting::allow ? "Allow"
			                      : built_in == policy::setting::ask ? "Ask each time"
			                                                         : "Block"),
			               int(policy::setting::unset));
			combo->addItem("Allow", int(policy::setting::allow));
			combo->addItem("Block", int(policy::setting::block));
			// **A third answer, on the features that can carry one.** Offered
			// only where `policy::can_ask` says a prompt exists, because
			// `is_allowed` grants on `allow` alone -- setting `ask` on a
			// feature nothing prompts for would be a control that silently
			// means Block, which is the worst of the three things it could do.
			//
			// Absent rather than greyed here, unlike the per-site dialog. That
			// one keeps a fixed entry count because its index *is* its meaning;
			// this one carries the setting in the item's data, so a row with
			// two entries and a row with three both read back correctly.
			if (policy::can_ask(f))
				combo->addItem("Ask each time", int(policy::setting::ask));
			const policy::setting cur = m_policy->chosen_default(f);
			// By data, not by position. It was `block ? 1 : 0`, which read an
			// `ask` default as Allow and then wrote that back on save -- the
			// setting would have been quietly widened by opening the page and
			// pressing OK without touching anything.
			const int at = combo->findData(int(cur));
			combo->setCurrentIndex(at >= 0 ? at : 0);
			// **Absent where it means nothing**, as an ask that nothing
			// prompts for is absent above. It was greyed, and a greyed
			// "Block" beside "Request desktop site" on the desktop read as
			// desktop sites being blocked, with the reason only in a tooltip
			// (try_look, 2026-11-02). The desktop already asks as a desktop;
			// the phone has no screen sharing to allow. The per-site shield
			// keeps its greyed row, since there the row's place is its
			// meaning.
#ifndef Q_OS_ANDROID
			const bool means_nothing = f == policy::feature::desktop_site;
#else
			const bool means_nothing = f == policy::feature::screen_share ||
			                           f == policy::feature::webrtc_local ||
			                           f == policy::feature::fingerprinting;
#endif
			if (means_nothing) {
				delete combo;
				continue;
			}
			combo->setObjectName(QString("feature_%1").arg(policy::feature_name(f)));
			m_feature_combos[int(f)] = combo;
			v->addWidget(settings_row(policy::feature_label(f),
			                           policy::feature_help(f), combo, page));
		}
		if (group_name == "Cookies and site data") {
			build_clear_section(v, page);
			clear_section_placed = true;
		}
	}
	if (!clear_section_placed)
		build_clear_section(v, page);

	// --- Search ------------------------------------------------------------
	//
	// **On the privacy page rather than a general one, because that is what it
	// is.** Everything else here decides what a site may do to you; this
	// decides who is told what you typed. Typing terms into the address bar
	// sends them somewhere, and the somewhere is the setting -- so it belongs
	// beside the permissions rather than beside the colour scheme.
	//
	// The control is the template itself rather than a menu of engines. The
	// stored value has always been a template, and a menu would either be a
	// second representation to keep in step with it or a list that quietly
	// refuses whatever is not on it. A self-hosted SearxNG is a first-class
	// answer here and would never have earned a menu entry.
	v->addWidget(section_heading("Search", page));
	m_search_engine = new QLineEdit(page);
	put_value(m_search_engine, settings_store::search_engine());
	m_search_engine->setObjectName("search_engine");
	m_search_engine->setPlaceholderText(settings_store::default_search_engine());
	v->addWidget(settings_row(
	  "Search engine",
	  "Where the address bar sends what you type when it is not an address. "
	  "%1 stands for the terms, url-encoded. The default asks least of you: "
	  "no account, and no profile built from what you search for.",
	  m_search_engine, page, true));

	// The one thing that can be typed here and silently do nothing. `%1` is
	// where the terms go, so a template without it searches for the empty
	// string on every query -- a request that goes out and a results page that
	// comes back, with no sign anything is wrong. Said as it is typed rather
	// than on OK, because the mistake is invisible afterwards.
	m_search_note = dim_label(QString(), page);
	v->addWidget(m_search_note);
	auto say_if_broken = [this] {
		const bool ok = m_search_engine->text().contains("%1");
		m_search_note->setText(
		  ok ? QString()
		     : QString("No %1 in the template, so there is nowhere to put the "
		                "terms. The address bar will say so rather than search."));
	};
	connect(m_search_engine, &QLineEdit::textChanged, this, say_if_broken);
	say_if_broken();

	// **The switch the autofill feature's own description already promised.**
	// `policy.cpp` says autofill is "limited to HTTPS pages unless that
	// requirement is turned off", and until this there was nothing to turn it
	// off with: `autofill_controller::set_https_only` existed and its only
	// caller in the tree was a test.
	//
	// On this page rather than beside the permission tri-states, because it is
	// not a per-site answer -- it is one rule about where a password may be
	// typed at all, and the tri-state for autofill governs *whether*, not
	// *where*.
	v->addWidget(section_heading("Autofill", page));
	m_autofill_https = new QCheckBox(page);
	m_autofill_https->setObjectName("autofill_https_only");
	v->addWidget(settings_row(
	  "Only fill passwords on HTTPS pages",
	  "Filling a saved password into a page served over plain HTTP puts it on "
	  "the wire, where anything between you and the site can read it. Turn "
	  "this off only for something like a printer or a router on your own "
	  "network that offers no HTTPS at all.",
	  m_autofill_https, page));

	v->addWidget(section_heading("Push messages", page));
	m_push = new QCheckBox(page);
	m_push->setObjectName("push_messages");
	v->addWidget(settings_row(
	  "Let sites send notifications while none of their pages is open",
	  "A site you have allowed notifications can then ask to be woken by its "
	  "own servers -- Facebook does this for new messages -- and show a "
	  "notification the moment something arrives, with no page of it open. "
	  "It goes through Google's push service: once a site has asked, Hydra "
	  "keeps a connection to Google open while it runs. Off, nothing is "
	  "woken, and a site only notifies while one of its pages is open.",
	  m_push, page));

	// --- Site exceptions ---------------------------------------------------
	//
	// The page above says an exception always wins over what is chosen here,
	// and until now there was nowhere to see one. The only way to find out that
	// JavaScript had been blocked on some site months ago was to go back to that
	// site and open the shield -- which is fine if you remember which site, and
	// useless otherwise. Every browser with per-site permissions grew this list
	// for the same reason.
	v->addWidget(section_heading("Site exceptions", page));
	m_exception_note = dim_label(QString(), page);
	v->addWidget(m_exception_note);

	m_exceptions = new QTreeWidget(page);
	m_exceptions->setObjectName("site_exceptions");
	m_exceptions->setHeaderLabels({ "Site", "What differs from the defaults" });
	m_exceptions->setRootIsDecorated(false);
	m_exceptions->setSelectionMode(QAbstractItemView::ExtendedSelection);
	// **Five rows and a header, rather than 120 pixels of whatever fits.**
	//
	// 120 was five rows at this machine's font -- header 21 plus 5 x 17 plus
	// the frame -- so this says what it already meant. What it did not
	// survive is a font that is not this one: measured at 1.5x it showed
	// three rows and at 2x it showed two, which is backwards, since somebody
	// who has made the text bigger has not asked for a shorter list. Android
	// and every desktop accessibility setting are exactly that case.
	m_exceptions->setMinimumHeight(
	  m_exceptions->header()->sizeHint().height()
	  + 5 * m_exceptions->fontMetrics().height() + 8);
	v->addWidget(m_exceptions);

	m_exception_drop = new QPushButton("&Remove selected", page);
	m_exception_drop->setObjectName("drop_exception");
	m_exception_drop->setEnabled(false);
	m_exception_drop->setToolTip(
	  "The site falls back to the defaults above. Applied when you press OK.");
	connect(m_exceptions, &QTreeWidget::itemSelectionChanged, this, [this] {
		m_exception_drop->setEnabled(!m_exceptions->selectedItems().isEmpty());
	});
	connect(m_exception_drop, &QPushButton::clicked, this, [this] {
		for (QTreeWidgetItem *it : m_exceptions->selectedItems())
			m_dropped_patterns.insert(it->text(0));
		rebuild_exceptions();
	});
	auto *drop_row = new QHBoxLayout;
	drop_row->addStretch(1);
	drop_row->addWidget(m_exception_drop);
	v->addLayout(drop_row);
	rebuild_exceptions();

	// --- All of it in one file ----------------------------------------------
	v->addWidget(section_heading("Settings file", page));
	m_bundle_note = dim_label(
	  "Everything on these pages, plus the site exceptions above and the "
	  "accepted filter rules, in one INI file you can read, edit and carry to "
	  "another machine.\n\nIt does not include your tabs, which have their own "
	  "file, the Claude API key, which is never written to disk, or the "
	  "learned site rules — those are imported on the Filters page, where each "
	  "one is reviewed before it takes effect.", page);
	v->addWidget(m_bundle_note);

	auto *bundle_row = new flow_layout;
	auto *do_export = new QPushButton("E&xport all settings…", page);
	do_export->setObjectName("settings_export");
	auto *do_import = new QPushButton("Im&port settings…", page);
	do_import->setObjectName("settings_import");
	connect(do_export, &QPushButton::clicked, this, &settings_dialog::export_settings);
	connect(do_import, &QPushButton::clicked, this, &settings_dialog::import_settings);
	bundle_row->addWidget(do_export);
	bundle_row->addWidget(do_import);
	v->addLayout(bundle_row);

	// What used to be a footnote about cookie consent banners is now the
	// description on that row itself, where somebody reading that row will see
	// it. The one thing the row has no space for is the consequence, which is
	// worth keeping because it surprises people.
	auto *note = dim_label(
	  "Answering a consent banner allows that site's own cookies: the answer "
	  "is itself stored in a cookie, and would otherwise be forgotten on every "
	  "visit.", page);
	v->addSpacing(10);
	v->addWidget(note);

	v->addStretch(1);
}


void settings_dialog::update_restore_button() {
	if (!m_restore || !m_categories)
		return;
	const int page = m_categories->currentRow();
	// The text as it is. These are list items, which have no mnemonics, so the
	// ampersand in "Privacy & security" is an ampersand -- stripping it left
	// "Privacy  security" with two spaces in the button, which is what a
	// screenshot showed and no assertion would have.
	const QString name = page >= 0 ? m_categories->item(page)->text() : QString();

	// The filters page holds learned data rather than preferences: accepted
	// filter rules and consent wording this machine worked out. "Defaults" for
	// those would mean deleting them, which is not what a Restore Defaults
	// button means anywhere else, so the button says why it is off rather than
	// being mysteriously grey.
	const bool resettable = name != "Filters";
	m_restore->setEnabled(resettable);
	// Escaped for a *button*, where an ampersand is a mnemonic and would be
	// eaten -- "Privacy & security" came out as "Privacy &security" with an
	// underlined s. A list item needs the literal character and a button needs
	// it doubled, which is why the escaping belongs here rather than in the name.
	QString label = name;
	label.replace("&", "&&");
	// **The page name comes out of the button in the narrow layout**, because
	// there it is already on screen: the categories are a dropdown sitting
	// directly above this control, with the current page's name in it. The
	// button repeats it in the one mode with the least room.
	//
	// **And it is what decides whether this dialog fits on a phone.** Measured
	// with a control -- the same dialog, the same narrow layout, the label
	// forced long:
	//
	//     "Restore Privacy & security defaults"  201px   dialog minimum 395
	//     "Restore defaults"                      99px   dialog minimum 293
	//
	// The button box is the widest thing in the outer layout, this button is
	// the widest thing in the button box, and the page's name is in it -- so
	// the floor of the whole window was set by whichever page happened to have
	// the longest name. A phone is 360 logical pixels: at 395 the dialog did
	// not fit on one, and at 293 it does.
	const bool narrow = m_category_pick && m_category_pick->isVisible();
	m_restore->setText(resettable && !narrow
	                     ? QString("Restore %1 defaults").arg(label)
	                     : QStringLiteral("Restore defaults"));
	m_restore->setToolTip(
	  resettable
	    ? QString("Put the %1 page back to a fresh install's settings. "
	               "Nothing is written until you press OK, so Cancel undoes "
	               "it.").arg(name)
	    : QStringLiteral("The filters page holds rules learned on this "
	                      "machine, not preferences — remove them "
	                      "individually rather than all at once."));
}

void settings_dialog::restore_page_defaults(int page) {
	if (!m_categories || page < 0 || page >= m_categories->count())
		return;
	const QString name = m_categories->item(page)->text();

	// "Default" means what a freshly built object holds before anything has
	// been stored -- the same values the program runs on the first time it is
	// started. Reading them from a new instance rather than from a second table
	// of constants is what keeps the two from drifting apart.
	if (name.startsWith("Privacy")) {
		for (int i = 0; i < m_feature_combos.size(); ++i) {
			QComboBox *c = m_feature_combos[i];
			if (!c)
				continue;
			// Back to following, not to today's values.
			const int at = c->findData(int(policy::setting::unset));
			c->setCurrentIndex(at >= 0 ? at : 0);
		}
		// **The search engine is on this page and was not being reset.**
		// The button says "Restore Privacy & security defaults" and left the
		// one control on it that sends what somebody typed to a third party
		// exactly where it was -- which is the setting they would most likely
		// have pressed that button to undo.
		if (m_search_engine)
			put_value(m_search_engine, settings_store::default_search_engine());
		// The controller's own default, named on the class rather than
		// retyped here -- the same rule as the fresh objects the pages below
		// read, without constructing one that needs a bridge and a policy.
		if (m_autofill_https)
			m_autofill_https->setChecked(
			  autofill_controller::k_https_only_default);
		if (m_push)
			m_push->setChecked(false);
		// Site exceptions are deliberately left alone. They are decisions about
		// particular sites rather than defaults, they each have their own
		// Remove, and quietly discarding them behind a button labelled
		// "defaults" would be the kind of surprise this project keeps out.
	} else if (name.startsWith("Appearance")) {
		// Back to following the desktop, and applied at once, because that
		// is how this control behaves everywhere else on the page.
		if (m_appearance)
			m_appearance->setCurrentIndex(
			  m_appearance->findData(int(theme::choice::system)));
	} else if (name.startsWith("Media")) {
		player_launcher fresh;
		m_custom_cmd->clear();
		m_custom_terminal->setChecked(false);
		if (m_ytdlp_auto)
			m_ytdlp_auto->setChecked(true);
		if (m_terminal)
			m_terminal->clear();
		for (QRadioButton *b : m_player_buttons)
			if (b->property("player_id").toString() == fresh.selected()) {
				b->setChecked(true);
				break;
			}
	} else if (name.startsWith("Downloads")) {
		download_manager fresh;
		put_value(m_dir, fresh.directory());
		fill_route_choices(QString());
		m_mix_files->setChecked(true);
		if (m_torrents) {
			// The torrent knobs read their defaults from a fresh source, which
			// is only constructible when the build has libtorrent -- and when it
			// does not, those controls are disabled anyway.
			torrent_download_source fresh_t;
			m_conn_global->setValue(fresh_t.connection_limit_global());
			m_conn_torrent->setValue(fresh_t.connection_limit_per_torrent());
			m_seed_ratio->setValue(fresh_t.seed_ratio());
			put_value(m_interfaces, fresh_t.listen_interfaces());
			m_sequential->setChecked(fresh_t.sequential());
			m_port_mapping->setChecked(fresh_t.port_mapping());
		}
	} else if (name.startsWith("Tabs")) {
		if (m_live_views)
			m_live_views->setValue(main_window::k_default_live_views);
		if (m_preload_bg)
			m_preload_bg->setChecked(true);
		if (m_ask_delete)
			m_ask_delete->setChecked(false);
	} else if (name.startsWith("Kiosk")) {
		const kiosk_config d;   // the struct's own initialisers are the defaults
		put_value(m_kiosk_home, d.home.toString());
		m_kiosk_w->setValue(d.design_size.isValid() ? d.design_size.width() : 0);
		m_kiosk_h->setValue(d.design_size.isValid() ? d.design_size.height() : 0);
		m_kiosk_scale->setCurrentIndex(m_kiosk_scale->findData(int(d.scale)));
		m_kiosk_fit->setCurrentIndex(m_kiosk_fit->findData(int(d.fit)));
		// Centre, which is `kiosk_config`'s own initialiser. Restoring the
		// page's defaults and leaving one control at whatever it happened to
		// hold is the same half-finished shape this whole entry is about.
		m_kiosk_align->setCurrentIndex(m_kiosk_align->findData(1 * 3 + 1));
		m_kiosk_cursor->setChecked(d.hide_cursor);
		m_kiosk_idle->setValue(d.idle_reset_seconds);
		m_kiosk_dog->setChecked(d.watchdog);
		m_kiosk_escape->setChecked(d.allow_escape);
		m_kiosk_clear->setChecked(d.clear_between_sessions);
	} else if (name.startsWith("AI")) {
		ollama_provider fresh_local;
		claude_provider fresh_remote;
		put_value(m_ollama_url, fresh_local.endpoint().toString());
		put_value(m_ollama_model, fresh_local.model());
		m_probe_timeout->setValue(fresh_local.probe_timeout());
		put_value(m_claude_model, fresh_remote.model());
		m_ai_auto->setChecked(true);
		m_routine_ai->setCurrentIndex(m_routine_ai->findData(int(ai_choice::local_only)));
		m_routine_model->clear();
		// The API key is not touched: it was never stored, so it has no default
		// to go back to, and clearing it would throw away something the user
		// typed this session for no gain.
	}

	update_custom_state();
	update_ai_state();
}

void settings_dialog::export_settings() {
	const QString path = QFileDialog::getSaveFileName(
	  this, "Export settings", QDir::homePath() + "/hydra-settings.ini",
	  "Settings files (*.ini)");
	if (path.isEmpty())
		return;

	// The controls first. Exporting before applying would write the settings as
	// they were when the window opened, which is the one thing nobody means by
	// "export what I have".
	apply();
	apply_kiosk();
	const settings_bundle::summary s =
	  settings_bundle::write(path, m_policy, m_filters);
	m_bundle_note->setText(
	  s.ok() ? QString("Wrote %1 to %2.").arg(s.describe(), path)
	         : QString("<b>%1</b>").arg(s.error.toHtmlEscaped()));
}

void settings_dialog::import_settings() {
	const QString path = QFileDialog::getOpenFileName(
	  this, "Import settings", QDir::homePath(), "Settings files (*.ini)");
	if (path.isEmpty())
		return;

	const settings_bundle::summary s =
	  settings_bundle::read(path, m_policy, m_filters);
	if (!s.ok()) {
		m_bundle_note->setText(QString("<b>%1</b>").arg(s.error.toHtmlEscaped()));
		return;
	}

	// The dialog is now showing what was here before the file was read, so the
	// controls are refilled from what the import actually applied. Without this
	// the window would still say "allow" over a policy that now says "block",
	// and pressing OK would write the stale answer back over the import.
	load();
	rebuild_exceptions();
	rebuild_filter_list();
	m_bundle_note->setText(QString("Read %1 from %2.").arg(s.describe(), path));
}

void settings_dialog::rebuild_exceptions() {
	if (!m_exceptions)
		return;
	m_exceptions->clear();
	if (!m_policy) {
		m_exception_note->setText("No policy engine was supplied.");
		return;
	}

	int shown = 0;
	for (const policy_engine::rule &r : m_policy->rules()) {
		if (m_dropped_patterns.contains(r.pattern))
			continue;
		// A rule that expresses nothing is not an exception. They exist because
		// clearing the last feature of a rule leaves the rule behind, and
		// listing it would offer the user something to remove that is not there.
		QStringList said;
		for (int i = 0; i < policy::feature_count(); ++i) {
			const auto f = static_cast<policy::feature>(i);
			const policy::setting st = policy::get_setting(r.bits, f);
			if (st == policy::setting::unset)
				continue;
			// `setting_word`, not a two-way ternary. The ternary called `ask`
			// "block", which is the same class of quiet lie as the combo above
			// and harder to notice, since this list is read rather than edited.
			said << QString("%1: %2").arg(
			  policy::feature_label(f),
			  QString::fromLatin1(policy::setting_word(st)));
		}
		if (said.isEmpty())
			continue;
		auto *it = new QTreeWidgetItem(m_exceptions);
		it->setText(0, r.pattern);
		it->setText(1, said.join(", "));
		++shown;
	}
	for (int i = 0; i < 2; ++i)
		m_exceptions->resizeColumnToContents(i);

	m_exception_note->setText(
	  shown == 0
	    ? QStringLiteral("No site has an exception yet. The shield in the "
	                      "toolbar makes one for the site you are on.")
	    : QString("%1 site%2 with settings of their own. Removing one sends "
	               "that site back to the defaults above.")
	          .arg(shown)
	          .arg(shown == 1 ? "" : "s"));
	if (!m_dropped_patterns.isEmpty())
		m_exception_note->setText(
		  m_exception_note->text() +
		  QString(" %1 marked for removal when you press OK.")
		      .arg(m_dropped_patterns.size()));
}

void settings_dialog::set_subscription_updater(subscription_updater *up) {
	m_sub_updater = up;
	if (up)
		connect(up, &subscription_updater::updated, this,
		         [this](int, int) { schedule_subscriptions_rebuild(); });
	rebuild_subscriptions();
}

void settings_dialog::write_subscriptions(const QList<subscription> &subs) {
	if (!m_sub_updater)
		return;
	if (!m_sub_updater->set_subscriptions(subs))
		m_subs_note->setText("The subscription list could not be saved, so "
		                      "this holds for the session only.");
	schedule_subscriptions_rebuild();
	emit subscriptions_changed();
}

// **The rebuild is deferred, and that is a crash fix rather than tidiness.**
// `QTreeWidget::itemChanged` is emitted from inside
// `QStyledItemDelegate::editorEvent`, with `QAbstractItemView::edit` and
// `mouseReleaseEvent` still on the stack. The handler below writes the
// touched box straight back, which is right -- but the write rebuilt the
// tree, and `rebuild_subscriptions` calls `clear()`, which deletes every
// `QTreeWidgetItem` including the one Qt resumes on when the handler
// returns.
//
// Measured from a real backtrace: SIGSEGV inside libQt6Widgets below
// `QStyledItemDelegate::editorEvent`, with no frame of ours anywhere under
// `QDialog::exec()` -- which is what handing Qt a freed item looks like from
// outside, because by then we have already returned.
//
// It survived the suite because the refill allocates a row the same size as
// the one just freed, so the address usually comes straight back and a stale
// pointer lands on the new item. `test_probe_ui` puts a sentinel in a column
// the handler ignores, which a fresh row cannot carry whatever address it
// lands on.
void settings_dialog::schedule_subscriptions_rebuild() {
	if (!m_subs_rebuild_timer) {
		m_subs_rebuild_timer = new QTimer(this);
		m_subs_rebuild_timer->setSingleShot(true);
		m_subs_rebuild_timer->setInterval(0);
		connect(m_subs_rebuild_timer, &QTimer::timeout, this,
		         [this] { rebuild_subscriptions(); });
	}
	m_subs_rebuild_timer->start();
}

void settings_dialog::rebuild_subscriptions() {
	if (!m_subs_view)
		return;
	m_filling_subs = true;
	m_subs_view->clear();
	if (m_sub_updater) {
		for (const subscription &s : m_sub_updater->subscriptions()) {
			auto *row = new QTreeWidgetItem(m_subs_view);
			row->setText(0, s.name.isEmpty() ? s.url.host() : s.name);
			row->setToolTip(0, s.url.toString());
			row->setFlags(row->flags() | Qt::ItemIsUserCheckable);
			row->setCheckState(0, s.enabled ? Qt::Checked : Qt::Unchecked);
			// **The trust box, off unless somebody ticked it.** Its own
			// tooltip rather than only the column's, because this is the one
			// box on the page that lets a subscribed file act on a page's
			// behalf, and a person meeting it on a row should not have to go
			// looking for what it means.
			row->setCheckState(1, s.trusted ? Qt::Checked : Qt::Unchecked);
			row->setToolTip(1,
			  "Let this list's trusted scriptlets run. Those can write a "
			  "cookie, set a value the page reads, or replace what a request "
			  "answers -- things done on the page's behalf rather than kept "
			  "from it. Tick it for a publisher you trust; the rest of the "
			  "list works either way.");
			row->setText(2, s.fetched.isValid()
			                  ? QLocale().toString(s.fetched,
			                                        QLocale::ShortFormat)
			                  : QStringLiteral("never"));
			row->setText(3, s.note);
		}
	}
	m_subs_view->resizeColumnToContents(0);
	m_subs_view->resizeColumnToContents(1);
	m_subs_view->resizeColumnToContents(2);
	m_filling_subs = false;
	m_subs_remove->setEnabled(false);
}

void settings_dialog::build_filter_page(QWidget *page) {
	auto *v = new QVBoxLayout(page);
	auto *intro = new QLabel(
	  "Rules accepted from the filter-evolution loop (Tools → Evolve Ad "
	  "Filters). Until now a rule could be accepted but never taken back "
	  "except by editing the file by hand — which is a poor answer for a list "
	  "built by accepting proposals one at a time, since the design assumes "
	  "some will turn out wrong.", page);
	intro->setWordWrap(true);
	v->addWidget(intro);

	m_filter_view = new QTreeWidget(page);
	m_filter_view->setObjectName("filters");
	m_filter_view->setColumnCount(3);
	m_filter_view->setHeaderLabels({ "Rule", "Applies to", "Why" });
	m_filter_view->setRootIsDecorated(false);
	v->addWidget(m_filter_view, 1);

	auto *row = new QHBoxLayout;
	m_filter_remove = new QPushButton("&Remove selected", page);
	m_filter_remove->setObjectName("filter_remove");
	m_filter_remove->setEnabled(false);
	row->addWidget(m_filter_remove);
	row->addStretch(1);
	v->addLayout(row);

	m_filter_note = new QLabel(page);
	m_filter_note->setObjectName("filter_note");
	m_filter_note->setWordWrap(true);
	v->addWidget(m_filter_note);

	// --- Subscribed lists (architecture doc sec 12.5) -------------------
	v->addWidget(section_heading("Subscribed lists", page));
	auto *subs_intro = new QLabel(
	  "Upstream filter lists, kept apart from the rules above so that an "
	  "update never touches what you accepted here. A fetch that does not "
	  "come back as a filter list is refused and the copy in hand stays in "
	  "force. What this build takes from a list is counted beside it: "
	  "exceptions, rules carrying options and scriptlets are read and not "
	  "enforced, so the number is what is working rather than what the file "
	  "holds. A few scriptlets act on a page's behalf rather than keeping "
	  "something from it, and those run only for a list you have ticked as "
	  "trusted; they are counted beside the rest when they are left out.",
	  page);
	subs_intro->setWordWrap(true);
	v->addWidget(subs_intro);

	m_subs_view = new QTreeWidget(page);
	m_subs_view->setObjectName("subscriptions");
	m_subs_view->setColumnCount(4);
	m_subs_view->setHeaderLabels({ "List", "Trusted", "Last fetch",
	                                "What this build took" });
	m_subs_view->setRootIsDecorated(false);
	v->addWidget(m_subs_view, 1);

	auto *srow = new QHBoxLayout;
	auto *subs_add = new QPushButton("&Add...", page);
	subs_add->setObjectName("subs_add");
	srow->addWidget(subs_add);
	m_subs_remove = new QPushButton("Re&move", page);
	m_subs_remove->setObjectName("subs_remove");
	m_subs_remove->setEnabled(false);
	srow->addWidget(m_subs_remove);
	auto *subs_update = new QPushButton("&Update now", page);
	subs_update->setObjectName("subs_update");
	srow->addWidget(subs_update);
	srow->addStretch(1);
	v->addLayout(srow);

	m_subs_note = new QLabel(page);
	m_subs_note->setObjectName("subs_note");
	m_subs_note->setWordWrap(true);
	v->addWidget(m_subs_note);

	connect(m_subs_view, &QTreeWidget::itemSelectionChanged, this, [this] {
		m_subs_remove->setEnabled(
		  m_sub_updater && !m_subs_view->selectedItems().isEmpty());
	});

	// **Both checkboxes are written straight back.** A setting that takes
	// effect only when some other button is pressed is a setting people
	// believe they have changed.
	connect(m_subs_view, &QTreeWidget::itemChanged, this,
	         [this](QTreeWidgetItem *item, int column) {
		if (m_filling_subs || !m_sub_updater || (column != 0 && column != 1))
			return;
		const int row = m_subs_view->indexOfTopLevelItem(item);
		QList<subscription> subs = m_sub_updater->subscriptions();
		if (row < 0 || row >= subs.size())
			return;
		if (column == 1) {
			// **Trusting a list changes what this build keeps from a body it
			// already has**, so the cached copy is re-read rather than
			// waiting for the next fetch: the scriptlets that were dropped
			// are in the file on disk, and a person who has just ticked the
			// box is owed the effect now. `subscriptions_changed` is what
			// `write_subscriptions` emits, and the shell re-reads every
			// cached list on it.
			subs[row].trusted = item->checkState(1) == Qt::Checked;
			write_subscriptions(subs);
			return;
		}
		subs[row].enabled = item->checkState(0) == Qt::Checked;
		write_subscriptions(subs);
		// Newly enabled with nothing cached has nothing to enforce until it
		// has been fetched, so it is fetched rather than left looking on.
		if (subs.at(row).enabled && subs.at(row).fetched.isNull())
			m_sub_updater->update(true);
	});

	connect(subs_add, &QPushButton::clicked, this, [this] {
		if (!m_sub_updater)
			return;
		bool ok = false;
		const QString typed =
		  QInputDialog::getText(this, "Add a subscribed list",
		                         "Address of the filter list:",
		                         QLineEdit::Normal, QString(), &ok).trimmed();
		if (!ok || typed.isEmpty())
			return;
		const QUrl url(typed);
		if (!url.isValid() || (url.scheme() != QLatin1String("https") &&
		                        url.scheme() != QLatin1String("http"))) {
			m_subs_note->setText("That is not an http or https address.");
			return;
		}
		QList<subscription> subs = m_sub_updater->subscriptions();
		for (const subscription &s : subs) {
			if (s.url != url)
				continue;
			m_subs_note->setText("That list is already subscribed.");
			return;
		}
		subscription s;
		// **A name from the address rather than a second prompt.** The file's
		// own name where it has one, the host where it does not -- both are
		// what somebody would have typed, and neither is worth a dialog.
		s.name = url.fileName().isEmpty() ? url.host() : url.fileName();
		s.url  = url;
		s.file = filter_subscription::mint_cache_name(m_sub_updater->dir(),
		                                               s.name);
		subs.push_back(s);
		write_subscriptions(subs);
		// Fetched at once: somebody who has just typed a url should find out
		// now whether it was the right one, not in a day.
		if (m_sub_updater->update(true) > 0)
			m_subs_note->setText(QString("Added %1, and fetching it now.")
			                          .arg(s.name));
	});

	connect(m_subs_remove, &QPushButton::clicked, this, [this] {
		if (!m_sub_updater || m_subs_view->selectedItems().isEmpty())
			return;
		const int row =
		  m_subs_view->indexOfTopLevelItem(m_subs_view->selectedItems().first());
		QList<subscription> subs = m_sub_updater->subscriptions();
		if (row < 0 || row >= subs.size())
			return;
		const subscription gone = subs.takeAt(row);
		// **The cached body goes with it, by the name the index gave it.** A
		// body nothing references is debris, and this is a file this program
		// wrote into a directory it made -- named, not matched.
		if (!gone.file.isEmpty())
			QFile::remove(QDir(m_sub_updater->dir()).filePath(gone.file));
		write_subscriptions(subs);
		m_subs_note->setText(QString("Removed %1. The rules it contributed are "
		                              "gone with it; yours are untouched.")
		                          .arg(gone.name));
	});

	connect(subs_update, &QPushButton::clicked, this, [this] {
		if (!m_sub_updater)
			return;
		const int due = m_sub_updater->update(true);
		m_subs_note->setText(due > 0
		  ? QString("Fetching %1 list(s)...").arg(due)
		  : QString("Nothing to fetch: no list here is enabled with an "
		             "address."));
	});

	connect(m_filter_view, &QTreeWidget::itemSelectionChanged, this, [this] {
		m_filter_remove->setEnabled(!m_filter_view->selectedItems().isEmpty());
	});
	connect(m_filter_remove, &QPushButton::clicked, this, [this] {
		const auto sel = m_filter_view->selectedItems();
		if (sel.isEmpty() || !m_filters)
			return;
		// Removed from the list *and* written out here rather than at OK. A rule
		// that is blocking something now should stop blocking it now, and the
		// alternative is a window where pressing Cancel silently restores rules
		// the user watched disappear.
		bool wrote = true;
		if (m_filters->remove(sel.first()->text(0)) && !m_filters_path.isEmpty())
			wrote = m_filters->save(m_filters_path);
		rebuild_filter_list();
		// **Set after the rebuild, which writes this label itself.** And worth
		// saying at all because of the immediacy above: the rule is off now,
		// so without a word the list looks correct and quietly disagrees with
		// the disk until the next launch puts the rule back.
		if (!wrote)
			m_filter_note->setText(
			    "Removed for this session only — the filter list could not be "
			    "saved, so this rule returns next launch.");
	});

	rebuild_filter_list();

	// The second corpus, on the same page because it is the same kind of thing:
	// small perishable facts about how sites behave, kept as data so they can be
	// corrected without a release -- and, in the stated direction, exchanged.
	// A heading and a dimmed line rather than a titled box: the page above it
	// is already a heading and a table, and one bordered frame among them looks
	// like the frame means something.
	auto *rules_box = new QWidget(page);
	auto *rv = new QVBoxLayout(rules_box);
	rv->setContentsMargins(0, 0, 0, 0);
	rv->addWidget(section_heading("Learned site rules", rules_box));
	rv->addWidget(dim_label(
	  "Consent-banner wording and ad-blocker detector names learned on this "
	  "machine. Built-in rules are not listed: they come from the program and "
	  "cannot be edited here.", rules_box));

	m_rules_view = new QTreeWidget(rules_box);
	m_rules_view->setObjectName("site_rules");
	m_rules_view->setColumnCount(5);
	m_rules_view->setHeaderLabels(
	  { "Rule", "Kind", "Applies to", "Status", "From" });
	m_rules_view->setRootIsDecorated(false);
	rv->addWidget(m_rules_view, 1);

	// Five buttons that wrap rather than squeeze. A QHBoxLayout's minimum is
	// the sum of its children, so at any width below that it shrinks all of
	// them past their labels -- the failure `flow_layout` was written for.
	auto *rrow = new flow_layout;
	m_rules_remove = new QPushButton("R&emove", rules_box);
	m_rules_remove->setObjectName("rules_remove");
	m_rules_remove->setEnabled(false);
	rrow->addWidget(m_rules_remove);
	m_rules_copy = new QPushButton("&Copy the flagged ones", rules_box);
	m_rules_copy->setObjectName("rules_copy");
	rrow->addWidget(m_rules_copy);
	auto *rules_export = new QPushButton("E&xport…", rules_box);
	rules_export->setObjectName("rules_export");
	rrow->addWidget(rules_export);
	auto *rules_import = new QPushButton("&Import…", rules_box);
	rules_import->setObjectName("rules_import");
	rrow->addWidget(rules_import);
	auto *rules_forget = new QPushButton("Forget imported", rules_box);
	rules_forget->setObjectName("rules_forget");
	rrow->addWidget(rules_forget);

	// The safety valve. If a rule set turns out to be careless or hostile,
	// undoing it has to be one action rather than a hunt through a list -- and
	// it must not take the user's own rules with it, which is the reason
	// `imported` is a separate field rather than something inferred.
	connect(rules_forget, &QPushButton::clicked, this, [this] {
		if (!m_consent)
			return;
		site_rules kept = m_consent->rules();
		const int gone = kept.forget_imported();
		m_consent->set_rules(kept);
		bool wrote = true;
		if (!m_rules_path.isEmpty())
			wrote = kept.save(m_rules_path);
		rebuild_site_rules();
		m_rules_note->setText(
		  !wrote ? QString("Forgot them for this session only — the rules could "
		                    "not be saved, so they return next launch.")
		  : gone == 0
		  ? QString("Nothing had been imported.")
		  : QString("Forgot %1 imported rule%2. What you learned here is "
		             "untouched.").arg(gone).arg(gone == 1 ? "" : "s"));
	});

	// Sharing, in the only form it takes for now: a file someone sends. The
	// transport is deliberately undecided -- what a received rule has to prove is
	// the part that had to be right first, and that does not change when the
	// bytes eventually arrive some other way.
	connect(rules_export, &QPushButton::clicked, this, [this] {
		if (!m_consent)
			return;
		const QString path = QFileDialog::getSaveFileName(
		  this, "Export learned rules", QString(), "Rule files (*.json)");
		if (path.isEmpty())
			return;
		QFile f(path);
		if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
			m_rules_note->setText("Could not write that file.");
			return;
		}
		// **Written, then said so** -- it used to announce the export with
		// `write`'s result discarded, so a full disk or a quota produced a
		// short file under the word "Exported". QFile buffers, so the count
		// alone does not answer; the flush is where a write error surfaces.
		const QByteArray json =
		  QJsonDocument(m_consent->rules().export_learned())
		      .toJson(QJsonDocument::Indented);
		if (f.write(json) != json.size() || !f.flush()) {
			m_rules_note->setText(
			  QString("Could not write all of that file (%1). What is on disk "
			           "is incomplete.").arg(f.errorString()));
			return;
		}
		m_rules_note->setText(QString("Exported to %1.").arg(path));
	});
	connect(rules_import, &QPushButton::clicked, this, [this] {
		if (!m_consent)
			return;
		const QString path = QFileDialog::getOpenFileName(
		  this, "Import rules", QString(), "Rule files (*.json)");
		if (path.isEmpty())
			return;
		QFile f(path);
		if (!f.open(QIODevice::ReadOnly)) {
			m_rules_note->setText("Could not read that file.");
			return;
		}
		// A file that is not JSON is not a file with no rules in it, and
		// both arrive here as an empty object. Told apart, because the two
		// need different things of the person: one is the wrong file, the
		// other is a file that says nothing.
		QJsonParseError perr{};
		const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &perr);
		if (perr.error != QJsonParseError::NoError || !doc.isObject()) {
			m_rules_note->setText(
			  QString("That file is not a rule file (%1).").arg(perr.errorString()));
			return;
		}
		const site_rules::import_result got =
		  site_rules::judge_import(doc.object(), QFileInfo(path).fileName());

		// Nothing is added by opening a file. What survived the check is shown,
		// and adding it is a second, deliberate act -- a rule set from elsewhere
		// is a licence to click buttons on pages you are signed into, and that
		// is not something to acquire by browsing to a filename.
		QString msg;
		if (!got.accepted.isEmpty())
			msg += QString("%1 rule(s) passed the safety check.\n")
			           .arg(got.accepted.size());
		for (const QString &why : got.refused)
			msg += "Refused: " + why + "\n";
		if (got.accepted.isEmpty()) {
			QMessageBox::information(this, "Import rules",
			                          msg.isEmpty() ? "Nothing to import." : msg);
			m_rules_note->setText("Nothing was imported.");
			return;
		}
		msg += "\nAdd them?";
		if (QMessageBox::question(this, "Import rules", msg) != QMessageBox::Yes)
			return;
		site_rules merged = m_consent->rules();
		for (const site_rule &r : got.accepted)
			merged.add(r);
		m_consent->set_rules(merged);
		bool wrote = true;
		if (!m_rules_path.isEmpty())
			wrote = merged.save(m_rules_path);
		rebuild_site_rules();
		if (!wrote)
			m_rules_note->setText(
			    "Imported for this session only — the rules could not be "
			    "saved, so they are gone next launch.");
	});
	rv->addLayout(rrow);

	m_rules_note = new QLabel(rules_box);
	m_rules_note->setObjectName("rules_note");
	m_rules_note->setWordWrap(true);
	rv->addWidget(m_rules_note);
	v->addWidget(rules_box);

	connect(m_rules_view, &QTreeWidget::itemSelectionChanged, this, [this] {
		m_rules_remove->setEnabled(!m_rules_view->selectedItems().isEmpty());
	});
	connect(m_rules_remove, &QPushButton::clicked, this, [this] {
		const auto sel = m_rules_view->selectedItems();
		if (sel.isEmpty() || !m_consent)
			return;
		site_rules kept;
		for (const site_rule &r : m_consent->rules().all()) {
			if (!r.builtin && r.value == sel.first()->text(0))
				continue;
			if (r.builtin)
				continue;          // defaults() puts these back
			kept.add(r);
		}
		m_consent->set_rules(kept);
		bool wrote = true;
		if (!m_rules_path.isEmpty())
			wrote = kept.save(m_rules_path);
		rebuild_site_rules();
		if (!wrote)
			m_rules_note->setText(
			    "Removed for this session only — the rules could not be saved, "
			    "so this one returns next launch.");
	});
	// What a maintainer needs and could not get: the flagged rules, in a form
	// that can be pasted into `site_rules::defaults()`. A rule that works
	// everywhere belongs in the binary, and "flagged" is worth nothing if
	// finding them means reading a JSON file by hand.
	connect(m_rules_copy, &QPushButton::clicked, this, [this] {
		if (!m_consent)
			return;
		QString out;
		for (const site_rule &r : m_consent->rules().promotable())
			out += QString("\tbuiltin(\"%1\", \"%2\", \"%3\");\n")
			           .arg(r.kind, QString(r.value).replace('"', "\\\""), r.note);
		QGuiApplication::clipboard()->setText(out);
		m_rules_note->setText(out.isEmpty()
		  ? QString("Nothing is flagged, so nothing was copied.")
		  : QString("Copied %1 line(s) for site_rules::defaults().")
		        .arg(out.count('\n')));
	});

	rebuild_site_rules();
}

void settings_dialog::rebuild_site_rules() {
	if (!m_rules_view)
		return;
	m_rules_view->clear();
	if (!m_consent) {
		m_rules_note->setText("No rule store was supplied.");
		return;
	}
	int flagged = 0;
	for (const site_rule &r : m_consent->rules().all()) {
		if (r.builtin)
			continue;
		auto *it = new QTreeWidgetItem(m_rules_view);
		it->setText(0, r.value);
		it->setText(1, r.kind);
		it->setText(2, r.generic() ? QStringLiteral("every site") : r.host);
		// The flag is the whole point of the provenance field, so it is spelled
		// out rather than shown as a tick nobody can interpret.
		it->setText(3, r.promote ? QStringLiteral("→ ship as built-in")
		                          : QString());
		// Where it came from, because "learned here" and "somebody sent this"
		// are the difference between a rule you vouched for and one you did not.
		it->setText(4, r.imported
		  ? (r.origin.isEmpty() ? QStringLiteral("imported") : r.origin)
		  : QStringLiteral("learned here"));
		if (r.promote)
			++flagged;
	}
	for (int i = 0; i < 5; ++i)
		m_rules_view->resizeColumnToContents(i);
	m_rules_note->setText(
	  m_rules_view->topLevelItemCount() == 0
	    ? QString("Nothing learned yet. Rules arrive from Tools → Cookie "
	               "Banners We Missed.")
	    : QString("%1 learned, %2 of them flagged to be shipped as built-ins "
	               "— a rule that works on every site belongs in the program "
	               "rather than in one person's file.")
	          .arg(m_rules_view->topLevelItemCount()).arg(flagged));
	m_rules_remove->setEnabled(false);
}

void settings_dialog::rebuild_filter_list() {
	if (!m_filter_view)
		return;
	m_filter_view->clear();
	if (!m_filters) {
		m_filter_note->setText("No filter list was supplied.");
		return;
	}
	for (const filter_rule &r : m_filters->rules()) {
		auto *it = new QTreeWidgetItem(m_filter_view);
		it->setText(0, r.text);
		// Not `r.scope` directly: for a cosmetic rule that field is the site the
		// rule applies on, but for `||host^` it is the host being *blocked*, so
		// this column was labelling a global tracker rule as though it only
		// applied on the tracker's own domain. Network rules are global here --
		// per-site ones would need `$domain=`, which the parser does not read.
		it->setText(1, r.cosmetic
		                   ? (r.scope.isEmpty() ? QStringLiteral("every site") : r.scope)
		                   : QStringLiteral("every site"));
		it->setText(2, r.note);
	}
	for (int i = 0; i < 3; ++i)
		m_filter_view->resizeColumnToContents(i);
	m_filter_note->setText(
	  m_filters->rules().isEmpty()
	    ? QString("No rules yet. They arrive by accepting proposals in Tools → "
	               "Evolve Ad Filters.")
	    : QString("%1 rule(s), stored in %2")
	          .arg(m_filters->rules().size())
	          .arg(m_filters_path.isEmpty() ? QString("memory only")
	                                         : m_filters_path));
	m_filter_remove->setEnabled(false);
}

// **One setting, and it earns a page.** It is not appearance, not privacy and
// not a download; it is about how the tree behaves, which is this browser's
// whole subject and will not stay one row for long.
void settings_dialog::build_tabs_page(QWidget *page) {
	auto *v = new QVBoxLayout(page);
	v->setAlignment(Qt::AlignTop);
	v->addWidget(section_heading("Memory", page));

	m_live_views = new QSpinBox(page);
	m_live_views->setObjectName("live_views");
	m_live_views->setRange(1, 64);
	v->addWidget(settings_row(
	  "Tabs kept loaded",
	  "How many tabs keep a running page behind them. Beyond this the "
	  "least-recently-used one is put to sleep, and coming back to it reloads "
	  "the page rather than simply showing it — which is why a low number "
	  "feels slow. Each loaded tab costs memory, so this is the trade. "
	  "A page whose process crashes lowers the number for the rest of the "
	  "session, because that is usually a machine running short.",
	  m_live_views, page));

	m_preload_bg = new QCheckBox(page);
	m_preload_bg->setObjectName("preload_background");
	v->addWidget(settings_row(
	  "Load tabs before you open them",
	  "A tab that opens in the background, and the tabs a restored session "
	  "was last in, start loading straight away instead of waiting for the "
	  "first click. On a site that answers slowly that is the difference "
	  "between a switch and a wait. It spends no more memory than the number "
	  "above allows: a tab is only loaded early if there is room under it, "
	  "and one loaded this way is the first to be put back to sleep — so it "
	  "never costs you a page you were reading.",
	  m_preload_bg, page));

	m_messenger_wait = new QCheckBox(page);
	m_messenger_wait->setObjectName("messenger_let_wait");
	v->addWidget(settings_row(
	  "Let Messenger messages wait in the background",
	  "Tools → Messenger keeps Facebook's own page running behind its window, "
	  "and that page costs nearly a gigabyte. On, once the window has been in "
	  "the background for ten minutes the page is let go, and loaded again "
	  "every five minutes to look for new messages — so a message can show "
	  "up to five minutes late. Coming back to the window loads it at once.",
	  m_messenger_wait, page));

	m_messenger_notify = new QCheckBox(page);
	m_messenger_notify->setObjectName("messenger_notify");
	v->addWidget(settings_row(
	  "Tell me when a Messenger message comes in",
	  "When nobody is reading the Tools → Messenger window, a "
	  "new message puts up a desktop notification with the name of the "
	  "conversation and its last line, as Messenger's list shows them. "
	  "Nothing is marked read. Clicking it opens the conversation. Your "
	  "desktop may show notifications over other windows or on the lock "
	  "screen, where anyone at the screen can read them.",
	  m_messenger_notify, page));

	m_messenger_background = new QCheckBox(page);
	m_messenger_background->setObjectName("messenger_background");
	v->addWidget(settings_row(
	  "Keep reading Messenger when its window is closed",
	  "From when Hydra starts, whether or not Tools → Messenger has been "
	  "opened, Facebook's page is loaded to read its list of conversations "
	  "-- at once when Facebook's own notification arrives (Privacy), "
	  "otherwise every five minutes, or every half hour with those "
	  "notifications on -- and let go again, so a new message can be told "
	  "to you (the setting above). A conversation with new lines is opened "
	  "and its lines, photos and videos kept. Reading here marks nothing "
	  "seen on Facebook; the Messenger window's Mark as Seen does. Between "
	  "looks the page costs no memory.",
	  m_messenger_background, page));

	m_messenger_send = new QCheckBox(page);
	m_messenger_send->setObjectName("messenger_sending");
	v->addWidget(settings_row(
	  "Reply from the Messenger window (not yet tried)",
	  "Puts a reply box under the open conversation. What you write is typed "
	  "into Messenger's own page, which encrypts and sends it, and the window "
	  "says Sent only once the message shows in the conversation. It has been "
	  "tried against a stand-in for Messenger and not yet against the real "
	  "one, so check the conversation in a tab the first few times.",
	  m_messenger_send, page));

	m_messenger_keep_unsent = new QCheckBox(page);
	m_messenger_keep_unsent->setObjectName("messenger_keep_unsent");
	v->addWidget(settings_row(
	  "Keep Messenger messages that are later unsent or edited",
	  "When a message Hydra has already read is unsent or edited on Messenger, "
	  "keep the earlier wording and show it under the message in the window, "
	  "marked as earlier text. It only keeps what Hydra had already read — a "
	  "message in a conversation you opened here, or the last line of a "
	  "conversation — so one sent and unsent while Hydra was not watching is "
	  "never kept. The kept text is held with the rest of Messenger's data, "
	  "in Hydra's profile, and Clear browsing data removes it.",
	  m_messenger_keep_unsent, page));

	m_feed_act = new QCheckBox(page);
	m_feed_act->setObjectName("feed_acting");
	v->addWidget(settings_row(
	  "Like and comment from the Facebook Feed window (not yet tried)",
	  "Adds Like and Comment to a story's right-click menu. The hidden page "
	  "goes to the story, presses Facebook's own Like or writes in its own "
	  "comment box, and the window says it is done only once Facebook's page "
	  "has sent it. Tried against a stand-in and not yet against Facebook.",
	  m_feed_act, page));

	m_ask_delete = new QCheckBox(page);
	m_ask_delete->setObjectName("ask_before_delete");
	v->addWidget(settings_row(
	  "Ask before deleting",
	  "Put a question before a tab or folder is deleted. Off, a delete happens "
	  "at once, and Edit → Undo Delete — or the Undo the status bar offers "
	  "right after — puts it back where it was, folder contents and all.",
	  m_ask_delete, page));
	v->addStretch(1);
}

void settings_dialog::build_kiosk_page(QWidget *page) {
	auto *v = new QVBoxLayout(page);
	auto *intro = new QLabel(
	  "Kiosk mode (View → Kiosk Mode, F11) shows one page fullscreen with no "
	  "browser controls, for a screen left showing it — a display, a shop "
	  "counter. This is what it shows and how.", page);
	intro->setWordWrap(true);
	v->addWidget(intro);

	v->addWidget(section_heading("What it shows", page));

	m_kiosk_home = new QLineEdit(page);
	m_kiosk_home->setObjectName("kiosk_home");
	m_kiosk_home->setPlaceholderText("Empty: the tab you were on");
	v->addWidget(settings_row(
	  "Home page",
	  "Where kiosk mode starts, and where it returns to when left alone.",
	  m_kiosk_home, page, /*wide=*/true));

	m_kiosk_idle = new QSpinBox(page);
	m_kiosk_idle->setRange(0, 86400);
	m_kiosk_idle->setSuffix(" s");
	m_kiosk_idle->setSpecialValueText("never");
	v->addWidget(settings_row(
	  "Return home when idle",
	  "How long an abandoned session sits before it walks back to the home "
	  "page. Never means never.",
	  m_kiosk_idle, page));

	v->addWidget(section_heading("How it is scaled", page));

	m_kiosk_scale = new QComboBox(page);
	// Short names, so the choice shows whole in its box; what each does is
	// the description under it (2026-12-11: "Reflow -- one zoom factor, th"
	// was all a new user saw).
	m_kiosk_scale->addItem("Reflow", int(scale_mode::reflow));
	m_kiosk_scale->addItem("None (cropped)", int(scale_mode::none));
	m_kiosk_scale->addItem("Geometric", int(scale_mode::geometric));
	m_kiosk_scale->setObjectName("kiosk_scale");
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
	m_kiosk_scale->setSizeAdjustPolicy(
	  QComboBox::AdjustToMinimumContentsLengthWithIcon);
	m_kiosk_scale->setMinimumContentsLength(12);
	v->addWidget(settings_row(
	  "Scaling",
	  "Reflow re-lays the page out at a zoom factor and is the robust choice. "
	  "None shows it at its own size, cropped to the screen. Geometric transforms the pixels exactly, and is the one that has "
	  "historically rendered black on some GPUs — try it on the hardware you "
	  "will deploy on.",
	  m_kiosk_scale, page, /*wide=*/true));

	m_kiosk_fit = new QComboBox(page);
	m_kiosk_fit->addItem("Contain", int(fit_mode::contain));
	m_kiosk_fit->addItem("Cover", int(fit_mode::cover));
	m_kiosk_fit->addItem("Stretch", int(fit_mode::stretch));
	m_kiosk_fit->addItem("Actual size", int(fit_mode::actual));
	m_kiosk_fit->setObjectName("kiosk_fit");
	v->addWidget(settings_row(
	  "Fit",
	  "How the design size meets the screen — the same words CSS uses. Not "
	  "every pair means something: reflow cannot stretch, because one zoom "
	  "factor cannot scale the axes independently, so it approximates with "
	  "cover rather than pretending.",
	  m_kiosk_fit, page));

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
	m_kiosk_align = new QComboBox(page);
	m_kiosk_align->setObjectName("kiosk_align");
	struct { const char *name; int h; int v; } spots[] = {
		{ "Top left",      0, 0 }, { "Top",     1, 0 }, { "Top right",     2, 0 },
		{ "Left",          0, 1 }, { "Centre",  1, 1 }, { "Right",         2, 1 },
		{ "Bottom left",   0, 2 }, { "Bottom",  1, 2 }, { "Bottom right",  2, 2 },
	};
	for (const auto &sp : spots)
		m_kiosk_align->addItem(sp.name, sp.h * 3 + sp.v);
	v->addWidget(settings_row(
	  "Anchor",
	  "Where the design sits on a screen it does not fill, and which edges go "
	  "when it is larger than the screen. Applies to the two scaling modes "
	  "that place a design rectangle — No scaling and Geometric. Reflow lays "
	  "the page into the whole screen, so there is nothing to anchor.",
	  m_kiosk_align, page));

	m_kiosk_w = new QSpinBox(page);
	m_kiosk_w->setRange(0, 16384);
	m_kiosk_w->setSpecialValueText("screen");
	m_kiosk_h = new QSpinBox(page);
	m_kiosk_h->setRange(0, 16384);
	m_kiosk_h->setSpecialValueText("screen");
	auto *size_pair = new QWidget(page);
	auto *sh = new QHBoxLayout(size_pair);
	sh->setContentsMargins(0, 0, 0, 0);
	sh->addWidget(m_kiosk_w);
	sh->addWidget(new QLabel("×", size_pair));
	sh->addWidget(m_kiosk_h);
	v->addWidget(settings_row(
	  "Design size",
	  "The size the page was built for. Leave both on \"screen\" to use "
	  "whatever display it ends up on.",
	  size_pair, page));

	v->addWidget(section_heading("Running unattended", page));

	m_kiosk_cursor = new QCheckBox(page);
	v->addWidget(settings_row("Hide the mouse pointer",
	                           "There is usually no mouse on a kiosk, and a "
	                           "stationary cursor on a display looks like a "
	                           "fault.", m_kiosk_cursor, page));
	m_kiosk_dog = new QCheckBox(page);
	v->addWidget(settings_row("Reload if the page's process dies",
	                           "A renderer crash leaves a blank screen that "
	                           "nobody is there to notice.", m_kiosk_dog, page));
	m_kiosk_escape = new QCheckBox(page);
	m_kiosk_escape->setObjectName("kiosk_escape");
	v->addWidget(settings_row(
	  "Esc leaves kiosk mode",
	  "Turning this off locks the screen down: Esc and F11 will not leave, and "
	  "on a machine with no keyboard shortcut left there may be no way out "
	  "except ending the process. It is here because unattended displays need "
	  "it — not because it is a normal thing to switch on.",
	  m_kiosk_escape, page));

	m_kiosk_clear = new QCheckBox(page);
	m_kiosk_clear->setObjectName("kiosk_clear");
	v->addWidget(settings_row(
	  "Forget the session between visitors",
	  "Kiosk shows a tab from the ordinary browser, in the ordinary profile, "
	  "so without this the last person's cookies and logins are still there "
	  "for the next one — returning to the home page resets the navigation "
	  "and nothing else. Switching it on clears cookies, cached files and "
	  "visited links when kiosk starts, each time it returns home after "
	  "being left alone, and when it is left. Those are Hydra's own cookies, "
	  "not a copy: your logins go too, which is why it is off unless you ask "
	  "for it. It does not apply when a page asks for fullscreen.",
	  m_kiosk_clear, page));

	v->addStretch(1);
}

void settings_dialog::build_player_page(QWidget *page) {
	auto *v = new QVBoxLayout(page);

	auto *intro = new QLabel(
	  "Streams can be handed to your own player instead of the built-in "
	  "one. Players that are not installed are listed but disabled, so you "
	  "can see what is supported and what to install.", page);
	intro->setWordWrap(true);
	v->addWidget(intro);

	v->addWidget(section_heading("External player", page));

	// The radio list stays a list: this is one choice among several, and a
	// column of names with their availability beside them is the clearest way
	// to show which ones exist on this machine.
	auto *group = new QWidget(page);
	m_player_group_layout = new QVBoxLayout(group);
	m_player_group_layout->setContentsMargins(0, 0, 0, 0);
	populate_players();
	v->addWidget(group);

	auto *rescan = new QPushButton("&Rescan for players", page);
	rescan->setObjectName("rescan_players");
	rescan->setToolTip("Look again at PATH — use this after installing one");
	connect(rescan, &QPushButton::clicked, this, &settings_dialog::rescan_players);
	v->addWidget(settings_row("Rescan",
	                           "Look at PATH again, after installing one.",
	                           rescan, page));

	v->addWidget(section_heading("Custom command", page));
	m_custom_cmd = new QLineEdit(page);
	m_custom_cmd->setObjectName("player_command");
	m_custom_cmd->setPlaceholderText("mpv --fullscreen %U");
	connect(m_custom_cmd, &QLineEdit::textChanged, this,
	         &settings_dialog::update_custom_state);
	v->addWidget(settings_row(
	  "Command",
	  "%U is replaced by the stream URL; leave it out and the URL is "
	  "appended. Arguments are split on spaces — this is not a shell, so "
	  "quoting and pipes will not work.",
	  m_custom_cmd, page, /*wide=*/true));
	m_custom_terminal = new QCheckBox(page);
	m_custom_terminal->setObjectName("player_custom_terminal");
	v->addWidget(settings_row(
	  "Run it in a terminal",
	  "For a player controlled from the keyboard in its terminal, as "
	  "mplayer is.", m_custom_terminal, page));

#ifndef Q_OS_ANDROID
	v->addWidget(section_heading("Terminal", page));
	m_terminal = new QLineEdit(page);
	m_terminal->setObjectName("player_terminal");
	m_terminal->setPlaceholderText("automatic");
	v->addWidget(settings_row(
	  "Terminal",
	  "mplayer takes its keys from a terminal, so it is started in one. The "
	  "terminal and the option that runs a program, such as \"xterm -e\" or "
	  "\"gnome-terminal --\"; the player's command is added after it. Blank "
	  "uses x-terminal-emulator, or the first terminal found.",
	  m_terminal, page, /*wide=*/true));

	// **yt-dlp, and keeping it current.** See `ytdlp_updater` for what is
	// fetched and how it is checked.
	v->addWidget(section_heading("yt-dlp", page));
	m_ytdlp_state = dim_label(QString(), page);
	m_ytdlp_state->setObjectName("ytdlp_state");
	m_ytdlp_state->setWordWrap(true);
	v->addWidget(m_ytdlp_state);
	m_ytdlp_auto = new QCheckBox(page);
	m_ytdlp_auto->setObjectName("ytdlp_auto_update");
	v->addWidget(settings_row(
	  "Keep it up to date",
	  "Sites change often, and an old yt-dlp stops working with them. At most "
	  "once a day, as Find Media looks a page up, the latest release is "
	  "fetched from yt-dlp's GitHub and used only if its signature checks out. "
	  "curl_cffi, which lets yt-dlp connect like a browser where a site "
	  "refuses anything else, is kept current from PyPI beside it.",
	  m_ytdlp_auto, page));
	auto *update = new QPushButton("&Update now", page);
	update->setObjectName("ytdlp_update_now");
	connect(update, &QPushButton::clicked, this, [this, update] {
		if (!m_ytdlp_updater) {
			m_ytdlp_updater = new ytdlp_updater(this);
			connect(m_ytdlp_updater, &ytdlp_updater::finished, this,
			        [this, update](bool, bool, const QString &text) {
				update->setEnabled(true);
				show_ytdlp_state(text);
			});
		}
		update->setEnabled(false);
		show_ytdlp_state("Checking for a newer yt-dlp…");
		m_ytdlp_updater->check(true);
	});
	v->addWidget(settings_row("Check now", "Fetch the latest release if there is one.",
	                          update, page));
	show_ytdlp_state(QSettings(QSettings::IniFormat, QSettings::UserScope, "hydra", "hydra")
	                   .value("ytdlp/last_result").toString());
#endif

	m_player_note = new QLabel(page);
	m_player_note->setWordWrap(true);
	v->addWidget(m_player_note);
	v->addStretch(1);
}

void settings_dialog::build_download_page(QWidget *page) {
	auto *v = new QVBoxLayout(page);

	v->addWidget(section_heading("Location", page));
	auto *where = new QWidget(page);
	auto *wh    = new QHBoxLayout(where);
	wh->setContentsMargins(0, 0, 0, 0);
	m_dir = new QLineEdit(where);
	m_dir->setObjectName("download_dir");
	auto *browse = new QPushButton("Browse…", where);
	wh->addWidget(m_dir, 1);
	wh->addWidget(browse);
	connect(browse, &QPushButton::clicked, this, [this] {
		const QString d = QFileDialog::getExistingDirectory(
		  this, "Download folder", m_dir->text());
		if (!d.isEmpty())
			put_value(m_dir, d);
	});
	v->addWidget(settings_row("Save files to",
	                           "Where a download lands unless something says "
	                           "otherwise.", where, page, /*wide=*/true));

	m_mix_files = new QCheckBox(page);
	m_mix_files->setObjectName("mix_files");
	v->addWidget(settings_row(
	  "Keep a mix's tracklist beside it",
	  "When a saved video or sound reads as a mix: a text file with its title, "
	  "tracklist and whole description, saying so if it has no tracklist, and a "
	  "playlist and cue sheet with the times where it has them.",
	  m_mix_files, page));

	// sec 11.4: Hydra ships no VPN. This points downloads at one the system
	// already has, and the row says what that does and does not cover.
	m_route = new QComboBox(page);
	m_route->setObjectName("download_route");
	v->addWidget(settings_row(
	  "Send downloads through",
	  download_route::supported()
	    ? "Choose a VPN your system has already connected, and files, saved "
	      "streams and torrents leave by it alone while browsing stays on your "
	      "ordinary connection. If it drops, downloads stop rather than going "
	      "out another way. A download a page starts is fetched again this way, "
	      "except one from a form, which is not saved. Hydra does not set up a "
	      "VPN."
	    : "On this system a VPN is limited to certain apps in the system's own "
	      "settings, so Hydra has nothing to choose here.",
	  m_route, page));
	m_route->setEnabled(download_route::supported());

	// The whole BitTorrent section can be unavailable, so it is built into a
	// holder that can be disabled in one move -- a heading and six rows greyed
	// individually would look like six separate accidents.
	auto *bt = new QWidget(page);
	auto *bv = new QVBoxLayout(bt);
	bv->setContentsMargins(0, 0, 0, 0);

	const bool have_torrents = torrent_download_source::available() && m_torrents;
	bv->addWidget(section_heading(have_torrents
	                                  ? QStringLiteral("BitTorrent")
	                                  : QStringLiteral("BitTorrent — unavailable "
	                                                    "in this build"),
	                              bt));

	m_conn_global = new QSpinBox(bt);
	m_conn_global->setRange(10, 20000);
	m_conn_global->setSingleStep(50);
	m_conn_torrent = new QSpinBox(bt);
	m_conn_torrent->setRange(5, 5000);
	m_conn_torrent->setSingleStep(10);

	// The sec 11.4 argument, split across the two rows it actually applies to,
	// rather than as a paragraph underneath both.
	bv->addWidget(settings_row(
	  "Connections, all torrents",
	  "Swarm speed comes from holding many mostly-slow peers rather than a few "
	  "fast ones, so this is the number that matters. The default is already "
	  "well above a typical desktop client's.",
	  m_conn_global, bt));
	bv->addWidget(settings_row(
	  "Connections, per torrent",
	  "Raise it further if your connection and file-descriptor limit allow.",
	  m_conn_torrent, bt));

	m_seed_ratio = new QDoubleSpinBox(bt);
	m_seed_ratio->setRange(0.0, 100.0);
	m_seed_ratio->setSingleStep(0.1);
	m_seed_ratio->setDecimals(2);
	m_seed_ratio->setSpecialValueText("Do not seed");
	bv->addWidget(settings_row(
	  "Seed until ratio",
	  "How much to give back before a finished torrent stops uploading.",
	  m_seed_ratio, bt));

	m_sequential = new QCheckBox(bt);
	bv->addWidget(settings_row(
	  "Download in order by default",
	  "Slightly slower overall, and the file is playable from the start. Watch "
	  "turns this on for one torrent regardless.",
	  m_sequential, bt));

	m_interfaces = new QLineEdit(bt);
	m_interfaces->setObjectName("torrent_interfaces");
	m_interfaces->setPlaceholderText("0.0.0.0:6881  (blank = any interface)");
	// The 260-pixel minimum that used to be here was reaching for the right
	// thing by the wrong instrument. It existed so the placeholder above stays
	// readable -- but a *minimum* says "never narrower than this", which held
	// the whole page at 367 and is a promise no phone screen can keep. This is
	// a `wide` row, so the layout's stretch already gives the field a share of
	// the width wherever there is width to give; the minimum only ever decided
	// what happened when there was not.

	m_port_mapping = new QCheckBox(bt);
	m_port_mapping->setObjectName("torrent_port_mapping");
	bv->addWidget(settings_row(
	  "Ask the router to open a port",
	  "Lets other peers reach you, which is most of what makes a swarm fast. It "
	  "changes your router's settings by UPnP or NAT-PMP, while a torrent runs.",
	  m_port_mapping, bt));

	// Not a VPN, and says so. sec 11.4 decided Hydra ships no tunnel; this is the
	// field that makes the user's own system-level choice reliable instead of
	// competing with it.
	bv->addWidget(settings_row(
	  "Listen on",
	  "Hydra does not tunnel torrent traffic. Which addresses and ports a "
	  "torrent listens on — 0.0.0.0:6881, say. While downloads are sent "
	  "through a connection above, only the ports here count.",
	  m_interfaces, bt, /*wide=*/true));

	if (!have_torrents) {
		// The *controls* are disabled, not the whole section.
		//
		// Disabling the container greys the explanations too, and an explanation
		// is exactly what someone wants to read when a feature is unavailable --
		// "what would this have done, and what do I need to get it?". Chrome
		// makes the same distinction. It also avoids a palette fight: a label
		// with an explicit foreground colour does not reliably follow its
		// parent into the disabled colour group, which showed up here as grey
		// titles above full-contrast descriptions.
		for (QWidget *w : QList<QWidget *>{ m_conn_global, m_conn_torrent,
			                                   m_seed_ratio, m_sequential,
			                                   m_port_mapping, m_interfaces }) {
			w->setEnabled(false);
			w->setToolTip("Built without libtorrent-rasterbar");
		}
	}
	v->addWidget(bt);
	v->addStretch(1);
}

// sec 11.3's radio group: everything supported is shown, installed ones are
// selectable, missing ones are greyed with the reason. The point is that a
// machine with only mplayer still gets a working default and can see why the
// others are unavailable.
void settings_dialog::populate_players() {
	for (QRadioButton *b : m_player_buttons)
		delete b;
	m_player_buttons.clear();

	int at = 0;
	for (const player_entry &e : m_players->players()) {
		auto *b = new QRadioButton;
		b->setProperty("player_id", e.id);
		if (e.id == QLatin1String(player_launcher::custom_id())) {
			b->setText("Custom…");
			b->setToolTip("Run any command; see the box below");
		} else {
			b->setText(e.installed ? e.label
			                       : QString("%1 — not installed").arg(e.label));
			b->setEnabled(e.installed);
			if (!e.installed)
				b->setToolTip(QString("Install %1 to use it").arg(e.id));
		}
		connect(b, &QRadioButton::toggled, this,
		         &settings_dialog::update_custom_state);
		m_player_buttons << b;
		m_player_group_layout->insertWidget(at++, b);
	}
}

void settings_dialog::show_ytdlp_state(const QString &last) {
	if (!m_ytdlp_state)
		return;
	ytdlp_resolver now;
	QString text = "In use: " + now.description() + ".";
	if (!last.isEmpty())
		text += " Last check: " + last + ".";
	m_ytdlp_state->setText(text);
}

void settings_dialog::rescan_players() {
	// Scanning PATH is cheap, but it is still a probe, and it happens because
	// the user asked -- not because a window opened.
	QString was;
	for (QRadioButton *b : m_player_buttons)
		if (b->isChecked())
			was = b->property("player_id").toString();

	m_players->refresh();
	populate_players();

	for (QRadioButton *b : m_player_buttons) {
		if (b->property("player_id").toString() == was && b->isEnabled()) {
			b->setChecked(true);
			break;
		}
	}
	update_custom_state();
}

void settings_dialog::check_local_model() {
	if (!m_local_ai || m_probe_state == probe_state::checking)
		return;
	m_probe_state = probe_state::checking;
	m_check_local->setEnabled(false);
	// Apply what is currently in the fields first, or the button would test
	// the old endpoint while showing the new one.
	const QString url = m_ollama_url->text().trimmed();
	m_local_ai->set_endpoint(QUrl(url.isEmpty() ? "http://localhost:11434" : url));
	m_local_ai->set_probe_timeout(m_probe_timeout->value());
	update_ai_state();
	m_local_ai->probe();          // asynchronous: the window stays usable
}

void settings_dialog::build_ai_page(QWidget *page) {
	auto *v = new QVBoxLayout(page);

	auto *intro = new QLabel(
	  "The tree reorganizer and the ad-filter proposals ask a model. Only "
	  "metadata is ever sent — titles, URLs and structure — and nothing "
	  "leaves until you review it and press Send.", page);
	intro->setWordWrap(true);
	v->addWidget(intro);

	v->addWidget(section_heading("Which backend", page));

	// A radio group stays a radio group: three mutually exclusive answers to
	// one question, which is exactly what radios are for.
	auto *group = new QWidget(page);
	auto *gv    = new QVBoxLayout(group);
	gv->setContentsMargins(0, 0, 0, 0);

	// **A short label with the explanation under it, which is what every other
	// setting on these pages does.** These three carried their qualifier in the
	// label -- "Automatic -- use the local model when it is running" -- and a
	// QRadioButton does not wrap, so that one line held this page at 309 pixels
	// and would not give any of it back.
	//
	// The explanations were tooltips, and a tooltip needs a pointer to hover.
	// On the Android build there is none, so the reasoning behind the one
	// setting on these pages that decides whether anything leaves the machine
	// was reachable on a desktop and invisible on a phone. Putting it under the
	// button costs three lines and is legible everywhere.
	m_ai_auto     = new QRadioButton("Automatic", group);
	m_ai_local    = new QRadioButton("Local only", group);
	m_ai_external = new QRadioButton("Claude", group);

	// The point of the middle one: sec 1's "data stays on the machine" should be
	// something you can hold the app to, not a default that silently lapses the
	// first time Ollama is not running.
	const char *why[] = {
		"Uses the local model when it is running, and falls back to Claude "
		"only when none answers.",
		"Never uses an external service. If the local model is not running "
		"the AI features are simply unavailable, rather than quietly "
		"switching.",
		"An external service. Everything sent is reviewed first, on every "
		"feature that sends anything.",
	};
	int which = 0;
	for (QRadioButton *b : { m_ai_auto, m_ai_local, m_ai_external }) {
		gv->addWidget(b);
		QLabel *note = dim_label(why[which], group);
		// Indented under its button rather than against the margin, so it reads
		// as belonging to the one above it and not to the one below.
		note->setContentsMargins(22, 0, 0, 6);
		gv->addWidget(note);
		// The middle one is the only claim on this page that a field further
		// down can falsify, so it is kept rather than written once.
		if (b == m_ai_local) {
			m_ai_local_note = note;
			// Named so a test can read the sentence a person reads, rather
			// than the field it is derived from.
			note->setObjectName("ai_local_note");
		}
		connect(b, &QRadioButton::toggled, this, &settings_dialog::update_ai_state);
		++which;
	}
	v->addWidget(group);

	v->addWidget(section_heading("Routine tasks", page));
	m_routine_ai = new QComboBox(page);
	m_routine_ai->setObjectName("routine_ai");
	m_routine_ai->addItem("Local only", int(ai_choice::local_only));
	m_routine_ai->addItem("Automatic", int(ai_choice::automatic));
	m_routine_ai->addItem("Claude", int(ai_choice::external));
	v->addWidget(settings_row(
	  "Backend",
	  "For small jobs that run often, such as reading what a video is each "
	  "time Find Media looks one up. Separate from the choice above, so "
	  "those can stay on this machine whatever the larger jobs use.",
	  m_routine_ai, page));
	m_routine_model = new QLineEdit(page);
	m_routine_model->setObjectName("routine_model");
	m_routine_model->setPlaceholderText("the local model below");
	v->addWidget(settings_row(
	  "Local model",
	  "A smaller, faster model is usually enough for these.",
	  m_routine_model, page, /*wide=*/true));
	// The paragraph that used to sit here said what "Local only" means, which
	// is now written under the button it is about. Two statements of one fact,
	// four lines apart, read as two facts and send the reader back to compare
	// them.

	v->addWidget(section_heading("Local model (Ollama)", page));
	m_ollama_url = new QLineEdit(page);
	m_ollama_url->setObjectName("ollama_url");
	m_ollama_url->setPlaceholderText("http://localhost:11434");
	// **"Local only" is a promise this field can break**, and the two are four
	// lines apart on one page. Rechecked as it is typed, so the description
	// above describes what is in the box rather than what was in it when the
	// dialog opened.
	connect(m_ollama_url, &QLineEdit::textChanged, this,
	         &settings_dialog::update_ai_state);
	v->addWidget(settings_row("Endpoint", "Where Ollama is listening.",
	                           m_ollama_url, page, /*wide=*/true));
	m_ollama_model = new QLineEdit(page);
	m_ollama_model->setObjectName("ollama_model");
	m_ollama_model->setPlaceholderText("llama3");
	// **Chosen from a list that says who made each and whether its training
	// data is published, downloaded when asked, and checked** (#model-check).
	auto *model_box = new QWidget(page);
	auto *model_row = new QHBoxLayout(model_box);
	model_row->setContentsMargins(0, 0, 0, 0);
	model_row->addWidget(m_ollama_model, 1);
	auto *choose = new QPushButton("C&hoose…", model_box);
	choose->setObjectName("choose_model");
	model_row->addWidget(choose);
	connect(choose, &QPushButton::clicked, this, [this] {
		const QString url = m_ollama_url->text().trimmed();
		model_picker_dialog d(QUrl(url.isEmpty() ? QStringLiteral("http://localhost:11434") : url),
		                      m_ollama_model->text().trimmed().isEmpty() ? QStringLiteral("llama3")
		                                                                 : m_ollama_model->text().trimmed(),
		                      this);
		if (d.exec() == QDialog::Accepted && !d.chosen().isEmpty())
			m_ollama_model->setText(d.chosen());
	});
	v->addWidget(settings_row("Model", "Which model to ask for. Choose shows who made each, "
	                           "downloads one when asked, and checks what it will and will not say.",
	                           model_box, page, /*wide=*/true));

	m_probe_timeout = new QSpinBox(page);
	m_probe_timeout->setRange(100, 15000);
	m_probe_timeout->setSingleStep(250);
	m_probe_timeout->setSuffix(" ms");
	// Why anyone would touch this: the cost is only paid when the endpoint
	// stops being local, and then it is paid every time.
	v->addWidget(settings_row(
	  "Reachability timeout",
	  "Rechecked whenever a backend is needed, since Ollama is started and "
	  "stopped like any service. Loopback answers in about a millisecond; a "
	  "remote host that drops packets never answers at all and costs this "
	  "whole timeout each time — so lower it if the endpoint is not on this "
	  "machine.",
	  m_probe_timeout, page));

	m_check_local = new QPushButton("&Check now", page);
	m_check_local->setObjectName("check_local");
	connect(m_check_local, &QPushButton::clicked, this,
	         &settings_dialog::check_local_model);
	v->addWidget(settings_row("Check the local model",
	                           "Ask the endpoint above whether it is there.",
	                           m_check_local, page));

	v->addWidget(section_heading("Claude", page));
	m_claude_model = new QLineEdit(page);
	m_claude_model->setObjectName("claude_model");
	m_claude_model->setPlaceholderText("claude-opus-5");
	v->addWidget(settings_row("Model", "Which Claude model to send to.",
	                           m_claude_model, page, /*wide=*/true));

	m_claude_key = new QLineEdit(page);
	m_claude_key->setEchoMode(QLineEdit::Password);
	m_claude_key->setPlaceholderText("from ANTHROPIC_API_KEY");
	// Not persisted, and it says so rather than letting someone find out. The
	// settings file is plain INI and an API key does not belong in one; the
	// same reasoning that keeps it out of the tree and policy files applies
	// here, and writing it anywhere readable would be security theatre.
	v->addWidget(settings_row(
	  "API key",
	  "Not saved — kept in memory for this session only. Set "
	  "ANTHROPIC_API_KEY in your environment for it to persist; this settings "
	  "file is plain text and a credential does not belong in one.",
	  m_claude_key, page, /*wide=*/true));

	// Created here but *not* added to this layout: the constructor pins it
	// below the scroll area so it is always visible.
	m_ai_status = new QLabel;
	m_ai_status->setObjectName("ai_status");
	m_ai_status->setWordWrap(true);
	m_ai_status->setContentsMargins(6, 4, 6, 4);
	v->addStretch(1);
}

void settings_dialog::update_ai_state() {
	if (!m_ai_status)
		return;

	// **The endpoint decides what "Local only" is able to promise.** It said
	// "Never uses an external service" unconditionally, while the field below
	// it takes any URL -- so pointing Ollama at a box on the LAN left the page
	// stating the opposite of what it would then do. Read from the field and
	// not from the saved value: the person changing it is looking at it now.
	if (m_ai_local_note && m_ollama_url) {
		const QString typed = m_ollama_url->text().trimmed();
		const QUrl endpoint(typed.isEmpty() ? m_ollama_url->placeholderText()
		                                     : typed);
		m_ai_local_note->setText(
		  ollama_provider::endpoint_is_local(endpoint)
		    ? QStringLiteral("Never uses an external service. If the local "
		                      "model is not running the AI features are simply "
		                      "unavailable, rather than quietly switching.")
		    : QString("Never uses Claude — but the endpoint below is %1, "
		               "which is not this machine, so what is sent still "
		               "leaves it. If it does not answer the AI features are "
		               "simply unavailable, rather than quietly switching.")
		          .arg(endpoint.host().isEmpty() ? typed : endpoint.host()));
	}

	const bool ext_ok = m_external_ai &&
	                     (m_external_ai->has_api_key() ||
	                      !m_claude_key->text().trimmed().isEmpty());

	// Report only what has been established. Before the button is pressed the
	// honest answer is "not checked", not "unavailable" -- the latter would be
	// a claim about the user's machine that nothing here has verified.
	if (m_probe_state == probe_state::checking) {
		m_ai_status->setText("Checking the local model…");
		return;
	}

	QString msg;
	if (m_ai_external->isChecked() && !ext_ok) {
		msg = "<b>No API key.</b> Set one above for this session, or "
		      "<tt>ANTHROPIC_API_KEY</tt> in your environment.";
	} else if (m_probe_state == probe_state::unknown) {
		msg = m_ai_local->isChecked() || m_ai_auto->isChecked()
		          ? "Local model not checked yet — press <b>Check now</b> to see "
		            "whether it is running."
		          : QString();
	} else if (m_probe_state == probe_state::reachable) {
		msg = m_ai_external->isChecked()
		          ? "Local model is reachable, but Claude is selected — requests "
		            "will leave this machine."
		          : "Local model is reachable — nothing will leave this machine.";
	} else {   // unreachable
		if (m_ai_local->isChecked())
			msg = "<b>The local model did not answer.</b> With <i>Local only</i> "
			      "set, the reorganizer and filter proposals stay unavailable "
			      "rather than falling back — which is what that setting is for.";
		else if (m_ai_auto->isChecked())
			msg = ext_ok ? "<b>The local model did not answer</b>, so Claude "
			                "would be used — with review before anything is sent."
			             : "<b>Neither backend is available.</b> Start Ollama, or "
			                "set an API key.";
	}
	m_ai_status->setText(msg);
}

void settings_dialog::load() {
	const QString sel = m_players ? m_players->selected() : QString();
	for (QRadioButton *b : m_player_buttons) {
		if (b->property("player_id").toString() == sel) {
			b->setChecked(true);
			break;
		}
	}
	if (m_players)
		put_value(m_custom_cmd, m_players->custom_command());
	if (m_players && m_terminal)
		put_value(m_terminal, m_players->terminal_command());
	if (m_players && m_custom_terminal)
		m_custom_terminal->setChecked(m_players->custom_in_terminal());
	if (m_ytdlp_auto)
		m_ytdlp_auto->setChecked(settings_store::ytdlp_auto_update());

	if (m_downloads)
		put_value(m_dir, m_downloads->directory());
	fill_route_choices(download_route::shared().interface_name());
	m_mix_files->setChecked(settings_store::save_mix_files());

	if (m_torrents) {
		m_conn_global->setValue(m_torrents->connection_limit_global());
		m_conn_torrent->setValue(m_torrents->connection_limit_per_torrent());
		m_seed_ratio->setValue(m_torrents->seed_ratio());
		put_value(m_interfaces, m_torrents->listen_interfaces());
		m_sequential->setChecked(m_torrents->sequential());
		m_port_mapping->setChecked(m_torrents->port_mapping());
	}
	if (m_local_ai) {
		put_value(m_ollama_url, m_local_ai->endpoint().toString());
		put_value(m_ollama_model, m_local_ai->model());
		m_probe_timeout->setValue(m_local_ai->probe_timeout());
	}
	if (m_external_ai)
		put_value(m_claude_model, m_external_ai->model());

	if (m_autofill_https)
		m_autofill_https->setChecked(settings_store::autofill_https_only());
	if (m_push)
		m_push->setChecked(settings_store::push_messages());
	if (m_live_views)
		m_live_views->setValue(settings_store::live_view_cap());
	if (m_preload_bg)
		m_preload_bg->setChecked(settings_store::preload_background_tabs());
	if (m_ask_delete)
		m_ask_delete->setChecked(settings_store::ask_before_delete());
	if (m_messenger_wait)
		m_messenger_wait->setChecked(settings_store::messenger_let_wait());
	if (m_messenger_notify)
		m_messenger_notify->setChecked(settings_store::messenger_notify());
	if (m_messenger_background)
		m_messenger_background->setChecked(settings_store::messenger_background());
	if (m_messenger_send)
		m_messenger_send->setChecked(settings_store::messenger_sending());
	if (m_messenger_keep_unsent)
		m_messenger_keep_unsent->setChecked(settings_store::messenger_keep_unsent());
	if (m_feed_act)
		m_feed_act->setChecked(settings_store::feed_acting());

	if (m_routine_ai) {
		m_routine_ai->setCurrentIndex(
		  m_routine_ai->findData(int(settings_store::routine_ai_mode())));
		put_value(m_routine_model, settings_store::routine_ollama_model());
	}
	switch (settings_store::ai_mode()) {
		case ai_choice::local_only: m_ai_local->setChecked(true); break;
		case ai_choice::external:   m_ai_external->setChecked(true); break;
		case ai_choice::automatic:  m_ai_auto->setChecked(true); break;
	}

	update_custom_state();
	update_ai_state();
}

void settings_dialog::update_custom_state() {
	QString chosen;
	for (QRadioButton *b : m_player_buttons)
		if (b->isChecked())
			chosen = b->property("player_id").toString();

	const bool custom = chosen == QLatin1String(player_launcher::custom_id());
	if (m_custom_cmd)
		m_custom_cmd->setEnabled(custom);
	if (m_custom_terminal)
		m_custom_terminal->setEnabled(custom);

	if (!m_player_note)
		return;
	if (chosen.isEmpty()) {
		m_player_note->setText(
		  "<b>No player selected.</b> Watch will not be offered until one is "
		  "installed or a custom command is set.");
	} else if (custom && m_custom_cmd->text().trimmed().isEmpty()) {
		m_player_note->setText("<b>Enter a command</b> for the custom player.");
	} else {
		m_player_note->clear();
	}
}

void settings_dialog::load_kiosk() {
	const kiosk_config c = settings_store::kiosk();
	put_value(m_kiosk_home, c.home.toString());
	m_kiosk_w->setValue(c.design_size.isValid() ? c.design_size.width() : 0);
	m_kiosk_h->setValue(c.design_size.isValid() ? c.design_size.height() : 0);
	m_kiosk_scale->setCurrentIndex(m_kiosk_scale->findData(int(c.scale)));
	m_kiosk_fit->setCurrentIndex(m_kiosk_fit->findData(int(c.fit)));
	{
		const int h_align = c.alignment.testFlag(Qt::AlignLeft) ? 0
		                   : c.alignment.testFlag(Qt::AlignRight) ? 2 : 1;
		const int v_align = c.alignment.testFlag(Qt::AlignTop) ? 0
		                   : c.alignment.testFlag(Qt::AlignBottom) ? 2 : 1;
		m_kiosk_align->setCurrentIndex(
		    m_kiosk_align->findData(h_align * 3 + v_align));
	}
	m_kiosk_cursor->setChecked(c.hide_cursor);
	m_kiosk_idle->setValue(c.idle_reset_seconds);
	m_kiosk_dog->setChecked(c.watchdog);
	m_kiosk_escape->setChecked(c.allow_escape);
	m_kiosk_clear->setChecked(c.clear_between_sessions);
}

void settings_dialog::apply_kiosk() {
	kiosk_config c;
	c.home = QUrl(m_kiosk_home->text().trimmed());
	if (m_kiosk_w->value() > 0 && m_kiosk_h->value() > 0)
		c.design_size = QSize(m_kiosk_w->value(), m_kiosk_h->value());
	c.scale = static_cast<scale_mode>(m_kiosk_scale->currentData().toInt());
	c.fit = static_cast<fit_mode>(m_kiosk_fit->currentData().toInt());
	{
		const int packed = m_kiosk_align->currentData().toInt();
		static const Qt::Alignment hs[] = { Qt::AlignLeft, Qt::AlignHCenter,
		                                     Qt::AlignRight };
		static const Qt::Alignment vs[] = { Qt::AlignTop, Qt::AlignVCenter,
		                                     Qt::AlignBottom };
		c.alignment = hs[qBound(0, packed / 3, 2)] | vs[qBound(0, packed % 3, 2)];
	}
	c.hide_cursor = m_kiosk_cursor->isChecked();
	c.idle_reset_seconds = m_kiosk_idle->value();
	c.watchdog = m_kiosk_dog->isChecked();
	c.allow_escape = m_kiosk_escape->isChecked();
	c.clear_between_sessions = m_kiosk_clear->isChecked();
	settings_store::set_kiosk(c);
}

void settings_dialog::reject() {
	// The colour scheme was applied while the user was choosing it, so Cancel
	// has to undo that too -- otherwise "Cancel" leaves the window in a theme
	// nobody agreed to keep.
	choose_scheme(settings_store::appearance());
	QDialog::reject();
}

// One place decides which of the two is on screen, called on every resize.
//
// A dialog is not resized often, so this is cheap; what it must not do is
// thrash. `update_layout_mode` returns immediately when the mode is unchanged,
// which matters because Android hands the dialog a geometry on every show.
void settings_dialog::resizeEvent(QResizeEvent *event) {
	QDialog::resizeEvent(event);
	update_layout_mode();
}

void settings_dialog::update_layout_mode() {
	if (!m_categories || !m_category_pick)
		return;
	const bool narrow = width() < k_narrow_threshold;
	if (narrow == m_category_pick->isVisible())
		return;
	m_category_pick->setVisible(narrow);
	m_categories->setVisible(!narrow);
	// The Restore button names the page, and in this mode the page's name is
	// already on screen in the dropdown directly above it. See
	// `update_restore_button` for why that matters more than tidiness.
	update_restore_button();
}

void settings_dialog::accept() {
	apply();
	apply_kiosk();
	QDialog::accept();
}

void settings_dialog::apply() {
	if (m_appearance)
		settings_store::set_appearance(
		  static_cast<theme::choice>(m_appearance->currentData().toInt()));
	// **Stored even when it has no %1**, deliberately. Refusing to save it
	// would leave the dialog showing one thing and the browser using another,
	// which is worse than a setting that is wrong in the way its own note
	// says it is wrong. The address bar reports it at the moment it matters
	// and searches nothing rather than searching for nothing.
	if (m_search_engine) {
		const QString tmpl = m_search_engine->text().trimmed();
		if (!tmpl.isEmpty())
			settings_store::set_search_engine(tmpl);
	}
	if (m_autofill_https)
		settings_store::set_autofill_https_only(m_autofill_https->isChecked());
	if (m_push)
		settings_store::set_push_messages(m_push->isChecked());
	if (m_live_views)
		settings_store::set_live_view_cap(m_live_views->value());
	if (m_preload_bg)
		settings_store::set_preload_background_tabs(m_preload_bg->isChecked());
	if (m_ask_delete)
		settings_store::set_ask_before_delete(m_ask_delete->isChecked());
	if (m_messenger_wait)
		settings_store::set_messenger_let_wait(m_messenger_wait->isChecked());
	if (m_messenger_notify)
		settings_store::set_messenger_notify(m_messenger_notify->isChecked());
	if (m_messenger_background)
		settings_store::set_messenger_background(m_messenger_background->isChecked());
	if (m_messenger_send)
		settings_store::set_messenger_sending(m_messenger_send->isChecked());
	if (m_messenger_keep_unsent)
		settings_store::set_messenger_keep_unsent(m_messenger_keep_unsent->isChecked());
	if (m_feed_act)
		settings_store::set_feed_acting(m_feed_act->isChecked());
	if (m_policy) {
		// Exceptions the user removed. Every feature is set back to unset, which
		// is what "falls through to the defaults" means in the policy model --
		// there is no delete, and clearing is the same thing said properly.
		for (const QString &pattern : m_dropped_patterns)
			for (int i = 0; i < policy::feature_count(); ++i)
				m_policy->set_setting(pattern, static_cast<policy::feature>(i),
				                       policy::setting::unset);
		m_dropped_patterns.clear();
		for (int i = 0; i < m_feature_combos.size(); ++i) {
			QComboBox *c = m_feature_combos[i];
			if (!c)
				continue;
			const auto want =
			  static_cast<policy::setting>(c->currentData().toInt());
			const auto f = static_cast<policy::feature>(i);
			if (m_policy->chosen_default(f) != want)
				m_policy->set_global_default(f, want);
		}
	}
	if (m_players) {
		// The command first: selecting Custom... is only meaningful once the
		// launcher knows what to run, and set_custom_command re-resolves
		// whether that entry counts as installed.
		m_players->set_custom_command(m_custom_cmd->text());
		if (m_terminal)
			m_players->set_terminal_command(m_terminal->text());
		m_players->set_custom_in_terminal(m_custom_terminal->isChecked());
		if (m_ytdlp_auto)
			settings_store::set_ytdlp_auto_update(m_ytdlp_auto->isChecked());
		for (QRadioButton *b : m_player_buttons) {
			if (b->isChecked()) {
				m_players->set_selected(b->property("player_id").toString());
				break;
			}
		}
	}

	if (m_downloads && !m_dir->text().trimmed().isEmpty()) {
		// **The folder is only set when it exists, and the answer is read.**
		// `mkpath`'s result was dropped, so an uncreatable path was stored and
		// every download after it failed separately -- and `set_directory` is a
		// bare setter with nothing to refuse it. Keeping the folder that works
		// and saying why is `load_tree`'s answer to the same question, one file
		// along: the person's own file stays the one being used, and the box
		// goes back to showing it rather than a path nothing can write to.
		const QString want = m_dir->text();
		if (QDir().mkpath(want)) {
			m_downloads->set_directory(want);
		} else {
			put_value(m_dir, m_downloads->directory());
			emit could_not_apply(
			    QString("The download folder %1 could not be created. "
			             "Downloads still go to %2.")
			        .arg(want, m_downloads->directory()));
		}
	}

	settings_store::set_save_mix_files(m_mix_files->isChecked());
	const QString route = m_route->currentData().toString();
	const bool route_moved = route != download_route::shared().interface_name();
	download_route::shared().set_interface_name(route);

	if (m_torrents) {
		m_torrents->set_connection_limits(m_conn_global->value(),
		                                   m_conn_torrent->value());
		m_torrents->set_seed_ratio(m_seed_ratio->value());
		m_torrents->set_listen_interfaces(m_interfaces->text().trimmed());
		m_torrents->set_sequential(m_sequential->isChecked());
		m_torrents->set_port_mapping(m_port_mapping->isChecked());
		if (route_moved)
			m_torrents->route_changed();
	}

	if (m_local_ai) {
		const QString url = m_ollama_url->text().trimmed();
		m_local_ai->set_endpoint(QUrl(url.isEmpty() ? "http://localhost:11434"
		                                            : url));
		const QString model = m_ollama_model->text().trimmed();
		// An empty field follows the default, which resolves to a model
		// Ollama has (ollama_provider::default_among).
		m_local_ai->set_model(model.isEmpty() ? QStringLiteral("llama3") : model);
		m_local_ai->set_model_chosen(!model.isEmpty());
		m_local_ai->set_probe_timeout(m_probe_timeout->value());
		// No probe here. Pressing OK is not a request to contact anything, and
		// whatever needs a backend re-probes when it needs one anyway.
	}
	if (m_external_ai) {
		const QString model = m_claude_model->text().trimmed();
		if (!model.isEmpty())
			m_external_ai->set_model(model);
		const QString key = m_claude_key->text().trimmed();
		if (!key.isEmpty())
			m_external_ai->set_api_key(key);   // memory only, never stored
	}

	settings_store::set_ai_mode(m_ai_local->isChecked()    ? ai_choice::local_only
	                            : m_ai_external->isChecked() ? ai_choice::external
	                                                         : ai_choice::automatic);
	if (m_routine_ai) {
		settings_store::set_routine_ai_mode(
		  static_cast<ai_choice>(m_routine_ai->currentData().toInt()));
		settings_store::set_routine_ollama_model(m_routine_model->text());
	}

	settings_store::save_from(m_players, m_downloads, m_torrents,
	                           m_local_ai, m_external_ai);
}
