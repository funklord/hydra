#pragma once

#include <functional>
#include <memory>

#include "tree_diff.h"   // for the sec 9.4 undo snapshot
#include "cosmetic_filters.h"
#include "site_extractor.h"
#include "site_rules.h"
#include "mirrored_tab.h"
#include "filter_subscription.h"   // for the subscribed lists' index
#include "subscription_updater.h"
#include "media_lookup.h"

#include <QIcon>
#include <QWidget>
#include <QHash>
#include <QElapsedTimer>
#include <QMargins>
#include <QPointer>
#include <QUrl>
#include <QSet>
#include <QStringList>
#include <QString>

enum class ai_choice;
class annoyance_log;
class reading_log;
class channel_rules;
namespace ad_probe { struct findings; }
struct media_reading;
struct resolved_media;
class annoyed_dialog;
class tab_investigation;
class investigation;
class ai_job_queue;
class ai_jobs_dialog;
class notification_store;
class notification_window;
struct investigation_evidence;
class tab_tree_view;
class QLayout;
class QSplitter;
class QStackedWidget;
class QLineEdit;
class QComboBox;
class QLabel;
class QProgressBar;
class find_bar;
class QMenuBar;
class QStatusBar;
class QToolButton;
class QAction;
class QTimer;
class QPoint;
class QCloseEvent;
class QEvent;
class tab_tree_model;
class tree_sort_proxy;
class tree_flat_proxy;
class QListView;
class QSortFilterProxyModel;
class state_store;
class policy_engine;
class web_view_backend;
class web_view_factory;
class site_policy_dialog;
class kiosk_mode;
class ai_provider;
class media_detector;
class player_launcher;
class download_manager;
class downloads_dialog;
class media_dialog;
class torrent_download_source;
class ytdlp_resolver;
class mse_tap;
class site_apps;
class stream_assembly;
class capture_source;
class engine_download_source;
class extractor_signals;
class filter_signals;
class filter_list;
class cosmetic_filters;
class request_filter;
struct stream_context;
class keepass_window;
class consent_blocker;
class antiadblock_watch;
class local_proxy;
class phone_link;
class element_picker;
struct ai_providers;
struct node;

// True for a page loaded over a plaintext connection, where what the user
// types can be read on the wire. Among page schemes only http qualifies:
// https is secure, and file:, about: and data: are not network loads at all.
// Following the modern convention this signals only *insecurity* -- https is
// the default expectation now, not a padlock to celebrate.
bool scheme_is_insecure(const QUrl &url);

// The shell: a splitter with the tab tree on the left and a stack of
// chrome-less web views on the right (architecture doc sec 6). Tabs follow a
// lifecycle -- unopened -> open (live view) -> suspended (history blob) -- with a
// small cap on how many views stay live at once (sec 5.4).
//
// A plain QWidget rather than a QMainWindow, stacking the classic desktop
// furniture itself in one QVBoxLayout: menu bar, toolbar, splitter, status bar.
// QMenuBar and QStatusBar are ordinary widgets and work fine outside a
// QMainWindow, so laying them out directly costs nothing and keeps the window's
// structure explicit -- which kiosk mode (sec 8) and the Android drawer layout
// (sec 19.3) both need to rearrange later.
class main_window : public QWidget {
	Q_OBJECT
	// Components that need the window's insides: kiosk mode (Kconfig KIOSK)
	// moves the page between this window's stack and its stage, and
	// KeePassXC (KEEPASS) uses the status bar, the view in front and the
	// policy, and the site apps (SITE_APPS) the view factory, the AI queue,
	// the players and a tab opened. Friends rather than a public surface
	// that would exist for one component each.
	friend class kiosk_mode;
	friend class keepass_window;
	friend class site_apps;
public:
	// The factory and policy engine are injected rather than constructed here:
	// that is what keeps this class free of any engine-specific type, and it
	// leaves main() as the single place naming a concrete backend
	// (architecture doc sec 19.2). Both must outlive the window.
	main_window(web_view_factory *factory, policy_engine *policy,
	             request_filter *filter, QWidget *parent = nullptr);
	~main_window() override;

	bool load_tree(const QString &path);
	// Whether load_tree warms recently used tabs in the background
	// (Settings' own choice still applies); off for a tree just seeded from
	// the example, whose tabs nobody has used.
	void set_warm_tabs(bool on) { m_warm_tabs = on; }
	// Help > Keyboard Shortcuts: the keys, read from the menus. The rows
	// are {menu, command, keys}, one per action that has a key.
	void show_shortcuts();
	QList<QStringList> shortcut_rows() const;
	// **A web notification was clicked** (project.md, #web-push): the window
	// comes forward and the site's tab is shown -- the one seen most recently,
	// or a new one at the site -- since a service worker cannot open anything
	// in this engine. Facebook's and Messenger's go to Tools -> Messenger.
	void notification_clicked(const QUrl &origin);
	// A site's own notification arrived (#web-push): Facebook's starts a
	// Messenger look now, rather than at the next timed one.
	void site_notified(const QUrl &origin);

	// **Say in the window that this session has nowhere to save.** Called by
	// `main()` when neither the tree it was asked for nor the personal one
	// could be loaded, which leaves `m_tree_path` unset -- and every writer
	// here is guarded on the path it never got, so the browser comes up
	// working and persists nothing at all: no tree, no view state, no tab
	// histories.
	//
	// It is the counterpart of `keep_or_disown`, which says exactly this for
	// the policy file, the filters and the annoyance log. The tree was the one
	// store with no such line, and the reason it went unnoticed is that
	// `load_tree` does print one -- to stderr, which a desktop launch has
	// nowhere to show. `main()`'s fallback also dropped the second load's
	// return value, so even the stderr line was the first attempt's.
	//
	// **Silent when the window does have a path**, which is the difference
	// between this and a warning keyed on `load_tree`'s answer: that returns
	// false for two states, and the other one -- refused a file it could not
	// read, rescued to a `.new` name beside it -- saves perfectly well and
	// says so itself.
	void warn_no_tree(const QString &path);
	// Says that a tree named on the command line did not exist and was
	// started empty, which is otherwise indistinguishable from a tree whose
	// tabs are gone. Not for the personal tree's first run, which is seeded.
	void note_new_tree(const QString &path);

	// What a fetch outside the engine should say about itself, for the page
	// `v` is on: the Referer that page would send, and what this browser
	// calls itself.
	//
	// **One function because it was two copies of two lines**, and one of the
	// two lines was missing from both -- the comment beside them promised the
	// User-Agent for as long as it existed while only the Referer was set.
	// A named thing can also be asked, which two lines inside a function that
	// opens a modal cannot.
	stream_context page_context(web_view_backend *v) const;

	// Open an address as a tab, for a url handed to us from outside: the
	// desktop entry declares `Exec=hydra %U` and registers http and https, so
	// every link clicked in another application arrives here as argv[1].
	//
	// Before this existed that argument was read as a *tree path*, which does
	// not exist, so the window came up empty and the link was silently
	// dropped -- a browser that installs as the default browser and then
	// discards what it is asked to open.
	// Returns the node it made, so a caller opening several addresses can put
	// the first one back in front afterwards -- opening three files from a file
	// manager should land on the first, the way every other browser does, and
	// each `open_url` makes its own tab the live one.
	node *open_url(const QUrl &url);

