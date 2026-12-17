#pragma once

#include <QElapsedTimer>

#include "web_view_backend.h"
#include "webauth_dialog.h"

// **Included rather than forward-declared, and only for `QPointer`.** A
// `QPointer<T>` has to see that T derives from QObject at the point the member
// is declared, so an incomplete type does not compile. It is worth the include:
// the passkey conversation is the one request here that outlives the signal
// carrying it, so the engine is free to destroy the request object while a
// window is still on screen, and a raw pointer to it is a use-after-free
// waiting for a timeout to happen.
#include <QWebEngineWebAuthUxRequest>

#include <QPointer>

#include <memory>

class QPrinter;
class QWebEngineView;
class QWebEnginePage;
class QWebEngineProfile;
class QWebChannel;
// The page subclass, defined in the .cpp: the only reason it exists is to
// override acceptNavigationRequest, which is a virtual and not a signal.
class navigating_page;

// The desktop web_view_backend: a QWebEngineView plus its page, wrapped so the
// shell never names either (architecture doc sec 19.2). Everything
// Qt-WebEngine-specific about rendering a page lives behind this class.
class qtwebengine_view : public web_view_backend {
	Q_OBJECT
public:
	explicit qtwebengine_view(QWebEngineProfile *profile, QWidget *parent = nullptr);
	// Out of line because `m_printer` holds a forward-declared type, and
	// because a view that dies mid-print has something to say -- see the
	// definition.
	~qtwebengine_view() override;

	QWidget *widget() override;
	QUrl url() const override;
	void load(const QUrl &url) override;
	void back() override;
	void forward() override;
	void reload() override;
	void reload_bypass_cache() override;
	void stop() override;
	void exit_fullscreen() override;
	void print() override;
	bool can_print() const override;
	bool in_use() const override;
	bool is_audible() const override;
	void recheck_use(std::function<void()> free) override;
	bool may_close() override;
	void inspect() override;
	bool can_inspect() const override { return true; }
	void set_muted(bool muted) override;
	bool is_muted() const override;
	bool can_mute() const override;
	void save_page() override;
	bool can_save_page() const override;
	void show_html(const QString &html, const QUrl &base) override;
	bool can_show_html() const override { return m_view != nullptr; }
	void apply_settings(const view_settings &s) override;
	view_settings applied_settings() const override { return m_applied; }
	void apply_script_setting();
	void set_permission_decider(permission_decider fn) override;
	void set_capture_chooser(capture_chooser fn) override;

protected:
	// The view being hidden or shown, for where the page thinks the pointer
	// is; see the definition.
	bool eventFilter(QObject *watched, QEvent *event) override;

private:
	// Drop any script already inserted under `name`; see the definition.
	void forget_script(const QString &name);
	// Rebuilt before every main-frame navigation, because the shield's answer is
	// per site and a script inserted once would carry the first page's answer
	// everywhere after it.
	void refresh_permissions_shim(const QUrl &origin);

public:
	void set_authenticator(authenticator fn) override;
	void set_navigation_decider(navigation_decider fn) override;
	void set_proxy_authenticator(proxy_authenticator fn) override;
	void set_certificate_chooser(certificate_chooser fn) override;
	void set_zoom_factor(double factor) override;
	double zoom_factor() const override;
	void inject_script(const QString &name, const QString &source,
	                    bool subframes = false) override;
	void inject_main_world_script(const QString &name, const QString &source) override;
	QString page_title() const override;
	void find_text(const QString &text, bool forward, bool fresh,
	                bool case_sensitive) override;
	bool can_go_back() const override;
	bool can_go_forward() const override;
	void set_script_bridge(QObject *object, const QString &name) override;
	void remove_script(const QString &name) override;
	void set_resource_diet(int kinds) override;
	int  resource_diet() const override;
	void set_background_active(bool on) override;
	void set_discarded(bool on) override;
	bool discarded() const override;
	void run_probe(const QString &source,
	               std::function<void(const QString &)> done) override;
	void run_page_probe(const QString &source,
	                    std::function<void(const QString &)> done) override;
	void run_probe_in_frames(const QString &source,
	                         std::function<void(const QList<frame_answer> &)> done) override;
	QByteArray save_state() const override;
	bool       restore_state(const QByteArray &blob) override;

private:
	// The passkey conversation, driven from `webAuthUxRequested`. Both are
	// QPointers because neither object is this class's to own: the dialog
	// belongs to the view widget and the request belongs to the engine, and
	// either can go away while the other is still being talked to.
	void show_webauth_state(QWebEngineWebAuthUxRequest::WebAuthUxState state);
	// Take the window down without answering. Used when the engine says the
	// request is over, which is the one case where closing must *not* be
	// reported back as a cancellation.
	void drop_webauth_dialog();

