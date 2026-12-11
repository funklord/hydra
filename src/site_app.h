#pragma once

#include <QDateTime>
#include <QDeadlineTimer>
#include <QJsonObject>
#include <QList>
#include <QPair>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QUrl>

class message_store;
class web_view_backend;
class web_view_factory;
class QWidget;

// A noisy site re-presented natively (project.md, *Site apps*).
//
// **One general mechanism, one subclass per site** (holder, 2026-12-02). A
// site app says where its site lives, what its hidden page may skip loading,
// and how to read the page: a capture script that runs in the page's isolated
// world and posts records, and the C++ that turns a record into the store's
// lines and threads. Everything a person sees is drawn from the store by a
// native view; the page itself is never shown.
//
// Records arrive as JSON from a page and are claims: a subclass validates
// every field it reads, and the store caps what it keeps.
class site_app : public QObject {
	Q_OBJECT
public:
	explicit site_app(message_store *store, QObject *parent = nullptr)
	  : QObject(parent), m_store(store) {}

	// Short and stable: the store's key for this site, a script name.
	virtual QString id() const = 0;
	virtual QString title() const = 0;
	// Where the hidden page starts.
	virtual QUrl start_url() const = 0;
	// Whether an address is still this site; anything else is a page that
	// wants a person -- a login, a checkpoint -- and is not read.
	virtual bool owns(const QUrl &url) const = 0;
	// The isolated-world script that reads the page and posts records
	// through `site_app_bridge::bridge_name()`.
	virtual QString capture_source() const = 0;
	// What the hidden page need not load (web_view_backend::diet_kind).
	virtual int diet() const { return 0; }
	// **A script for the page's own world, or nothing.** Most sites are read
	// from the DOM, by the isolated capture script alone. A site whose page
	// is drawn from data it fetches -- the feed -- is read better from that
	// data, which only the page's world can see; the hook there holds and
	// grants nothing, and hands what it sees to the capture script as DOM
	// events (web_view_backend::inject_main_world_script, the escalation it
	// documents). The page can see and forge those events, which costs
	// nothing: a record is a claim either way.
	virtual QString page_hook_source() const { return {}; }
	// The longest record the bridge takes from this site, in characters.
	// A feed response is several megabytes of JSON; a Messenger screenful
	// is a few kilobytes.
	virtual int record_max() const { return 1 << 20; }
	// **How long the hidden page may sit idle before it is thrown away**, in
	// milliseconds; 0 keeps it for as long as the app runs. A discarded page
	// holds no renderer -- 1.4 GB for the feed, measured -- and is loaded
	// again by the next command. Only for a site where nothing arrives by
	// itself: Messenger keeps its page, since a message arriving is read by
	// the live page and would be missed by a discarded one.
	virtual int discard_after_ms() const { return 0; }
	// One record from the page, read at `read_at`.
	virtual void take(const QJsonObject &record, const QDateTime &read_at) = 0;

	message_store *store() const { return m_store; }

private:
	message_store *m_store;
};

// The one object the capture script can reach.
class site_app_bridge : public QObject {
	Q_OBJECT
public:
	explicit site_app_bridge(QObject *parent = nullptr) : QObject(parent) {}
	static const char *bridge_name() { return "hydraSiteApp"; }
	static constexpr int k_record_max = 1 << 20;   // the default, in characters

	// A record as JSON text. Anything not a JSON object with a string `kind`,
	// or longer than the limit, is dropped and counted.
	Q_INVOKABLE void post(const QString &json);
	int dropped() const { return m_dropped; }
	void set_limit(int chars) { m_limit = chars; }

signals:
	void record(const QJsonObject &record);

private:
	int m_dropped = 0;
	int m_limit = k_record_max;
};

// Keeps a site app's hidden page and feeds it to the app.
class site_app_host : public QObject {
	Q_OBJECT
public:
	enum class state {
		stopped,
		loading,     // the page is on its way
		reading,     // on the site, the capture script running
		needs_you,   // the page left the site: a login, a checkpoint
		failed,      // the renderer died twice in a row, or nothing loads
	};