	// One address, opened the way a command line or a handover means it: a page
	// becomes a tab and anything else goes to whatever can take it, which for a
	// magnet is the torrent source. Returns the node when it made one, so a
	// caller opening several can finish on the first page.
	//
	// **Both callers route through here rather than each deciding.** `main()`
	// and the single-instance handler used `open_url` directly, which makes a
	// tab out of whatever it is given -- so a magnet arriving that way became a
	// tab with the magnet as its title, which is the defect
	// `open_new_window`'s comment records for links with `target="_blank"`.
	node *open_argument(const QUrl &url);

	// What `hydra --messages` asks of a running copy (#site-app-export):
	// write what the site apps have read to their store now, so the file
	// another program reads is current. True when the file is current --
	// written, or nothing read this session; `why` says what went wrong.
	bool save_site_store(QString *why);
	// `hydra --messages --read THREAD` (#site-app-export): read a
	// conversation on Messenger's hidden page now, `older` pages back. The
	// answer is "reading" or why not; read_status then says "reading",
	// "done N" or "failed: ...". Refused while the Messenger window is open,
	// which has the page and would see its conversation switched.
	QString read_conversation(const QString &thread, int older, bool structure = false,
	                          bool again = false);
	// `hydra --messages --structure` alone: the next conversation the person
	// opens in the Messenger window has its shape recorded. Kept until the
	// window exists if it does not yet.
	QString record_structure_next();
	QString read_status(const QString &thread) const;
	void cancel_reading(const QString &thread);

	// Bring a node that is already in the tree to the front. `open_node` does
	// this and several other things and is private for that reason; this is
	// the narrow half a caller outside the window needs, and it exists because
	// `main()` opening three addresses has to finish on the first of them.
	void show_node(node *n);

	// Open one of the store screenshots' views over the demo profile. Called
	// only when the app was started for a screenshot; see `store_view.h`.
	void show_store_view(const QString &name);

	// Write everything that must survive the process, and suspend the live
	// views doing it. Called by `closeEvent` and by a shutdown signal, which
	// are the two ways this browser ends; see the definition for why one list
	// serves both. Not a checkpoint -- it tears the views down.
	// Whether the tab tree reached the disk. **The tree is the document**, so
	// a caller that can still ask a question -- `closeEvent` -- has to know,
	// and one that cannot -- the signal handler, mid-logout -- has at least
	// something to log. Everything else it writes is recoverable state; the
	// tree is not.
	bool save_everything();

	// **Back from the tray, or to the front** (#tray): shown where closing it
	// only put it away, with the tab that was in front opened again. Not
	// under a kiosk, which hides this window on purpose.
	void come_back();
	// File > Quit and the tray's: ends Hydra, whatever closing the window does.
	void quit_hydra();
	bool in_tray() const { return m_in_tray; }

protected:
	void closeEvent(QCloseEvent *event) override;

	// **The view's own state, which nothing used to persist.** `closeEvent`
	// wrote the model and the policy and stopped there, so which folders were
	// open, which tab was in front and where the window sat were all discarded
	// every time -- and `load_tree` then called `expandAll()`, which would have
	// flattened them even if they had been kept.
	void save_view_state() const;
	void restore_view_state();
	void resizeEvent(QResizeEvent *event) override;
	void moveEvent(QMoveEvent *event) override;
	bool event(QEvent *e) override;   // routes status tips to the status bar

private slots:
	void on_tree_activated(const QModelIndex &proxy_index);
	void on_flat_activated(const QModelIndex &index);
	void open_url_externally(const QUrl &url);
	void forget_subtree(node *n);
	// Put the password key back to its resting state: present, greyed, and
	// saying why. Shared by creation and by every navigation.
	void save_tree_soon();
	// The view state's equivalent, on a timer of its own. See the definition
	// for why it is not the same timer as the tree's.
	void save_view_soon();
	// And the tabs' navigation histories, which are the third thing a crash
	// used to take. `flush_blobs` writes only the tabs that have navigated
	// since it last ran, which is what `m_blobs_dirty` is for.
	void save_blobs_soon(const QString &id);
	void flush_blobs();
	// The imported back/forward records, which live beside the tree file
	// rather than in it. Both walk the whole tree from the root when called
	// with no argument.
	int  persist_histories(node *from = nullptr);
	void restore_histories(node *from = nullptr);
	void new_folder();
	node *selected_parent() const;
	void update_selection_actions();
	node *selected_node() const;

