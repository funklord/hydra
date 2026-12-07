#include "messenger_watch.h"
#include "message_store.h"
#include "messenger_app.h"

#include <utility>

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
	QHash<QString, QString> now;
	QHash<QString, QString> names;
	for (const site_thread &t : m_store->threads(m_app->id()))
		if (t.unread) {
			now.insert(t.id, t.snippet);
			names.insert(t.id, t.title.isEmpty() ? t.id : t.title);
		}
	const bool primed = m_primed;
	const QHash<QString, QString> before = std::exchange(m_unread, now);
	// A list read from the disk, or by a page still loading, is what was
	// there before; the first read of a loaded page is the baseline.
	if (!primed) {
		m_primed = m_host->current() == site_app_host::state::reading;
		return;
	}
	if (!m_notify || (m_looking && m_looking()))
		return;
	for (auto it = now.cbegin(); it != now.cend(); ++it) {
		const auto was = before.constFind(it.key());
		if (was == before.cend() || was.value() != it.value())
			emit arrived(it.key(), names.value(it.key()));
	}
}