	site_app_host(web_view_factory *factory, site_app *app, QObject *parent = nullptr);
	~site_app_host() override;

	void start();
	void stop();
	// **Back to the site after the person answered it in a tab.** Once the
	// page was sent to a sign-in or a check it stays there, so the window
	// calls this when it is brought back, and when it is opened: from
	// needs_you or failed only, a fresh load of the start address. Anything
	// else is left as it is. Opened, because a page kept running in the
	// background outlives its window, and "close this window and open it
	// again" found it still failed.
	void retry();
	state current() const { return m_state; }
	QUrl  page_url() const;
	site_app *app() const { return m_app; }

	// Ask the capture script to do something: open a conversation, load
	// older lines. `args` is handed over as JSON; the script ignores what it
	// does not know. Nothing happens while the page is not on the site.
	void command(const QString &name, const QJsonObject &args = {});
	// **Kept drawing for `ms` from now**, for a command whose work comes
	// after a page load: an act on a story's own page (#site-app-feed-act).
	// Measured 2026-12-05: Facebook draws a story's Like only on a page that
	// is drawing frames, and the five seconds a command wakes the page for
	// ran out while the story's page was still loading, so the first live
	// like found no button. Asleep again at the next idle after that.
	void stay_awake(int ms);

	// For a suite: the view, to inspect what it loaded.
	web_view_backend *view() const { return m_view; }
	// Whether the page is drawing frames right now (see wake()).
	bool awake() const;
	static constexpr int k_idle_ms = 5000;

	// **While nobody is looking, the page may go and be looked at now and
	// then** (project.md, #site-app-away). Away, an asleep page is thrown
	// away after `discard_after_ms` -- in place of the app's own delay --
	// and every `check_every_ms` it is loaded again, read, and thrown away
	// `look_for_ms` after it falls asleep. So what arrives meanwhile shows
	// up at the next look, late by at most `check_every_ms`, and the page
	// costs nothing between looks. An empty plan is a person back: the
	// looks stop, and a page thrown away is loaded again at once.
	struct away_plan {
		int discard_after_ms = 0;
		int check_every_ms   = 0;
		int look_for_ms      = 0;
		bool away() const { return discard_after_ms > 0; }
	};
	void set_away(const away_plan &plan);
	bool checking() const { return m_checking; }

signals:
	void state_changed(site_app_host::state s);

private:
	void set_state(state s);
	// **Frames only while working.** A shown page draws, and drawing a
	// Facebook-sized page all the time is the cost the holder asked to be
	// rid of; a hidden one gets no frames, and scrolling -- which a
	// virtualised list loads on -- rides frames. So the page is shown (off
	// screen) while it loads or does what it was asked, and hidden again
	// after k_idle_ms. Asleep it still runs its script, its network and the
	// capture script's observer: a message arriving is still read.
	void wake();
	void sleep();
	void discard();
	void look();
	int discard_delay() const;
	class QTimer *m_idle = nullptr;
	QDeadlineTimer m_awake_until;   // stay_awake()
	class QTimer *m_discard = nullptr;
	class QTimer *m_check = nullptr;
	away_plan m_away;
	bool m_checking = false;    // loaded by look(), not by a person
	bool m_discarded = false;   // by discard(), not by a crash
	// Commands asked for while the page loads -- its first load, or coming
	// back from a discard -- run once it has; a bound keeps a stuck load
	// from collecting them.
	QList<QPair<QString, QJsonObject>> m_pending;
	static constexpr int k_pending_max = 8;

	web_view_factory *m_factory;
	site_app         *m_app;
	site_app_bridge  *m_bridge;
	QPointer<QWidget> m_holder;     // the view's parent, kept off screen
	web_view_backend *m_view = nullptr;
	state m_state = state::stopped;
	int   m_restarts = 0;
};