	void on_sort_mode_changed(int combo_index);
	void keep_sorted_order();
	void on_search_changed(const QString &text);
	void navigate_to_address();
	// The address bar's suggestions for what has been typed so far, from the
	// tree (`address_suggest.h`).
	void refresh_suggestions(const QString &typed);
	// Drop the caches this window keeps that no backend knows about. Called
	// whenever browsing data is cleared, from the settings page or from
	// kiosk mode's own forgetting.
	void forget_shell_caches();
#ifdef Q_OS_ANDROID
	// Open a url another application handed this one, if there is one waiting.
	void open_handed_url();
#endif
	// Downloads that are publicly observable (sec 11.4) get an explanation before
	// they start, never after.
	void confirm_public_download(const QString &source_id, const QString &note,
	                              int job_id);
	// `headers` go with the request: a page's own download on Android carries
	// the WebView's cookie, user agent and referer, since the fetch is ours.
	// `file_name` is the server's own, where it gave one, and `vouched` says
	// something that knows called this a file, so its shape is not judged.
	void start_download(const QUrl &url, const QMap<QString, QString> &headers = {},
	                    const QString &file_name = QString(), bool vouched = false);
	void open_downloads();
	void open_notifications();
	// The list of AI work (#ai-jobs), and the knob both panels turn.
	void open_ai_jobs();
	void apply_ai_load(int percent);
	void refresh_ai_jobs_button();
	// Look the current page up with yt-dlp, unless a good answer for it is
	// already cached (`media_lookups`). `forced` is Refresh: the cached one is
	// dropped first, and a reason it cannot run is said rather than skipped.
	// `with_login`: asked with the YouTube account signed in here, after
	// YouTube refused a guest (project.md, #youtube-bot-check).
	// `updated`: asked again because a failure brought a newer yt-dlp, so
	// a failure now is the answer (project.md, #ytdlp-update-on-failure).
	// **A download that ended while nobody was looking** is said by the desktop
	// (project.md #download-notice). Followed here by each job's state, as a
	// torrent, a page's file and a pair of streams each end their own way.
	void note_ended_downloads();
	// **Watch in Player**: the page's best stream, once any lookup of it is
	// done (project.md #watch-key). `settle_watch` is the second half.
	void watch_in_player();
	// Whether these tabs' pages may go, and those under them: each that says
	// it has unsaved work is asked about, until one is kept (#unsent-work).
	bool pages_may_close(const QList<node *> &going);
	void settle_watch();
	void look_up_media(bool forced, bool with_login = false, bool updated = false);
	// What a failed lookup comes to, once there is no newer yt-dlp to try.
	void lookup_failed(const QUrl &page, const QString &error, bool bot, bool with_login);
	QUrl current_page() const;
	// Write the lookups to `m_lookups_path`, unless it was disowned.
	void save_lookups();
	// Put the page in front's cached rows in the list, once per page.
	void show_cached_lookup(web_view_backend *v);
	void toggle_capture();
	void learn_this_site();
	// Run a stored extractor for this host, if there is one, and file what it
	// finds with everything else the page offers.
	int  apply_extractor(const QString &host, const QUrl &page);
	void poll_capture();
	// One place decides what the media badge says, since two sources feed it.
	void refresh_media_affordance(const QString &site_host);
	void open_settings();
	// The one place that resolves which backend to use (sec 9.1). Returns null
	// when the user's choice cannot be satisfied, with `why` set.
	ai_provider *choose_ai(QString *why);
	// **A provider of its own** for work that runs beside other AI work, the
	// same backend and settings as `chosen`, owned by `owner`. The two shared
	// providers carry one request at a time and a send aborts the one in
	// flight, so an investigation and a media reading together cancelled each
	// other, and each one's reply reached the other's listener.
	ai_provider *own_ai(ai_provider *chosen, QObject *owner);
	// `choose_ai` for a given choice rather than the main setting's.
	ai_provider *choose_ai_for(ai_choice mode, QString *why);
	void go_back();
	void go_forward();
	void reload_page();
	void flush_tree();
	void open_site_controls();
	void on_policy_changed();
	void on_about();
	void open_reorganizer();
	void open_media();
	void open_filter_evolution();
	void start_element_picker();
	void open_site_rules();
	// One click, at the moment something got through. See annoyance_log.h for
	// why this is worth a toolbar slot of its own rather than a menu item.
	void report_annoyance();
	// The half of it that runs once the page has answered whether an ad is
	// on screen. Separate because that answer arrives asynchronously.
	void file_annoyance(web_view_backend *view, const QUrl &page,
	                    const ad_probe::findings &found, const QStringList &tells);
	// The model loop behind the window's Work On It button, on that tab.
	void start_investigation(annoyed_dialog *dlg, web_view_backend *view,
	                         const investigation_evidence &ev);
	void keep_investigated_rules(const QStringList &rules,
	                             const QString &note = QStringLiteral("kept from an investigation"));
	void wire_trial_ending(annoyed_dialog *dlg, tab_investigation *hands);
	void remove_cover(annoyed_dialog *dlg, web_view_backend *view,
	                  const QString &host, const QStringList &rules);
	// Tools -> Media -> Recent Readings.
	void open_readings();
	// yt-dlp's streams listed once what they are has been read: named from
	// the reading, and the reading and its weaknesses said.
	// `ruled`: the channel rule that decided the artist and title, in words.
	// `provisional`: by the rules alone, to be played now; the reading that
	// is kept follows.
	void list_resolved_media(const QString &host, const QUrl &page,
	                         const resolved_media &m,
	                         const media_reading &r, ai_provider *ai,
	                         const QString &ruled = QString(), bool provisional = false);
	// The other half: did the rules just applied break this page? Reachable
	// only while there is something to confirm. See main_window.cpp.
	void confirm_rules();
	void offer_confirmation(const QStringList &added, const QString &host);
	void undo_reorganize();
	void undo_delete();
	void on_media_found(const QString &site_host, int count);

private:
	QMenuBar *build_menu_bar();
	// Report a write that did not happen. Every persistent writer here returns
	// whether it succeeded and every caller used to drop the answer, so a full
	// disk or an unwritable profile lost the change in silence. Not a slot: it
	// is called from the handlers that save, and returns what it was told so a
	// caller can still branch on it.
	bool saved_or_said(bool ok, const QString &what);
	// Where a row actually is: its live view's address where it has one, and
	// the address it was filed at where it has not. See the definition for why
	// the two differ and which callers need which.
	QString address_of(const node *n) const;
	// Show or hide the tab tree, whichever shape the window is in. On a narrow
	// window that is the drawer sliding over the page; on a wide one it is the
	// splitter's first pane. One entry point for both, because the button is
	// one button and the person pressing it is asking one question.
	void set_tree_visible(bool visible);
	// Put the number of banners waiting into the menu entry that reviews them.
	// **`found_unanswerable` had no listener anywhere**, so the one loop in
	// this project whose evidence *is* the proposal announced itself to
	// nobody: a person had to open Tools and guess.
	void refresh_banner_affordance();
	// Connect a per-view consent blocker's signals to the window.
	void wire_consent(consent_blocker *c);
	// **Give up the path to a file that is there and would not load.**
	//
	// Every store in this window loads a file at startup and saves it back
	// later, and each of them answers "there is nothing here yet" and "I could
	// not read what is here" with the same `false`. The first is an ordinary
	// first run. The second, treated as the first, means the store sits empty
	// and the next save writes that emptiness over the file -- which is how a
	// read failure becomes data loss.
	//
	// So the caller decides, using the one fact the store does not have: does
	// the file exist. When it does and the load refused, the path is cleared
	// and the writers guarded by `isEmpty()` -- all of them -- leave it alone
	// for the session. Returns whether the path survived.
	bool keep_or_disown(bool loaded, QString *path, const QString &what);
	void update_status();
	// Tell the page-scoped bridges which site is on screen. Called whenever that
	// can change: a navigation in the current view, and a switch to another one.
	// Grey the navigation buttons to match what the page can actually do.
	void update_navigation();

	// Put the page in the window title, so a task switcher says which one.
	void update_window_title();
	// **Two pages side by side** (architecture sec 6; project.md
	// #side-by-side). The one clicked in is the one in front: everything that
	// asks `current_view` is about that side.
	void open_beside(node *n);
	// `keep_active`: the side in front is the one that stays, whichever it is.
	void close_beside(bool keep_active = false);
	void toggle_beside();
	void bring_up(web_view_backend *view);        // on the side in front
	void take_off_screen(web_view_backend *view); // about to be destroyed
	bool is_on_screen(web_view_backend *view) const;
	void follow_focus(QWidget *now);
	void show_active_side();                      // the chrome, for that page
	void refresh_panes();

	// Show or hide the loading bar, and say so when a page does not arrive.
	void open_find();

	// Page zoom: step through a fixed ladder, and remember it per tab.
	void step_zoom(int direction);          // -1, 0 to reset, +1
	void apply_zoom(web_view_backend *view, const QString &node_id);
	// Write the per-tab zoom map to disk so a zoomed page comes back zoomed.
	// Reports whether the write landed, like every other store here. It used
	// to return void with `commit()`'s answer discarded, so a zoom that could
	// not be written was indistinguishable from one that was.
	bool save_zoom() const;

	// **Everything the shell keys by node id, visited from one place.**
	//
	// Two events have to walk the whole set: a node being deleted, and a node
	// being re-minted when it is dragged out of a session mirror. They were
	// two separate lists written by hand, and both were short by the same two
	// entries -- `m_zoom` and `m_blobs_dirty` -- while the comment over the
	// second one said "everything here that is keyed by id has to follow it".
	//
	// A map added later is still added by hand, but it is added in one region
	// of one file with both callers in view, rather than in two handlers that
	// do not mention each other.
	void forget_node_state(const QString &id);
	// Read every enabled subscription's cached body through
	// `filter_subscription::read` and fill `m_subscribed` with what this build
	// can enforce. Returns how many rules were taken, in all.
	//
	// **The gate runs on load and not only on fetch**, which is what makes it
	// the only way into that list. The bodies are kept as fetched, so a cache
	// written when this build read fewer kinds of rule is read again by one
	// that reads more -- and a body that was fine when fetched and is nonsense
	// on disk now is refused here rather than enforced.
	int load_subscriptions();
	// **The whole reload, coalesced, because it is too slow for a click.**
	// See the definition: one toggle re-reads and re-parses every enabled
	// list and re-injects into every view.
	void reload_subscriptions_now();
	// Put the scriptlet patches into a view, or take them out again.
	//
	// **At view creation rather than on navigation**, because a scriptlet has
	// to be in place before the page's own scripts run and a navigation is
	// noticed after the document it should have patched exists. One script
	// carries every call, each with the site its rule named, and the frame
	// decides whether it is one of them -- which is also what makes it right
	// in an iframe, where an embedded player has its own hostname.
	void inject_scriptlets(web_view_backend *view);
	// Re-read the policy into every live view and re-filter their scriptlets.
	// Idempotent, so a view the change does not concern costs a comparison.
	void reapply_policy_to_views();
	// **The view half of forgetting an id**, shared so the two places that do
	// it cannot drift: `forget_subtree`, which has a node, and the live cap's
	// last resort, which by definition does not. Removing the widget from the
	// stack is the part that was missing from the second one -- see
	// `enforce_live_cap`.
	void forget_view(const QString &id);
	void rekey_node_state(const QString &was, const QString &now);

