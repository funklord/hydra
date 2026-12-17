#pragma once

#include <QSettings>
#include <QVariant>

#include "ai_provider.h"

#include "kiosk_config.h"
#include "theme.h"

#include "subscription_updater.h"

#include <QDialog>
#include <QSet>
#include <QList>

class model_tally;
class phone_link;
class QCheckBox;
class QComboBox;
class QListWidget;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QRadioButton;
class QSpinBox;
class QTimer;
class QVBoxLayout;
class download_manager;
struct ai_providers;
class player_launcher;
class torrent_download_source;

// Settings (architecture doc sec 11.3, sec 11.4).
//
// Everything here already existed as API and could only be reached by editing
// code -- the external-player choice sec 11.3 specifies in detail, and the
// BitTorrent knobs sec 11.4's whole connection-scaling argument rests on. A
// setting nobody can change is a setting that does not exist, which is why the
// caps in particular belong here: the argument for rasterbar was that the
// ceiling can be raised, and that claim is only true if someone can raise it.
//
// Values are read and written through `settings_store` below, so the dialog
// owns presentation and the store owns persistence and application.
class policy_engine;
class filter_list;
class consent_blocker;
class annoyance_log;
class web_view_factory;
class QTreeWidget;
class QPushButton;
class QStackedWidget;

class settings_dialog : public QDialog {
	Q_OBJECT
public:
	// Below this screen width the dialog lays itself out for a phone; the
	// window's drawer threshold, so "narrow" means one thing in this program.
	static constexpr int k_narrow_screen = 620;

	settings_dialog(player_launcher *players, download_manager *downloads,
	                 torrent_download_source *torrents, ai_providers *ai,
	                 policy_engine *policy = nullptr,
	                 filter_list *filters = nullptr,
	                 const QString &filters_path = QString(),
	                 consent_blocker *consent = nullptr,
	                 const QString &rules_path = QString(),
	                 QWidget *parent = nullptr,
	                 // **After `parent`, which is not where Qt usually puts
	                 // the last argument**, and deliberately: `parent` is the
	                 // one argument every existing caller passes positionally,
	                 // so anywhere else this would have been a shuffle through
	                 // eleven call sites for one new value. Appended, it costs
	                 // each of them nothing until they want it.
	                 //
	                 // Only ever used to clear browsing data, and taken as the
	                 // engine-neutral seam type so that this dialog still does
	                 // not know what engine is behind it (architecture doc
	                 // sec 19.2). Null is a supported state: the clear controls
	                 // say there is nothing to clear with rather than
	                 // disappearing, because a control that vanishes tells
	                 // nobody why.
	                 web_view_factory *views = nullptr,
	                 // Appended for the same reason `views` was, and used for
	                 // exactly one thing: to let somebody clear it. The header
	                 // on `annoyance_log` has always said `clear_host` and
	                 // `clear_all` "exist for that", and until this nothing in
	                 // the program called either -- so a record of every site
	                 // somebody complained about, with the page they were on,
	                 // could be read from the ini beside the policy and not
	                 // removed from anywhere inside Hydra.
	                 annoyance_log *annoyances = nullptr,
	                 phone_link *phone = nullptr);

	// Saving belongs to *accepting*, not to a particular button. It hung off the
	// OK button's signal, so any other route to acceptance -- code calling
	// accept(), a future default-button change, a shortcut -- would have closed
	// the window and silently discarded everything typed into it. Found by a
	// test that accepted the dialog the obvious programmatic way.
	void accept() override;
	void reject() override;

	// **Handed in rather than taken as a fourteenth constructor argument.**
	// The dialog is built from a list of collaborators already; one more
	// positional pointer is one more call site to get wrong, and the
	// subscriptions are optional -- a window with none behaves as before.
	void set_subscription_updater(subscription_updater *up);

protected:
	void resizeEvent(QResizeEvent *event) override;

signals:
	// The set changed here: added, removed, or enabled. The window owns the
	// live list, so it is the one that has to re-read the cached bodies.
	void subscriptions_changed();

