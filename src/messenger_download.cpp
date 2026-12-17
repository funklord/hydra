#include "messenger_download.h"

#include "message_store.h"
#include "messenger_app.h"
#include "messenger_fetch.h"
#include "site_app.h"

#include <QTimer>

#include <algorithm>

// Readings in a row with nothing new, after which one is left alone.
static constexpr int k_dry_max = 3;

messenger_download::messenger_download(site_app_host *host, messenger_app *app, message_store *store,
                                       messenger_fetch *fetch, QObject *parent)
  : QObject(parent), m_host(host), m_app(app), m_store(store), m_fetch(fetch),
    m_settle(new QTimer(this)) {
	m_settle->setSingleShot(true);
	m_settle->setInterval(k_settle_ms);
	connect(m_settle, &QTimer::timeout, this, &messenger_download::step);
	// A look loads the page, which reads the list: once it has loaded and
	// stopped redrawing, a round begins. A list that changed says so too.
	const auto look = [this] {
		if (m_on && !m_busy && !m_look_done && m_host->current() == site_app_host::state::reading)
			m_settle->start(k_settle_ms);
	};
	connect(m_app, &messenger_app::page_started, this, look);
	connect(m_store, &message_store::threads_changed, this, [look, this](const QString &site) {
		if (site == m_app->id())
			look();
	});
	// The page let go: the next look is a new round. Not on a reload,
	// which a reading's own going back to the list is.
	connect(m_host, &site_app_host::state_changed, this, [this](site_app_host::state s) {
		if (s == site_app_host::state::stopped && !m_busy)
			new_look();
	});
	connect(m_fetch, &messenger_fetch::finished, this, &messenger_download::done);
}

void messenger_download::set_on(bool on) {
	if (on == m_on)
		return;
	m_on = on;
	new_look();
	if (!on)
		m_settle->stop();
	else if (m_host->current() == site_app_host::state::reading)
		m_settle->start(k_settle_ms);
}

bool messenger_download::has_newer(const site_thread &t, const QList<site_line> &lines, const last_read &before) {
	if (before.dry >= k_dry_max)
		return false;
	QDateTime newest;
	bool      call = false;
	for (const site_line &l : lines)
		if (l.when.valid() && (!newest.isValid() || l.when.when > newest)) {
			newest = l.when.when;
			call   = messenger_app::time_of(l).began;
		}
	// The list's "3h" moves by its rounding; a line is new past that.
	const qint64 slack = t.last.how == site_time::precision::minute ? 90 : 3600;
	if ((before.dry > 0 || call) && before.listed.isValid() && t.last.when <= before.listed.addSecs(slack))
		return false;
	return lines.isEmpty() || !newest.isValid() || t.last.when > newest.addSecs(slack);
}

messenger_download::choice messenger_download::next() const {
	const QString site = m_app->id();
	QList<site_thread> threads = m_store->threads(site);
	// Newest activity first, as the list is.
	std::stable_sort(threads.begin(), threads.end(), [](const site_thread &a, const site_thread &b) {
		return a.last.valid() && (!b.last.valid() || a.last.when > b.last.when);
	});
	// Moved since the newest line kept: a line came, read elsewhere or sent.
	for (const site_thread &t : std::as_const(threads)) {
		if (t.id.isEmpty() || !t.last.valid() || m_read_this_look.contains(t.id))
			continue;
		if (has_newer(t, m_store->lines(site, t.id), m_last_read.value(t.id)))
			return choice{ t.id, 0, QStringLiteral("newer") };
	}
	return {};
}

void messenger_download::step() {
	// Not over a reading another program asked for (`--read`).
	if (!m_on || m_busy || m_fetch->status().startsWith(QLatin1String("reading")))
		return;
	if (m_look_done || m_host->current() != site_app_host::state::reading)
		return;
	const choice c = next();
	if (c.thread.isEmpty()) {
		qInfo("messenger: background download: nothing to fetch this look");
		m_look_done = true;
		return;
	}
	QString why;
	m_busy = true;
	emit busy_changed(true);
	m_reading = c.thread;
	m_read_this_look.insert(c.thread);
	m_kept_before = int(m_store->lines(m_app->id(), c.thread).size());
	for (const site_thread &t : m_store->threads(m_app->id()))
		if (t.id == c.thread)
			m_last_read[c.thread].listed = t.last.when;
	++m_this_look;
	qInfo("messenger: background download of %s (%s), %d this look",
	      qPrintable(c.thread), qPrintable(c.why), m_this_look);
	if (!m_fetch->start(c.thread, c.older, &why, false, QStringLiteral("in the background"))) {
		qInfo("messenger: background download of %s not started: %s", qPrintable(c.thread), qPrintable(why));
		m_busy = false;
		m_look_done = true;   // the next look tries again
		m_reading.clear();
		emit busy_changed(false);
	}
}

void messenger_download::done(const QString &thread) {
	if (!m_busy || thread != m_reading)
		return;
	const int kept = int(m_store->lines(m_app->id(), thread).size());
	// Read and nothing came: left until the list says more has, and for this
	// run after a few of those.
	last_read &r = m_last_read[thread];
	r.dry = kept <= m_kept_before || m_fetch->status().startsWith(QLatin1String("failed")) ? r.dry + 1 : 0;
	if (r.dry >= k_dry_max)
		qInfo("messenger: background download: %s brought nothing %d times; left for this run", qPrintable(thread), r.dry);
	m_busy = false;
	m_reading.clear();
	emit busy_changed(false);
	if (m_on)
		m_settle->start(k_settle_ms + m_fetch->pace().delay_ms());
}