	// Show where a hovered link would go, or clear it when the pointer leaves.
	// Public so a test can drive the presentation without an engine: what is
	// worth checking is the eliding and the clearing, not Qt's own signal.
public:
	// Public for the same reason `m_views_by_id` is: the two functions above
	// have to keep it in step with the tree, and the only way to see that they
	// did is to read it. A view's own `zoom_factor()` cannot answer -- the
	// widget survives a rename, so it reports the right number whether or not
	// the map followed the id.
	struct followed_job {
		bool   ended = true;
		qint64 since = 0;   // by m_clock
	};
	QHash<int, followed_job>    m_followed_jobs;
	class qtkit_desktop_notifier *m_download_notifier = nullptr;
	class page_pane           *m_main_pane = nullptr;
	class page_pane           *m_side_pane = nullptr;   // absent on Android
	QPointer<web_view_backend> m_side_view;             // null with one page shown
	bool                       m_side_active = false;
	bool                       m_moving_page = false;   // the focus goes where it likes meanwhile
	QAction                   *m_beside_action = nullptr;
	QSet<QString>          m_muted_tabs;    // node ids asleep muted; for this run only
	QHash<QString, double> m_zoom;          // node id -> factor, 1.0 omitted
	QString m_zoom_path;                    // where m_zoom is persisted

	void show_link_target(const QUrl &url);

	// A page whose renderer died. Public for the same reason as the one above:
	// the wiring is one line and the part worth checking is what gets said.
	void report_render_crash(const QString &host);

	// A certificate was refused. Public for the reason the others are: the
	// wiring is one line and the wording is the part that matters.
	void report_certificate_rejected(const QUrl &url, const QString &reason);

	// A page asked for another window. Returns the node it made, or nullptr if
	// the request was refused -- public so a driver can ask for one without an
	// engine, since the decision is the part worth checking.
	// `adopt`, when given, is filled with the backend that should take over
	// the engine's pending window request -- see `new_window_requested`. The
	// view is then created *without* loading anything, because the request
	// carries the navigation and doing it twice would replay a one-time OAuth
	// url.
	void open_external_url(const QUrl &url);   // a link that is not a page
	bool call_on_phone(const QUrl &url);       // a telephone number, to the paired phone
	// `background` is the engine saying the person asked for a tab and asked
	// not to be taken to it -- a middle-click or Ctrl+click.
	node *open_new_window(const QUrl &url, bool user_initiated,
	                       bool background,
	                       web_view_backend **adopt = nullptr);
	void view_page_source();
	void present_fullscreen(web_view_backend *view, bool on);
	node *open_child_tab(node *parent, const QUrl &url);
	void  toggle_lock(node *n);
	bool  allow_navigation(web_view_backend *view, const QUrl &url,
	                        bool in_main_frame, bool user_initiated);

private:
	// **Everything the chrome says about the page in front of you.** Five
	// separate pieces of state -- the title, the navigation buttons, the
	// loading bar, the find count and the link target -- each needed hooking
	// into the same four places, and the window title was already added to
	// three of the four, going stale on every tab switch until that was found.
	// One call, so the sixth is right by construction.
	void page_changed();
	bool m_link_shown = false;
	// Which url a certificate was refused for, so the generic failure message
	// that follows can be suppressed *for that url only*. Held as identity
	// rather than as a flag: a flag needs clearing, every event available to
	// clear it can fail to fire on a failing load, and it then silences the
	// next failure instead of its own.
	QUrl m_cert_url;
	// While a load runs, the Reload button is a Stop button.
	void set_loading(bool loading);
	bool m_loading = false;

	void on_load_progress(int percent);
	void on_load_finished(bool ok);

	void sync_page_context();          // refresh the status bar's permanent counts
	web_view_backend *current_view() const;
	// `load_now` is false only when something else is about to drive the
	// navigation: a window request adopted through `openIn` performs its own,
	// and a page loaded here first would be thrown away or, worse, would spend
	// a single-use url.
	void open_node(node *n, bool load_now = true);            // create/restore a live view and show it
	// The loading half of `open_node`, which shows nothing. Two callers: that
	// one, and `preload_node`.
	web_view_backend *ensure_view(node *n, bool load_now);
	// **Give a background tab its page before anybody asks for it.** A row
	// that never took the foreground had no view and therefore no load, so
	// the first click on it paid the whole fetch -- which on a slow site is
	// the wait this exists to remove. Bounded by `live_view_cap()`, parked at
	// the back of the LRU, and it shows nothing.
	void preload_node(node *n);
	// The same, for the tabs a restored session was last in, ordered by
	// `last_seen` and deferred to the event loop so it cannot delay the
	// window appearing.
	void preload_recent_tabs();
public:
	// **Public, like the members below, so a test can drive them.** What a
	// warm-up must never do -- exceed the cap, evict a page in use, touch
	// `last_seen`, or warm a magnet row -- is only assertable by calling it,
	// and the alternative is a suite that reaches the behaviour through a
	// popup it has to fake an engine for.
	void preload_background_tab(node *n) { preload_node(n); }
	void warm_recent_tabs() { preload_recent_tabs(); }
private:
	void suspend_node(node *n);         // serialize + tear down the live view
	void touch_lru(const QString &id);
	void enforce_live_cap(const QString &keep_id);
	void mark_dirty();
	// `force` is for the moments the bar is answering the person rather than
	// reporting a navigation -- a tab switch, an address just entered. Without
	// it a half-typed address is left alone; see the definition.
	void update_address(const QString &url, bool force = false);
	void apply_policy(web_view_backend *view, const QString &host);

	// sec 19.3's adaptive layout. A horizontal splitter is right on a desktop and
	// unusable on a portrait phone, where it leaves the page a strip too narrow
	// to read -- measured on a device before this existed. Narrow windows get the
	// tree as a drawer that slides over the content instead; wide ones keep the
	// splitter exactly as it was.
	//
	// Driven by the window's own width rather than by the platform, because the
	// thing that makes a splitter wrong is the aspect ratio and a desktop window
	// dragged narrow has the same problem.
	void update_layout_mode();
	void set_drawer_open(bool open, bool animate = true);