	// **Emitted when the button was actually pressed and a clear went out.**
	// The shell keeps caches of its own that no backend knows about -- the
	// per-session permission answers most of all -- and the clear goes
	// straight from here to the view factory, so without this nothing in the
	// window ever learns that somebody asked to be forgotten.
	void browsing_data_cleared();
	// **Separate from the signal above, and only when it was asked for.** The
	// reports are the person's own rather than something a site left, so they
	// are never swept along with cookies -- see the checkbox for the rule this
	// follows. The window handles it because the window is where the file's
	// path lives, and clearing in one place while saving in another would be
	// one operation split across two.
	void annoyance_reports_cleared();
	// **A setting that could not be honoured, for the window to say out loud.**
	// The download folder is the case that named this: `apply()` called
	// `mkpath` on whatever was typed and dropped the answer, so a path that
	// cannot be created -- a typo, a read-only mount, a volume that is not
	// plugged in, a parent that is a file -- was accepted, written to the ini,
	// and then failed once per download with nothing connecting those failures
	// to the setting that caused them.
	//
	// **Not a `QMessageBox`.** `accept()` calls `apply()` and closes the dialog
	// immediately, so a note left in the dialog would flash and go -- and a
	// modal in a path the suite drives is a hang waiting for somebody's
	// fixture. The window's status bar is where this tree says "that did not
	// happen" already, and a signal is what a test can watch.
	void could_not_apply(const QString &text);

private:
	// Below this the category list stops being a sidebar and becomes a
	// dropdown. Named for the same reason `main_window::k_drawer_threshold`
	// is: a bare number in a comparison is a decision nobody can find later.
	static constexpr int k_narrow_threshold = 520;   // logical px
	void update_layout_mode();

	void build_privacy_page(QWidget *page);
	// The one destructive control on this dialog, so it is built apart from
	// the rest of the privacy page and reads that way on screen.
	void build_clear_section(QVBoxLayout *v, QWidget *page);
	void clear_browsing_data();
	void build_appearance_page(QWidget *page);
	void build_tabs_page(QWidget *page);
	void build_filter_page(QWidget *page);
	void rebuild_subscriptions();
	// **Deferred, because a caller may be inside one of the view's own
	// signals.** See the definition: rebuilding from `itemChanged` deletes
	// the row Qt is still editing.
	void schedule_subscriptions_rebuild();
	void write_subscriptions(const QList<subscription> &subs);
	void rebuild_filter_list();
	// The per-site exceptions list on the privacy page: what the shield has been
	// used to say, gathered in one place so it can be reviewed and undone
	// without visiting each site to find out.
	void rebuild_exceptions();
	// Put one page's controls back to what a fresh install would show. Not
	// written anywhere until OK, which is why it needs no confirmation dialog:
	// Cancel is the undo.
	void restore_page_defaults(int page);
	void export_settings();
	void import_settings();
	void update_restore_button();
	void rebuild_site_rules();
	void index_pages(QWidget *page, int page_index);
	void run_search(const QString &text);
	void build_player_page(QWidget *page);
	void build_download_page(QWidget *page);
	// The connections on offer now, with `current` chosen. A name that is not
	// up stays listed: a VPN that is down is still what downloads are set to.
	void fill_route_choices(const QString &current);
	// Probing in a settings window is an explicit act, never something that
	// happens because the window opened. Both of these are wired to a button.
	void rescan_players();
	// What yt-dlp is in use, and what the last check said.
	void show_ytdlp_state(const QString &last);
	void populate_players();
	void load();
	void apply();
	void update_custom_state();

