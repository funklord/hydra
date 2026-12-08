#include "messenger_watch.h"
#include "message_store.h"
#include "messenger_app.h"

namespace {

// A row's "5m" is counted down from the read, so a message that came in just
// after the last read can resolve to a little before it.
constexpr int k_slack_s = 60;
// How far a re-read can move a time that has not changed: "2h" read now and
// five minutes from now is two different moments. Less than any look's gap,
// and the freshness test above is what keeps an old row out.
constexpr int k_drift_s = 90;

}  // namespace

messenger_watch::messenger_watch(site_app_host *host, messenger_app *app,
                                 message_store *store, QObject *parent)
  : QObject(parent), m_host(host), m_app(app), m_store(store) {
	connect(m_store, &message_store::threads_changed, this, [this](const QString &site) {
		if (site == m_app->id())
			note();
	});
	connect(m_host, &site_app_host::state_changed, this, [this](site_app_host::state s) {
		if (s == site_app_host::state::stopped)
			m_primed = false;
	});
	note();   // the baseline, if the page has been read already
}

void messenger_watch::note() {
	const QDateTime now = QDateTime::currentDateTime();
	// A list read from the disk, or by a page still loading, is what was
	// there before; the first read of a loaded page is the baseline.
	const bool primed = m_primed;
	if (!primed)
		m_primed = m_host->current() == site_app_host::state::reading;
	const bool tell = primed && m_notify && !(m_looking && m_looking());
	for (const site_thread &t : m_store->threads(m_app->id())) {
		if (!t.last.valid())
			continue;
		const QDateTime known = m_seen.value(t.id);
		if (tell && t.unread && m_prev_read.isValid() &&
		    t.last.when >= m_prev_read.addSecs(-k_slack_s) &&
		    (!known.isValid() || t.last.when > known.addSecs(k_drift_s)))
			emit arrived(t.id, t.title.isEmpty() ? t.id : t.title, t.snippet);
		if (!known.isValid() || t.last.when > known)
			m_seen.insert(t.id, t.last.when);
	}
	if (m_primed)
		m_prev_read = now;
}