	// **What the drawer covers, told in one place.**
	//
	// The drawer overlays the find bar, and a covered widget has to leave the
	// tab chain or the keyboard walks behind the drawer. Three paths change
	// that: opening, closing, and leaving drawer mode altogether -- and the
	// third assigns `m_drawer_open` directly rather than calling
	// `set_drawer_open`, because by then `m_drawer_mode` is already false and
	// that function would return at its guard.
	//
	// So the first version of this left the find bar disabled for ever after
	// a window was widened with the drawer open: `Ctrl+F` dead for the rest
	// of the session, with nothing on screen to say why. One function the
	// three paths share, rather than a third copy of the same two lines.
	void set_drawer_cover(bool covered);

public:
	// Android's Back button, answered the way a browser has to answer it.
	//
	// **Nothing handled it, and Qt's default is to finish the activity** -- so
	// Back closed the whole browser, from anywhere, including with a menu open.
	// Reported from the phone as menus that cannot be dismissed without losing
	// the app.
	//
	// Returns true when it was consumed. The order is the one every mobile
	// browser uses and each step is the least destructive thing still available:
	// close what is in front of the page, then close the drawer, then go back in
	// history, then up the tree to the tab this one was opened from, and only
	// then let Android have it. Public so the order can be tested.
	bool handle_back();

protected:
	// Installed on the application on Android, so it sees the Back key even
	// while a popup holds the grab -- which is exactly the case that was
	// broken, and a filter on this window alone would never have seen it.
	bool eventFilter(QObject *watched, QEvent *event) override;

public:

	// **What a cosmetic selector would hide on the other tabs loaded now**
	// (sec 12's known-clean set, its cosmetic half). Every live view except
	// the one in front, and only those `scope` applies to (empty: all), is
	// asked how many visible elements match; `done` gets "host (n)" for each
	// with any, once all have answered or after three seconds. A view that
	// closes meanwhile is simply not counted.
	void probe_cosmetic(const QString &selector, const QString &scope,
	                    std::function<void(const QStringList &)> done);

	static constexpr int k_drawer_threshold = 620;   // logical px

	// **The narrowest the address bar is allowed to get**, in logical px.
	//
	// It had no minimum, so the toolbar handed it whatever the buttons left
	// over: 65 px on a 320-wide phone, about eight characters, for the one
	// control a browser is mostly made of. Eight icon buttons kept their full
	// width beside it. A `QToolBar` overflows its trailing actions into the
	// extension menu when they no longer fit, so giving the field a floor
	// spends that overflow on the buttons instead -- which is the right way
	// round, since a button in the extension menu is two taps away and a
	// hostname you cannot read is not anywhere.
	//
	// Measured rather than chosen, in the toolbar's own font and against the
	// worst case, which is Android:
	//
	//     www.example.com                       105 px of text
	//     two inline actions (clear, and Go)     48 px  -- Android has both
	//     frame                                  2 px
	//                                           ---
	//                                           155 px, rounded to 160
	//
	// `www.example.com` is the widest of the hostnames measured; the desktop
	// carries only the clear action, so it has 24 px more than this allows
	// for. The floor costs nothing structurally -- the window's own minimum
	// stays 223 either way, because the overflow happens inside the toolbar.
	static constexpr int k_address_min = 160;        // logical px

	// **How many tabs keep a live engine view**, and it is a setting rather
	// than a constant now.
	//
	// It was 4, and a fifth tab evicted the least-recently-used one: its
	// history went to a state blob and its `QWebEnginePage` was destroyed, so
	// coming back to it built a fresh page, re-wired every callback, re-ran
	// every injected script and re-loaded the document. Every other browser
	// keeps a background tab resident, which is why this browser felt slow at
	// exactly the thing browsers are expected to be instant at. Measured in
	// `try_tabswitch`.
	//
	// Three things decide the number, in this order:
	//
	//  * `HYDRA_MAX_LIVE_VIEWS`, which exists so that development and the test
	//    suite can run *hostile* -- a cap of 2 makes every suspend-and-restore
	//    path run constantly, and those are where state gets lost. `make test`
	//    sets it. A default raised for users must not quietly stop exercising
	//    them.
	//  * a renderer crash, which lowers the ceiling for the rest of the
	//    session: a page whose process died is usually a machine short of
	//    memory, and holding four more of them is the wrong answer.
	//  * the stored setting, which is what a person chose.
	static constexpr int k_default_live_views = 8;
	static constexpr int k_crash_floor        = 2;

	// The number in force right now, which is the only one worth asking for.
	int live_view_cap() const;

	// **Zero unless memory is short**; then the live views there were when
	// it went short, less one per check that finds it still short, down to
	// the crash floor. Back to zero once it recovers (`memory_pressure`).
	int m_pressure_cap = 0;
	QTimer *m_pressure_timer = nullptr;
	void check_memory_pressure();

private:
	// Zero until a renderer dies; then the session's ceiling, never stored.
	int m_crash_cap = 0;
public:
	// The backend for routine tasks (`settings_store::routine_ai_mode`), as a
	// provider of its own owned by `owner`, with the routine local model where
	// one is named. Null, with `why`, when that choice cannot be met. Makes
	// the providers if nothing has yet.
	ai_provider *routine_ai(QObject *owner, QString *why);
	// The updater a lookup asks, made when first needed; public, as the
	// members below are, so a suite can put its own in.
	void use_ytdlp_updater(class ytdlp_updater *updater);
	// **Facebook's push, in one step** (holder, 2026-12-15: "activate
	// facebook push, I don't know where to do it"): Hydra's push service on,
	// facebook.com and messenger.com allowed notifications, and Facebook's
	// own notification settings opened in a tab -- its switch for this
	// browser is the one step left, and Facebook's (#web-push).
	void turn_on_facebook_push();

	// Show the next or previous open tab (Ctrl+PageDown / Ctrl+PageUp), the
	// browser-standard flip through the tab strip -- here the open tabs in tree
	// order, wrapping. Returns the tab activated, or null when fewer than two
	// exist. Public, like the members below, so the shortcut and a test drive it.
	node *activate_adjacent_tab(bool forward);
	void note_page_after_delete(const QList<node *> &going);
	void open_page_after_delete();

	// Show another browser's open tabs as a read-only folder. Public so a
	// test drives it: the fix here was in the CALLER -- it expanded the whole
	// tree where it meant to reveal one folder -- and a test that composed
	// `replace_mirror` with `show_node` itself would be asserting its own
	// arrangement rather than this function's.
	void show_mirror_tabs(const QString &source, const QString &label,
	                       const QList<mirrored_tab> &tabs,
	                       bool from_poll);
	// File > Import and Export, past choosing the file (bookmark_file.h). Each
	// says in the status bar what came of it.
	bool import_bookmarks(const QString &path);
	bool export_bookmarks(const QString &path);
	// Every tab to a file for another Hydra, and another's merged into a
	// folder of its own here (tab_bundle.h).
	bool export_tabs(const QString &path);
	bool import_tabs(const QString &path);
	// A line in the status bar, for `timeout_ms` (0: until replaced). For a
	// component that adds to the window (mirror.h).
	void show_message(const QString &text, int timeout_ms);

	// Add an empty tab under the selection (Ctrl+T). Public so the shortcut
	// and a test drive it: what this must NOT do -- unfold the folders
	// somebody had closed -- is only assertable by calling it, and the
	// alternative is a test that goes looking for a menu action by its label.
	void new_tab();
	// A window that remembers nothing, with `url` in it if there is one
	// (project.md #private-window).
	void open_private_window(const QUrl &url);
	void explain_private_window();
	// How many requests were stopped on the page in front, on the shield.
	void show_stopped_count();
	QString own_name() const;

	// Silence the current tab's audio, or unmute it (Ctrl+M). Public so the
	// shortcut and a test drive it; the checkmark tracks the view, not the
	// last click, so switching tabs shows that tab's answer.
	void toggle_mute();