	policy_engine           *m_policy   = nullptr;
	filter_list             *m_filters  = nullptr;
	QString                  m_filters_path;
	QTreeWidget             *m_filter_view   = nullptr;
	QTreeWidget             *m_subs_view     = nullptr;
	QLabel                  *m_subs_note     = nullptr;
	QPushButton             *m_subs_remove   = nullptr;
	// Not owned. The updater holds the subscription list so that this dialog
	// and the fetcher cannot disagree about what somebody subscribed to.
	subscription_updater    *m_sub_updater   = nullptr;
	// Set while the view is being filled, so writing a checkbox back does not
	// fire on the rows this is putting there.
	bool                     m_filling_subs  = false;
	// Coalesces the rebuild to after the current event, so the tree is never
	// cleared while Qt is inside an edit on one of its items. Made on first
	// use rather than beside the view, so no ordering between the two can be
	// got wrong.
	QTimer                  *m_subs_rebuild_timer = nullptr;
	QPushButton             *m_filter_remove = nullptr;
	QLabel                  *m_filter_note   = nullptr;
	consent_blocker         *m_consent       = nullptr;
	web_view_factory        *m_views         = nullptr;   // injected, not owned
	QCheckBox               *m_clear_cookies = nullptr;
	QCheckBox               *m_clear_cache   = nullptr;
	QCheckBox               *m_clear_links   = nullptr;
	QCheckBox               *m_clear_reports = nullptr;
	QCheckBox               *m_autofill_https = nullptr;
	QCheckBox               *m_push = nullptr;
	// Held only to decide whether the control belongs on the page at all,
	// exactly as `m_views` gates the section around it. The clearing itself is
	// the window's, through the signal above.
	annoyance_log           *m_annoyances    = nullptr;   // injected, not owned
	QPushButton             *m_clear_go      = nullptr;
	QLabel                  *m_clear_note    = nullptr;
	QString                  m_rules_path;
	QTreeWidget             *m_rules_view    = nullptr;
	QPushButton             *m_rules_remove  = nullptr;
	QPushButton             *m_rules_copy    = nullptr;
	QLabel                  *m_rules_note    = nullptr;
	player_launcher         *m_players  = nullptr;
	download_manager        *m_downloads = nullptr;
	torrent_download_source *m_torrents = nullptr;
	// The AI component's page (ai.h), or null in a build without it.
	QWidget                 *m_ai_page = nullptr;

	// One combo per policy feature, indexed by the enum, so a feature added to
	// the model turns up here without anyone remembering to add a row.
	QListWidget          *m_categories = nullptr;
	// Stands in for the list when the window is too narrow to afford a
	// permanent sidebar. See `update_layout_mode` for the threshold and why.
	QComboBox            *m_category_pick = nullptr;
	QLineEdit            *m_search      = nullptr;
	QListWidget          *m_results     = nullptr;
	// Everything findable, gathered by walking the built pages rather than
	// declared alongside each control: a registry someone has to remember to
	// add to is a registry that goes stale, and the point of a search box is
	// that it finds the setting nobody could remember the name of.
	struct searchable { QString text; int page; QWidget *widget; };
	QList<searchable>     m_index;
	// The kiosk component's page (kiosk.h), or null in a build without it.
	QWidget              *m_kiosk_page   = nullptr;
	QList<QComboBox *>    m_feature_combos;
	QTreeWidget          *m_exceptions      = nullptr;
	QPushButton          *m_exception_drop  = nullptr;
	QLabel               *m_exception_note  = nullptr;
	QLabel               *m_bundle_note     = nullptr;
	// Removals are pending until OK, like every other control on this dialog.
	// The shield applies immediately because it is a menu on a live page; a
	// dialog with a Cancel button that had already discarded rules would be
	// lying about what Cancel does.
	QSet<QString>         m_dropped_patterns;
	QComboBox            *m_appearance     = nullptr;
	QPushButton          *m_restore        = nullptr;
	QList<QRadioButton *> m_player_buttons;
	QVBoxLayout    *m_player_group_layout = nullptr;
	QLineEdit      *m_custom_cmd   = nullptr;
	QLabel         *m_player_note  = nullptr;
	QCheckBox      *m_custom_terminal = nullptr;
	QLineEdit      *m_terminal     = nullptr;   // absent on Android
	QLabel         *m_ytdlp_state  = nullptr;   // absent on Android
	QCheckBox      *m_ytdlp_auto   = nullptr;   // absent on Android
	QCheckBox      *m_ytdlp_login  = nullptr;   // absent on Android
	class ytdlp_updater *m_ytdlp_updater = nullptr;
	QLineEdit      *m_search_engine = nullptr;
	QLabel         *m_search_note   = nullptr;