	authenticator m_authenticator;
	proxy_authenticator m_proxy_authenticator;
	certificate_chooser m_certificate_chooser;
	QWebEngineView *m_view = nullptr;
	QPointer<QWebEngineView> m_inspector;
	QElapsedTimer            m_heard;               // since sound last came from it
	bool                     m_sounding = false;    // as last told
	bool                     m_touched = false;     // by a person, since the page came
	bool                     m_typed   = false;     // text, into it
	std::function<void(bool)> m_close_answer;       // set while `may_close` waits
	bool                     m_capturing = false;   // let use the camera, the microphone or the screen
	QElapsedTimer m_handed_out;   // a link just given to another app
	bool          m_load_stopped = false;   // the last load stopped, not failed
	QWebEnginePage *m_page = nullptr;
	view_settings   m_settings;
	bool            m_noise_installed = false;   // the fingerprint noise script
	// This view's resource diet (web_view_backend::set_resource_diet), a
	// page-level interceptor so no other view is affected. Created on first
	// use; owned by this object.
	class diet_interceptor *m_diet = nullptr;
	bool            m_local_document = false;   // see local_document_runs_no_scripts
	// A surface was picked and the engine's permission question has not come yet.
	// Shared because the picker's answer may outlive this object.
	std::shared_ptr<bool> m_surface_chosen = std::make_shared<bool>(false);
	// The same object as m_page, typed so the decider can be handed over
	// without a downcast. Owned by the view, like m_page.
	navigating_page *m_nav_page = nullptr;
	// True once the page is being destroyed, shared with every pending script
	// callback: "a destroyed view never calls back" is run_probe's contract.
	std::shared_ptr<bool> m_page_gone = std::make_shared<bool>(false);
	permission_decider m_decider;
	capture_chooser    m_capture_chooser;
	QWebChannel *m_channel = nullptr;
	bool m_channel_api_injected = false;
	// A print is on the way to a printer. `printRequested` is a page calling
	// window.print(), which a page may do in a loop, and Qt warns and drops a
	// second QWebEngineView::print() while the first is unfinished.
	bool m_printing = false;
	// Which kind of load is under way, for back(): a page newly asked for,
	// or a step through history (or a reload) this view was asked to take.
	bool m_new_page_loading = false;
	bool m_history_step_asked = false;
	// **Owned here rather than by the lambda that waits for the printer.**
	// `printFinished` deletes it on the ordinary path, and that path does not
	// run when this object dies first -- the connection is made with `this` as
	// context, so it is disconnected rather than delivered. A view can die
	// mid-print: the live-view cap suspends the least recently used tab, and
	// the tab that is printing stops being current the moment somebody
	// switches away from it. `QPrinter` is not a QObject and cannot be
	// parented, so ownership is the only thing that closes it.
	std::unique_ptr<QPrinter> m_printer;
	QPointer<webauth_dialog> m_webauth_dialog;
	QPointer<QWebEngineWebAuthUxRequest> m_webauth_request;
	// A modal question is already on screen. The two requests that ask one --
	// registering a protocol handler, and file system access -- are both things
	// a page can ask for in a loop, and each question runs a nested event loop
	// the page keeps running underneath. Without this, a page that asks twice
	// stacks two modal boxes, and one that asks in a loop stacks as many as it
	// likes over a window nobody can reach. Same guard, same reason, as
	// `m_printing` above.
	bool m_prompting = false;
	view_settings m_applied;
};