	// Reader mode (Ctrl+Alt+R): the article alone, in readable type, in place
	// of the page, or the page back again. Public so a test drives it.
	void toggle_reader();
	void try_crawler_copy(web_view_backend *view);
	void reveal_paid_part(web_view_backend *view, const QUrl &page,
	                      const QString &selector);
	// The end of a navigation from the bar, once what was typed has become a
	// url: into the tab in front, or a new one when there is none.
	void open_typed(const QString &text, const QUrl &target, bool upgraded = false);
	// Typed addresses sent to https first (`typed_url`), per view, until the
	// load ends: a failure is retried once over http.
	QHash<web_view_backend *, QUrl> m_https_tries;
	void refresh_reader_action();

	// Save a copy of the current page to the downloads folder (Ctrl+Shift+S).
	// Public so the shortcut and a test drive it. Greyed where the backend
	// cannot save (Android), like Print.
	void save_page();

	// Close the tab whose page is showing (Ctrl+W), landing on a neighbour
	// first the way a browser does. Reopenable, so it asks nothing. Public so
	// the shortcut and a test drive it.
	void close_current_tab();

	// Reload the current page past the cache (Ctrl+Shift+R). Public so the
	// shortcut and a test drive it.
	void reload_ignoring_cache();

	tab_tree_model  *m_model = nullptr;
	tree_sort_proxy *m_proxy = nullptr;
	// **Every tab as one list** (sort mode "Every tab, recently seen";
	// `tree_flat_proxy`), shown in the tree's place while chosen. A second
	// view rather than a mode of the tree, because the tree's drag, drop,
	// folds and menus all mean something about folders, and a flat list has
	// none to mean it about.
	tree_flat_proxy       *m_flat_proxy = nullptr;
	QSortFilterProxyModel *m_flat_sort  = nullptr;
	QListView             *m_flat       = nullptr;
	class empty_state     *m_flat_empty = nullptr;
	void update_flat_empty_text();
	tab_tree_view   *m_tree  = nullptr;
	QWidget         *m_sidebar = nullptr;      // tree + search + sort
	QSplitter       *m_splitter = nullptr;
	QSplitter       *m_panes    = nullptr;   // the pages, one or two; absent on Android
	QAction         *m_drawer_action = nullptr;
	class QPropertyAnimation *m_drawer_anim = nullptr;
	bool             m_drawer_mode = false;    // narrow: sidebar is an overlay
	// The empty-content message. It has to change with the layout: in drawer
	// mode the tree it points at is not on screen.
	QLabel          *m_placeholder = nullptr;
	// What the empty page says, which depends on the layout mode and on
	// whether the drawer is covering it. One place decides, because the two
	// callers used to disagree about whether the drawer was open.
	void refresh_placeholder_text();
	// Size and place the drawer, and the grip on its edge. Called from a
	// resize, from the mode switch, and from the grip's own drag.
	void layout_drawer();
	bool             m_drawer_open = false;
	QStackedWidget  *m_stack = nullptr;

	QLineEdit       *m_address  = nullptr;
	class QCompleter         *m_completer   = nullptr;
	class QStandardItemModel *m_suggestions = nullptr;
	// Android's suggestions: a list inside the window rather than the
	// completer's popup, which is a window of its own (see
	// `refresh_suggestions`). Null on the desktop.
	class QListWidget        *m_suggest_list = nullptr;
	void show_suggest_list(bool on);
	void offer_clipboard();
	// Android: the address edited full-width, many lines (`address_editor`).
	void open_address_editor();
	void close_address_editor();
	void submit_address_editor();
	void place_address_editor();
	QString cleaned_link(const QString &text) const;
	class address_editor *m_address_editor = nullptr;
	QWidget              *m_editor_panel = nullptr;
	QTimer *m_suggest_timer = nullptr;   // Android: suggestions after a pause
	QString m_typed;                     // the field as seen, composition included
	QComboBox       *m_sort_box = nullptr;
	QToolButton     *m_keep_order = nullptr;
	QComboBox       *m_show_box = nullptr;
	QString          m_view_path;   // view.ini, beside the tree and the policy
	QLineEdit       *m_search   = nullptr;

	QStatusBar      *m_status     = nullptr;
	QLabel          *m_tab_counts = nullptr;   // permanent widget, right side

	// **Shown while anything is waiting to reach disk, and while nothing can.**
	//
	// Asked for after a session lost hours of tabs: the saves are debounced,
	// and every writer is guarded on `m_tree_path` being set, so a window
	// with no path leaves all of them a silent no-op with nothing on screen
	// to say so. A control that stays lit is the difference between "it saves
	// in a moment" and "it has not saved and will not".
	//
	// A tree that failed to load is no longer one of those cases -- it takes
	// a sidecar name instead, so it saves -- but a path refused before it was
	// ever assigned still is: a directory that does not exist, or a url
	// handed over as a tree path.
	QToolButton     *m_save_hint  = nullptr;
	void refresh_save_hint();

	// **Give a node the address it is showing, but only while it has none.**
	//
	// Reported from use: tabs came back as `about:blank` after a restart. The
	// save was faithful -- nothing in this tree ever wrote a node's url on
	// navigation, so a tab created empty (which is what a new tab is) kept an
	// empty url however far it was browsed, while one opened from a link kept
	// that link's. Deterministic, and it reads as the save being flaky.
	//
	// **Never on a locked tab, because the lock's pin lives in the same field.**
	// `set_locked` writes the pinned address to `node::url`, and a locked tab
	// stays on it, so the one field serves both.
	void track_node_url(web_view_backend *view, const QUrl &u);
	QProgressBar    *m_progress   = nullptr;   // beside it, only while loading
	find_bar        *m_find       = nullptr;   // above the status bar, hidden

