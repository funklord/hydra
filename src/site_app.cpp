#include "site_app.h"

#include "web_view_backend.h"
#include "web_view_factory.h"

#include <QJsonDocument>
#include <QJsonParseError>
#include <QTimer>
#include <QWidget>

#include <utility>

void site_app_bridge::post(const QString &json) {
	if (json.size() > m_limit) {
		++m_dropped;
		return;
	}
	QJsonParseError err;
	const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8(), &err);
	if (err.error != QJsonParseError::NoError || !doc.isObject() ||
	    !doc.object().value(QStringLiteral("kind")).isString()) {
		++m_dropped;
		return;
	}
	emit record(doc.object());
}

site_app_host::site_app_host(web_view_factory *factory, site_app *app, QObject *parent)
  : QObject(parent), m_factory(factory), m_app(app),
    m_bridge(new site_app_bridge(this)) {
	m_bridge->set_limit(app->record_max());
	connect(m_bridge, &site_app_bridge::record, this, [this](const QJsonObject &r) {
		// A record from a page that has left the site is not this site's.
		if (!m_view || !m_app->owns(m_view->url()))
			return;
		// **The page says it is a sign-in**, at an address the site owns --
		// the feed's, signed out. The same as being sent to /login.
		if (r.value(QStringLiteral("kind")).toString() == QLatin1String("signed_out")) {
			set_state(state::needs_you);
			return;
		}
		m_app->take(r, QDateTime::currentDateTime());
	});
}

site_app_host::~site_app_host() { stop(); }

QUrl site_app_host::page_url() const { return m_view ? m_view->url() : QUrl(); }

void site_app_host::set_state(state s) {
	if (s == m_state)
		return;
	m_state = s;
	emit state_changed(s);
}

void site_app_host::start() {
	if (m_view)
		return;
	// **A widget that is never shown holds the view.** The engine needs a
	// widget to own its page; this one has no parent window and is never
	// shown, so nothing is laid out on screen or composited for anybody.
	m_holder = new QWidget;
	m_holder->setAttribute(Qt::WA_DontShowOnScreen);
	// The size the page lays out at: tall, so a virtualised list renders a
	// long stretch at once and fewer scrolls are needed to read it.
	// 1400 wide, a desktop width: the width the live run read the real
	// Messenger at (try_site_live, 2026-12-03). 900 was tried first and read
	// no lines -- but because no conversation was open, not because of the
	// width, which was never tried narrower with one open.
	m_holder->resize(1400, 2400);
	m_view = m_factory->create_view(m_holder);
	m_view->widget()->resize(m_holder->size());
	m_view->set_resource_diet(m_app->diet());
	m_view->set_background_active(true);
	m_view->set_script_bridge(m_bridge, QString::fromLatin1(site_app_bridge::bridge_name()));
	m_view->inject_script(QStringLiteral("site-app-") + m_app->id(), m_app->capture_source());
	const QString hook = m_app->page_hook_source();
	if (!hook.isEmpty())
		m_view->inject_main_world_script(QStringLiteral("site-app-hook-") + m_app->id(), hook);
	m_idle = new QTimer(m_holder);
	m_idle->setSingleShot(true);
	m_idle->setInterval(k_idle_ms);
	connect(m_idle, &QTimer::timeout, this, &site_app_host::sleep);
	m_discard = new QTimer(m_holder);
	m_discard->setSingleShot(true);
	connect(m_discard, &QTimer::timeout, this, &site_app_host::discard);
	m_check = new QTimer(m_holder);
	m_check->setSingleShot(true);
	connect(m_check, &QTimer::timeout, this, &site_app_host::look);

	connect(m_view, &web_view_backend::url_changed, this, [this](const QUrl &u) {
		if (!u.isEmpty() && !m_app->owns(u))
			set_state(state::needs_you);
	});
	connect(m_view, &web_view_backend::load_finished, this, [this](bool ok) {
		if (!m_view)
			return;
		if (!m_app->owns(m_view->url()))
			set_state(state::needs_you);
		else if (ok) {
			set_state(state::reading);
			const auto pending = std::exchange(m_pending, {});
			for (const auto &c : pending)
				command(c.first, c.second);
		}
		else if (m_state == state::loading)
			set_state(state::failed);
	});
	// **A dead renderer is restarted once**: an unattended page has nobody to
	// press reload, and the kiosk's watchdog is the same answer to the same
	// problem. A second death in a row is reported rather than looped.
	connect(m_view, &web_view_backend::render_process_gone, this, [this] {
		// A discard ends the renderer too, and the engine says so in the
		// same words; that one was asked for, and the page comes back when
		// it is next needed.
		if (m_discarded)
			return;
		if (++m_restarts > 1) {
			set_state(state::failed);
			return;
		}
		set_state(state::loading);
		m_view->load(m_app->start_url());
	});
	connect(m_view, &web_view_backend::load_finished, this, [this](bool ok) {
		if (ok)
			m_restarts = 0;
	});

	set_state(state::loading);
	wake();
	m_view->load(m_app->start_url());
}

