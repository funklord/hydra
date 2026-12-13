#include "messenger_fetch.h"

#include "message_store.h"
#include "messenger_app.h"
#include "site_app.h"

#include <QJsonObject>
#include <QTimer>

messenger_fetch::messenger_fetch(site_app_host *host, messenger_app *app,
                                 message_store *store, QObject *parent)
    : QObject(parent), m_host(host), m_app(app), m_store(store),
      m_quiet(new QTimer(this)), m_ceiling(new QTimer(this)) {
	m_quiet->setSingleShot(true);
	m_ceiling->setSingleShot(true);
	m_ceiling->setInterval(k_ceiling_ms);
	connect(m_quiet, &QTimer::timeout, this, &messenger_fetch::step);
	connect(m_ceiling, &QTimer::timeout, this, [this] {
		finish(QStringLiteral("failed: no end to the reading in %1 s").arg(k_ceiling_ms / 1000));
	});
	// Each piece the page draws for this conversation puts the end off --
	// read, not only changed: a conversation already kept whole changes
	// nothing in the store and is still a conversation read.
	connect(m_app, &messenger_app::lines_read, this, [this](const QString &thread) {
		if (m_status != QLatin1String("reading") || thread != m_thread)
			return;
		m_seen_lines = true;
		m_quiet->start(k_quiet_ms);
	});
	// A page sent to a sign-in or a check reads nothing; say so at once.
	connect(m_host, &site_app_host::state_changed, this, [this](site_app_host::state s) {
		if (m_status != QLatin1String("reading"))
			return;
		if (s == site_app_host::state::needs_you)
			finish(QStringLiteral("failed: Messenger wants a sign-in or a check; open it in Hydra"));
		else if (s == site_app_host::state::failed)
			finish(QStringLiteral("failed: the page could not be loaded"));
	});
}

bool messenger_fetch::start(const QString &thread, int older, QString *why) {
	if (m_status == QLatin1String("reading")) {
		if (why)
			*why = QStringLiteral("already reading %1").arg(m_thread);
		return false;
	}
	m_thread = thread;
	m_older_left = qBound(0, older, 50);
	m_seen_lines = false;
	m_status = QStringLiteral("reading");
	m_host->start();
	m_host->retry();
	m_host->command(QStringLiteral("open"),
	                QJsonObject{ { QStringLiteral("thread"), thread },
	                             { QStringLiteral("e2ee"), m_app->encrypted(thread) } });
	m_quiet->start(k_first_ms);
	m_ceiling->start();
	return true;
}

void messenger_fetch::step() {
	if (m_status != QLatin1String("reading"))
		return;
	if (!m_seen_lines) {
		finish(QStringLiteral("failed: the conversation drew nothing in %1 s").arg(k_first_ms / 1000));
		return;
	}
	if (m_older_left > 0) {
		--m_older_left;
		m_host->command(QStringLiteral("older"));
		m_quiet->start(k_quiet_ms);
		return;
	}
	finish(QStringLiteral("done %1").arg(m_store->lines(m_app->id(), m_thread).size()));
}

void messenger_fetch::finish(const QString &status) {
	m_quiet->stop();
	m_ceiling->stop();
	m_status = status;
	// Back to the list, as the background reading leaves it: a page left in
	// a conversation goes on marking what arrives there seen.
	m_host->command(QStringLiteral("newest"));
	m_host->command(QStringLiteral("list"));
	emit finished(m_thread);
}