	QLineEdit      *m_dir          = nullptr;
	QComboBox      *m_route        = nullptr;
	QCheckBox      *m_mix_files    = nullptr;
	QSpinBox       *m_conn_global  = nullptr;
	QSpinBox       *m_conn_torrent = nullptr;
	QDoubleSpinBox *m_seed_ratio   = nullptr;
	QLineEdit      *m_interfaces   = nullptr;
	QCheckBox      *m_sequential   = nullptr;
	QCheckBox      *m_port_mapping = nullptr;

	QSpinBox     *m_live_views   = nullptr;
	QComboBox    *m_compositing  = nullptr;
	QComboBox    *m_on_close     = nullptr;
	QComboBox    *m_spelling      = nullptr;   // absent on Android
	QListWidget  *m_spelling_list = nullptr;
	QCheckBox    *m_preload_bg   = nullptr;
	QCheckBox    *m_ask_delete   = nullptr;
	QCheckBox    *m_messenger_wait = nullptr;
	QCheckBox    *m_messenger_notify = nullptr;
	QCheckBox    *m_messenger_background = nullptr;
	QCheckBox    *m_messenger_send = nullptr;
	QCheckBox    *m_messenger_keep_unsent = nullptr;
	QCheckBox    *m_feed_act = nullptr;
};