// **Shown, and still never on screen.** A page in a widget that was never
// shown gets no frames -- measured: one animation frame in a second, with the
// page marked visible -- and scroll events, IntersectionObserver and
// requestAnimationFrame all ride frames, so a virtualised list scrolled to its
// top never loaded anything older. WA_DontShowOnScreen keeps the window off
// the screen and off the taskbar while Qt counts it as shown.
void site_app_host::wake() {
	if (!m_holder || !m_view)
		return;
	m_discard->stop();
	m_check->stop();
	// Coming back from a discard is a load like the first: the engine
	// loads the address again when the page is made active below.
	if (m_discarded) {
		m_discarded = false;
		set_state(state::loading);
	}
	m_view->set_background_active(true);
	m_holder->show();
	m_idle->start(k_idle_ms);
}

void site_app_host::stay_awake(int ms) {
	m_awake_until.setRemainingTime(qBound(0, ms, 600000));
	wake();
}

void site_app_host::sleep() {
	// Not while the first load is still going: a page that has not finished
	// loading may be waiting on a frame to go on.
	if (!m_holder || !m_view || m_state == state::loading) {
		if (m_idle)
			m_idle->start(k_idle_ms);
		return;
	}
	if (!m_awake_until.hasExpired()) {
		m_idle->start(int(qBound<qint64>(qint64(1), m_awake_until.remainingTime(), qint64(600000))));
		return;
	}
	m_holder->hide();
	m_view->set_background_active(false);
	if (discard_delay() > 0)
		m_discard->start(discard_delay());
}

// A look is short; away, the plan's delay; otherwise the app's own.
int site_app_host::discard_delay() const {
	if (m_checking)
		return m_away.look_for_ms;
	if (m_away.away())
		return m_away.discard_after_ms;
	return m_app->discard_after_ms();
}

void site_app_host::discard() {
	if (!m_view || awake() || m_state != state::reading)
		return;
	m_discarded = true;
	m_checking = false;
	m_view->set_discarded(true);
	if (m_away.away() && m_away.check_every_ms > 0)
		m_check->start(m_away.check_every_ms);
}

void site_app_host::look() {
	if (!m_view || !m_discarded)
		return;
	m_checking = true;
	wake();
}

void site_app_host::set_away(const away_plan &plan) {
	m_away = plan;
	if (!m_view)
		return;
	if (!plan.away()) {
		m_checking = false;
		m_check->stop();
		if (m_discarded) {
			wake();
			return;
		}
	}
	// Asleep already: the new delay starts now; awake, sleep() starts it.
	if (!awake() && !m_discarded) {
		if (discard_delay() > 0)
			m_discard->start(discard_delay());
		else
			m_discard->stop();
	}
}

bool site_app_host::awake() const { return m_holder && m_holder->isVisible(); }

void site_app_host::retry() {
	if (!m_view || (m_state != state::needs_you && m_state != state::failed))
		return;
	m_restarts = 0;
	set_state(state::loading);
	wake();
	m_view->load(m_app->start_url());
}

void site_app_host::stop() {
	if (m_view)
		m_view->set_script_bridge(nullptr, QString::fromLatin1(site_app_bridge::bridge_name()));
	m_view = nullptr;
	m_idle = nullptr;  // children of the holder
	m_discard = nullptr;
	m_check = nullptr;
	m_pending.clear();
	m_discarded = false;
	m_checking = false;
	m_away = {};
	delete m_holder;   // the view and its page go with it
	set_state(state::stopped);
}

void site_app_host::command(const QString &name, const QJsonObject &args) {
	if (!m_view)
		return;
	wake();
	if (m_state == state::loading) {
		if (m_pending.size() < k_pending_max)
			m_pending.append({ name, args });
		return;
	}
	if (!m_app->owns(m_view->url()))
		return;
	QJsonObject call{ { QStringLiteral("name"), name }, { QStringLiteral("args"), args } };
	const QString json = QString::fromUtf8(QJsonDocument(call).toJson(QJsonDocument::Compact));
	m_view->run_probe(QStringLiteral("window.__hydraSiteApp ? window.__hydraSiteApp.command(%1) : 'absent'")
	                    .arg(json),
	                  [](const QString &) {});
}