	web_view_factory   *m_factory       = nullptr;   // injected, not owned
	state_store        *m_state         = nullptr;
	policy_engine      *m_policy        = nullptr;   // injected, not owned
	site_policy_dialog *m_policy_dialog = nullptr;
	// Kiosk mode (kiosk.h), or null in a build without it.
	kiosk_mode         *m_kiosk         = nullptr;
	// The AI backends (ai.h): made the first time a model is asked for, and
	// null for ever in a build without them.
	ai_providers       *m_ai            = nullptr;
	media_detector     *m_media         = nullptr;
	player_launcher    *m_players       = nullptr;
	download_manager   *m_downloads     = nullptr;
	downloads_dialog   *m_downloads_ui  = nullptr;
	torrent_download_source *m_torrents = nullptr;
	ytdlp_resolver     *m_ytdlp          = nullptr;
	class ytdlp_updater *m_ytdlp_updater = nullptr;   // desktop only
	bool                m_ytdlp_refresh_due = false;  // an update is waiting to be used
	media_lookups       m_lookups;
	QSet<QString>       m_login_offers;   // pages refused as a bot, by media_lookups::key
	QString             m_lookups_path;
	QString             m_shown_lookup;   // the page whose rows the list holds
	QUrl                m_watch_page;    // wanted in the player once its lookup ends
	QUrl                m_lookup_page;   // what the resolver is busy with
	QPointer<media_dialog> m_media_ui;   // while Find Media is open
	QString m_media_bound;   // the tab and address it is showing
	void bind_media_ui();
	mse_tap            *m_mse            = nullptr;
	// Messenger and the feed (site_apps.h), or null in a build without them.
	site_apps          *m_site_apps      = nullptr;
	bool                m_said_local_scripts = false;
	// HLS assembly, held here because it outlives the dialog that starts it.
	stream_assembly    *m_assembly       = nullptr;
	QAction            *m_capture_action = nullptr;
	QUrl                m_capture_url;      // the proxy endpoint, while capturing
	QString             m_capture_path;
	// **Which view was armed**, because the hook is that view's and the stop
	// can come from another tab. A `QPointer` because the live-view cap may
	// have destroyed it in between, and a capture that outlived its view has
	// nothing to take the hook out of.
	QPointer<web_view_backend> m_capture_view;
	QTimer             *m_capture_timer = nullptr;
	QElapsedTimer       m_capture_clock;
	qint64              m_capture_last  = 0;
	bool                m_capture_warned = false;
	capture_source     *m_capture_src   = nullptr;
	// The engine's own page downloads, adopted as jobs so they appear in the
	// downloads window and the history like every other source (architecture
	// doc sec 11.2). Header-only and parented here; see
	// `engine_download_source.h` for why it transfers nothing itself.
	engine_download_source *m_engine_src = nullptr;
	extractor_signals  *m_ex_signals    = nullptr;
	extractor_store     m_extractors;
	// **Named once, because it was spelled out twice.** The load in the
	// constructor and the save in the extractor dialog each built this path
	// from `AppDataLocation` independently, so there was nothing for a guard
	// to clear -- and two copies of a path is two things to be wrong.
	QString             m_extractors_path;
	int                 m_capture_job   = 0;
	local_proxy        *m_local_proxy   = nullptr;
	phone_link *m_phone_link = nullptr;   // calls placed by the phone
	element_picker     *m_picker        = nullptr;
	// The investigation running now, if any, and its window; and whether the
	// next pick answers its "show me where" rather than opening evolution.
	QPointer<investigation>  m_investigation;
	// Every piece of AI work, and when the background ones run (#ai-jobs);
	// the panel listing them, made on first open; the status-bar button
	// that opens it, shown while anything is queued or running.
	ai_job_queue              *m_ai_jobs = nullptr;
	QPointer<ai_jobs_dialog>   m_ai_jobs_ui;
	// The notification filter's files and its window (#notification-filter).
	std::unique_ptr<notification_store> m_notification_store;
	QPointer<notification_window>       m_notifications_ui;
	QToolButton               *m_ai_jobs_button = nullptr;
	QPointer<annoyed_dialog> m_investigation_window;
	bool                     m_pick_for_investigation = false;
	filter_signals     *m_signals       = nullptr;
	annoyance_log      *m_annoyances    = nullptr;
	QString             m_annoyances_path;
	// What each media reading decided, kept (`reading_log`), beside the
	// annoyance reports for the same reason: a record of where somebody
	// has been belongs where they can read and clear it.
	reading_log        *m_readings      = nullptr;
	QString             m_readings_path;
	// What corrections taught about channels; beside the readings.
	channel_rules      *m_channel_rules = nullptr;
	QString             m_channel_rules_path;
	QAction            *m_annoyed_action = nullptr;
	QAction            *m_annoyed_menu_action = nullptr;
	QAction            *m_confirm_action = nullptr;
	// Rule texts added by the last accepted proposal, and where. Held until
	// somebody says whether the page still works, because that is the only
	// window in which "undo" means anything specific.
	QStringList         m_unconfirmed_rules;
	QString             m_unconfirmed_host;
	filter_list        *m_filters       = nullptr;
	// **A second list, not a merge.** `request_filter::set_subscription_list`
	// says why the instances are kept apart; this is the one an upstream fetch
	// replaces, and the user's own is the one it must never touch.
	filter_list        *m_subscribed    = nullptr;
	// The subscribed lists' generic hiding, rebuilt with them and shared by
	// every view's cosmetic filter (`generic_cosmetics`).
	generic_cosmetics   m_generic;
	// Kept so the accepted rules can be handed to it once the list is loaded,
	// which happens after construction.
	request_filter     *m_filter        = nullptr;
	// **The way through each page-block warning**: a token per warning shown,
	// to the address it was shown for (`blocked_page`). Made here so a page
	// cannot forge one; used once.
	QHash<QString, QUrl> m_page_block_tokens;
	// Passwords from KeePassXC (keepass.h), or null in a build without them.
	keepass_window     *m_keepass       = nullptr;
	consent_blocker     *m_consent      = nullptr;
	antiadblock_watch   *m_antiadblock  = nullptr;
	// Sites already fixed this session, so a page that keeps checking cannot
	// put the browser in a reload loop.
	QSet<QString>        m_antiadblock_fixed;
	QString              m_site_rules_path;
	QAction            *m_media_action  = nullptr;
	QAction            *m_banners_action = nullptr;
	QAction            *m_blocking_action = nullptr;   // the Tools list that is in
	QAction            *m_back_action   = nullptr;
	QAction            *m_fwd_action    = nullptr;
	QAction            *m_reload_action = nullptr;
	QAction            *m_hard_reload_action = nullptr;
	QAction            *m_insecure_action = nullptr;
	std::unique_ptr<class site_icons> m_site_icons;
	QAction            *m_print_action  = nullptr;
	QAction            *m_inspect_action = nullptr;   // absent on Android
	QAction            *m_source_action = nullptr;
	QAction            *m_desktop_site_action = nullptr;
	QAction            *m_mute_action  = nullptr;
	QAction            *m_reader_action = nullptr;
	// Tabs showing reader mode: the page they were made from, and how many
	// loads have finished since -- the first is the reader document itself,
	// and any later one (a link, Back, a reload) means the tab has left it.
	struct reader_state {
		QUrl page;
		int  loads = 0;
	};
	QHash<web_view_backend *, reader_state> m_reader;
	// **Pages shown as a crawler is sent them** (`try_crawler_copy`): the
	// page each tab's copy stands in for, and the loads since -- the first is
	// the copy itself; any later one of the same page (Reload asks for the
	// page, `reload_page`) shows it as sent to the person and is left alone. Hosts where no client was
	// sent more are not asked again this session: a site that keeps the rest
	// on its server for everybody costs six fetches per article otherwise.
	QHash<web_view_backend *, reader_state> m_crawler_copy;
	QSet<QString> m_crawler_refused;
	// The page each tab is being asked about now: a load can finish twice
	// (Android reports it so), and the second must not fetch it all again.
	QHash<web_view_backend *, QUrl> m_crawler_pending;
	QAction            *m_save_page_action = nullptr;
	QAction            *m_close_tab_action = nullptr;
	QString             m_page_after_delete;
	bool                m_warm_tabs = true;
	QAction            *m_shield_action = nullptr;
	QIcon               m_shield_icon;               // without a badge
	bool                m_asking_pages = false;
	bool                m_ending       = false;      // by a signal: nobody is asked
	bool                m_quitting     = false;      // File > Quit, and not the window's own close
	bool                m_in_tray      = false;      // closed, and running on
	class tray         *m_tray         = nullptr;
	bool stays_running() const;
	void go_to_tray();
	int                 m_shield_count  = 0;         // what its badge says now
	QWidget            *m_shield_button = nullptr;   // where Site Controls drops from
	// **A page's fullscreen, in this window** (desktop; #page-fullscreen-in-place):
	// the window goes fullscreen with everything but the page hidden, and
	// what was hidden, the layouts' margins and the window's state come back.
	bool                m_fs_in_place = false;
	QPointer<web_view_backend> m_fs_view;
	QList<QPointer<QWidget>> m_fs_hidden;
	QList<QPair<QPointer<QLayout>, QMargins>> m_fs_margins;
	Qt::WindowStates    m_fs_state;
	void enter_page_fullscreen(web_view_backend *view);
	void leave_page_fullscreen(bool tell_page);
	QString             m_filters_path;
	QString             m_subs_index;      // filters-subscribed.json
	QString             m_subs_dir;        // filters-subscribed/, the bodies
	// **The updater owns the subscription list**, so the settings UI and the
	// fetcher cannot disagree about what somebody subscribed to. This window
	// reads it from there and never keeps a copy.
	subscription_updater *m_sub_updater = nullptr;
	// The scriptlet calls the subscribed lists asked for, accumulated by
	// `load_subscriptions` and filtered per site when a view is given them.
	// **Public because the body it schedules sits behind a modal.** The
	// settings dialog emits `subscriptions_changed` from inside a click and
	// this is what answers it, so a test can only reach the deferral through
	// a door of its own.
	void reload_subscriptions_soon();