// Where settings live between runs, and the one place that pushes them into the
// objects that use them.
//
// Split out from the dialog so startup can apply saved values without building
// any UI -- otherwise "settings persist" would quietly mean "settings persist if
// you open the dialog", which is the usual way this goes wrong.
namespace settings_store {

// The settings file, for a component that keeps settings of its own in it
// (the AI providers, ai.cpp).
QSettings settings_file();

// See the definition: every setting in the file goes through this.
void store_choice(QSettings &s, const QString &key, const QVariant &value,
                  const QVariant &fallback);

// Whether a mix leaves its tracklist files beside it (`media_sheet`).
bool save_mix_files();
void set_save_mix_files(bool on);

void load_into(player_launcher *players, download_manager *downloads,
                torrent_download_source *torrents);

void save_from(player_launcher *players, download_manager *downloads,
                torrent_download_source *torrents);

// Which backend the user picked. Read straight from storage rather than held
// on any one object, because it is a preference *about* providers rather than
// a property of either of them.
// Kiosk (sec 8). Kept here rather than on the controller for the same reason the
// AI mode is: it is a preference *about* a session that may not exist yet, and
// until now it was code-level defaults with no way to reach it from the app at
// all -- a presentation mode nobody could configure.
kiosk_config kiosk();
void set_kiosk(const kiosk_config &c);

ai_choice ai_mode();
void set_ai_mode(ai_choice mode);
// The backend for routine tasks, and the local model for them: empty means
// the main local model. See the definition.
ai_choice routine_ai_mode();
void set_routine_ai_mode(ai_choice mode);
QString routine_ollama_model();
void set_routine_ollama_model(const QString &model);
// The AI load knob, 10 to 100 per cent; 100 when never set. Kept because a
// person who turned the AI down meant it for the next job too.
int  ai_load();
// The per-model tally of checked AI answers (`model_tally`), kept with the
// settings so which tasks a model is weak at is known across restarts.
void load_tally(model_tally *tally);
void save_tally(const model_tally &tally);
void set_ai_load(int percent);

// Light, dark, or follow the desktop. Default is to follow -- see `theme.h` for
// why that is harder than it sounds.
theme::choice appearance();
void          set_appearance(theme::choice c);

// The search template the address bar uses when what was typed is not an
// address, with `%1` standing for the terms. Stored rather than compiled in
// because the engine somebody searches through is theirs to choose, and it is
// the one setting here that sends what they typed to a third party.
QString search_engine();
void    set_search_engine(const QString &tmpl);

// The shipped template, named because three places want it: the fallback this
// store reads when nothing is set, the placeholder the field shows, and
// Restore Defaults. Two of those already held their own copy of the string,
// and the third did not reset the control at all.
QString default_search_engine();

// Whether autofill refuses a page that is not HTTPS.
//
// **The mechanism existed and the surface did not.** `autofill_controller`
// has had `set_https_only` since it was written, the architecture doc asks
// for "an HTTPS-only-fill option", and the feature's own description on the
// privacy page says autofill is limited to HTTPS "unless that requirement is
// turned off" -- while the only caller of the setter anywhere in the tree was
// a test. So the sentence described a control nobody could reach.
//
// Defaults to true, which is what the controller's own member defaults to:
// filling a password over plain HTTP puts it on the wire.
// Where a saved password may be typed: HTTPS pages only, unless turned off.
// The default lives here because the setting is stored in every build;
// autofill_controller agrees with it (keepass.cpp asserts so).
constexpr bool k_autofill_https_only_default = true;
bool autofill_https_only();
void set_autofill_https_only(bool on);
// Whether sites may be woken by their own servers -- the Push API, through
// the engine's push service (project.md, #web-push). Off unless chosen.
bool push_messages();
void set_push_messages(bool on);

// How many tabs keep a live engine view. Beyond this the least-recently-used
// one is written to a state blob and its view destroyed, so coming back to it
// is a page load rather than a switch -- see `main_window::live_view_cap`,
// which is the one that decides and which this is only the stored half of.
int  live_view_cap();
void set_live_view_cap(int n);

// **How the engine composites a page** (holder, 2026-12-15, after Hydra
// froze twice in a day in Qt WebEngine 6.10.2: the main thread waiting on
// the compositor's bindings while the in-process GPU thread waited in
// `Compositor::bind` for it). "" follows the build, "gpu" or "software" is
// a choice; read before the engine starts, so a change takes effect at the
// next start. Software compositing hands Qt frames drawn in memory, which
// does not take that lock; pages are still painted on the GPU.
QString compositing_choice();

// **What is typed into pages, checked for spelling** (project.md #spelling).
// Following the system is the default and is kept as no key at all; off is a
// choice with no languages.
struct spelling_choice {
	bool        follow = true;
	QStringList languages;   // dictionaries, where not following
};
spelling_choice spelling();
void            set_spelling(const spelling_choice &c);
// What that comes to on this machine: the dictionaries to check with.
QStringList     spelling_dictionaries();
void set_compositing_choice(const QString &choice);
constexpr bool k_gpu_compositing_default = false;
bool gpu_compositing();

// Whether a tab that opens in the background is loaded before it is clicked.
// Bounded by `live_view_cap()` -- a preload never evicts a live view -- so
// the cost is already the budget above rather than a second one.
bool preload_background_tabs();
// Whether yt-dlp is kept up to date from its signed releases. On unless
// turned off; see `ytdlp_updater`.
bool ytdlp_auto_update();
void set_ytdlp_auto_update(bool on);

// **The YouTube login for yt-dlp without asking**, once a guest was refused
// as a bot. Off: Find Media offers it on a button instead, for that page.
bool ytdlp_youtube_login();
void set_ytdlp_youtube_login(bool on);
void set_preload_background_tabs(bool on);
// Whether deleting a tab or folder asks first. Off unless turned on: a
// delete is undoable.
bool ask_before_delete();
void set_ask_before_delete(bool on);
// Whether Messenger's page may go while its window is in the background
// (messenger_app::k_away).
bool messenger_let_wait();
void set_messenger_let_wait(bool on);
// Whether the Messenger window announces a message that arrives while it is
// in the background (project.md, #site-app-notify).
bool messenger_notify();
void set_messenger_notify(bool on);
// Whether Messenger is read with its window closed, from the browser's start
// (project.md, #site-app-background).
// What closing the window does (#tray): empty, the default, stays running
// while Messenger is watched; "stay" and "quit" are choices.
QString close_choice();
void    set_close_choice(const QString &choice);
// Whether the person was told, once, that closing left it running.
bool tray_told();
void set_tray_told();
bool messenger_background();
void set_messenger_background(bool on);
// Whether the Messenger window may send (project.md, #site-app-send).
bool messenger_sending();
void set_messenger_sending(bool on);
bool messenger_keep_unsent();
void set_messenger_keep_unsent(bool on);
// Whether the feed window may like and comment (project.md, #site-app-feed-act).
bool feed_acting();
void set_feed_acting(bool on);

}  // namespace settings_store