	QList<scriptlet_call> m_scriptlets;
	scriptlets::source_cache m_scriptlet_source;
	QTimer              *m_subs_timer   = nullptr;
	QAction            *m_undo_action   = nullptr;
	QAction            *m_reopen_action = nullptr;
	// Copy Address, Duplicate, Rename, Delete: greyed with nothing selected.
	QList<QPointer<QAction>> m_selection_actions;
	QAction            *m_undo_delete_action = nullptr;
	QToolButton        *m_undo_delete_button = nullptr;
	QTimer             *m_undo_delete_timer = nullptr;
	tree_snapshot       m_undo;
	QTimer             *m_save_timer    = nullptr;
	// Whether the tree is showing now, and how wide it was when it last was.
	// The width is remembered so that showing it again gives back the pane the
	// person had sized, rather than a default that undoes their drag.
	bool                m_tree_visible  = true;
	int                 m_tree_width    = 280;
	// **The drawer's width, which used to be a formula and nothing else.**
	// In drawer mode the sidebar is an overlay rather than a splitter pane, so
	// it has no handle -- and its width was `min(82% of the window, 420)`,
	// computed on every resize. Reported from use: the right edge cannot be
	// dragged in mobile mode. Zero means "follow the formula", which is what a
	// profile that has never been dragged holds and what makes the default
	// behaviour unchanged.
	int                 m_drawer_width  = 0;
	// The grip along that edge. Parented to the sidebar and positioned with
	// it, and fourteen pixels wide.
	//
	// **Not "wide enough for a finger", which is what this said and could not
	// support.** Android asks for 48dp of tap target and fourteen is about a
	// fifth of that. It is not widened, because the grip is invisible and its
	// width is purely the area it takes AWAY from the tree: every pixel of it
	// is a pixel of row that answers a press with a drag of zero rather than
	// by selecting the tab. An edge is aimed at rather than hit, which is why
	// system drawers use a strip of this order.
	//
	// The option not taken, so it is not re-derived: straddle the edge --
	// eight pixels inside and sixteen out over the page -- which doubles the
	// target and costs the tree nothing, because the strip it takes is the
	// tap-to-close area rather than a row. It needs the grip parented to the
	// window instead of the sidebar, hidden when the drawer is closed, and a
	// tap there forwarded to the close. That is a new interaction rather than
	// a placement, so it waits for somebody to say the edge is hard to grab.
	class QWidget      *m_drawer_grip   = nullptr;
	int                 m_grip_from     = 0;   // press x, in window coordinates
	int                 m_grip_width    = 0;   // drawer width at the press
	// Whether the last debounced tree write failed, so a disk that has filled
	// says so once instead of once per keystroke.
	bool                m_tree_save_failed = false;
	bool                m_history_save_failed = false;
	// And the third store the debounced flush writes: the per-tab history
	// blobs. Same latch, same reason as the two above.
	bool                m_blob_save_failed = false;
	// Whether the status bar is showing a line a *page* put there -- the
	// startup "Ready" and the renderer-crash notice, both of which are sticky
	// and are retired when the next navigation starts. Anything else the
	// window says stays until it times out. See `on_load_progress`.
	bool                m_page_note = false;
	QTimer             *m_view_timer    = nullptr;
	QTimer             *m_blob_timer    = nullptr;
	// **Coalesces per-site settings back onto the live views.** Kicked by
	// `policy_engine::changed`, which every mutation emits from wherever it
	// was made, and single-shot at zero so a storm of them inside one event
	// loop turn -- importing a settings bundle writes hundreds -- becomes one
	// pass rather than hundreds. Without the coalescing, `apply_policy` would
	// flip `desktop_site` mid-import and reload the page for each flip.
	QTimer             *m_policy_timer  = nullptr;
	QTimer             *m_subs_reload_timer = nullptr;
	// Node ids whose history has moved since the last blob flush. Ids rather
	// than views, because a view can be suspended between the navigation and
	// the timer firing, and an id survives that -- suspending writes the blob
	// itself, so the entry is simply found to have no live view and dropped.
	QSet<QString>       m_blobs_dirty;
	QString             m_tree_path;
	// When the tree was last copied into `backup/`, as an epoch stamp rather
	// than a QDateTime so this header needs no extra include. Zero means
	// never, which makes the first flush take one.
	qint64              m_last_backup_ms = 0;
	QString             m_policy_path;

	// Answers to permission prompts, for this run only: "host\nfeature" ->
	// granted. **Not persistence -- the opposite of it.** A site set to `ask`
	// is asked once, and a page that asks again (a reload, a second call, a
	// frame that retries in a loop) is answered from here without anybody
	// seeing a second dialog. Nothing is written down, so it is gone when the
	// browser is, which is what makes the prompt's "remember" checkbox able to
	// default to unchecked without condemning anyone to answering forever.
	QHash<QString, bool> m_session_permissions;


	// **Which refusals have already been said out loud**, keyed the same way as
	// the answers above and for the same reason: a page may ask in a loop, and a
	// browser that narrates every attempt is one whose status bar nobody reads.
	// Once per site per capability per run.
	//
	// Not merged with `m_session_permissions`: that records an *answer a person
	// gave*, and reusing it would make having been told the same thing as having
	// been asked.
	QSet<QString> m_capability_said;

	QHash<QString, web_view_backend *> m_views_by_id;  // node id -> live view
	// Which tabs are part way through a load, how far, and when it began.
	// Kept for every view rather than the current one, because the question is
	// asked about a tab at the moment it becomes current. Entries leave on
	// `load_finished` and with the node, through `forget_node_state`.
	//
	// `started` is what lets `on_load_finished` tell a notice about *this*
	// load from one somebody's own action put on the bar while it was still
	// running.
	//
	// **Keyed by node id, and the first version was keyed by the view
	// pointer.** That needed a `QObject::destroyed` handler to drop the entry
	// when a view died, and that handler is a use-after-free by construction:
	// a member is destroyed before the base class, so `~QWidget` deletes the
	// child views *after* this hash is gone and the handler writes into it.
	// It segfaulted every driver that builds a real view, on the way out,
	// after every check had passed. An id is a value, needs no handler, and
	// is dropped by the same function that already forgets everything else
	// about a node.
	struct load_state { int percent = 0; qint64 started = 0; };
	QHash<QString, load_state> m_loading_views;

	// A monotonic clock for the window, and when the status bar last changed.
	// Stamped from `QStatusBar::messageChanged` rather than at each of the
	// ninety-odd `showMessage` calls: one connection catches every writer,
	// including the ones added after this was written.
	QElapsedTimer       m_clock;
	qint64              m_status_at = 0;
	QStringList                        m_lru;          // most-recent id at front
};
