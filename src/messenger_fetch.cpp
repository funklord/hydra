#include "messenger_fetch.h"

#include "message_store.h"
#include "messenger_app.h"
#include "site_app.h"

#include <QJsonObject>
#include <QTimer>

messenger_fetch::messenger_fetch(site_app_host *host, messenger_app *app,
                                 message_store *store, QObject *parent)
    : QObject(parent), m_host(host), m_app(app), m_store(store),
      m_quiet(new QTimer(this)), m_ceiling(new QTimer(this)),
      m_pause(new QTimer(this)), m_wanted(new QTimer(this)) {
	m_pause->setSingleShot(true);
	connect(m_pause, &QTimer::timeout, this, &messenger_fetch::ask_older);
	// Two turns and not one long one: a Hydra too busy to answer for a
	// minute must not take its own silence for the asker's.
	m_wanted->setInterval(k_wanted_ms);
	connect(m_wanted, &QTimer::timeout, this, [this] {
		if (reading() && ++m_unasked >= 2)
			cancel(QStringLiteral("whoever asked for it has gone"));
	});
	m_quiet->setSingleShot(true);
	m_ceiling->setSingleShot(true);
	m_ceiling->setInterval(k_ceiling_ms);
	connect(m_quiet, &QTimer::timeout, this, &messenger_fetch::step);
	connect(m_ceiling, &QTimer::timeout, this, [this] {
		if (!reading() || m_pausing)
			return;
		qInfo("messenger: reading %s: the page has drawn without a rest for %d s; taken as it is",
		      qPrintable(m_thread), k_ceiling_ms / 1000);
		m_quiet->stop();
		step();
	});
	// Each piece the page draws for this conversation puts the end off --
	// read, not only changed: a conversation already kept whole changes
	// nothing in the store and is still a conversation read.
	connect(m_app, &messenger_app::lines_read, this,
	        [this](const QString &thread, const QStringList &ids) {
		if (!reading() || thread != m_thread)
			return;
		for (const QString &id : ids)
			m_seen.insert(id);
		if (!m_seen_lines) {
			qInfo("messenger: reading %s: its first lines came after %d s", qPrintable(m_thread),
			      int(m_opened.elapsed() / 1000));
			m_host->stay_awake(0);
		}
		m_seen_lines = true;
		if (!m_status.contains(QLatin1String(" until ")))
			say_reading();
		// What comes during a pause belongs to the ask before it.
		if (!m_pausing)
			m_quiet->start(k_quiet_ms);
	});
	// **Said again on every page start while reading**: opening a
	// conversation the list does not show loads its address, and the
	// reloaded capture forgets that this one's photos go at full size.
	connect(m_app, &messenger_app::page_started, this, [this](const QString &path) {
		if (!reading())
			return;
		say_modes();
		// **The open went to a page that was leaving**: the one before this,
		// on its way back to the list, and this page is told instead of
		// waited for in vain. **Once a reading, and counted**: it may as well
		// be where Facebook sent the open, a conversation that is gone, and
		// then this loads it again.
		m_page_path = path;
		QUrl here = m_host->page_url();
		here.setPath(path);
		if (m_open_live && !m_seen_lines && !m_told_again && m_pace.may_ask() && messenger_app::thread_of(here) != m_thread) {
			qInfo("messenger: reading %s: the page began anew and is not there; told again", qPrintable(m_thread));
			m_open_live = false;
			m_told_again = true;
			m_pace.asked();
			++m_asks;
			say_open();
			m_quiet->start(k_first_ms);
		}
	});
	// The page drew the conversation's opening: what remains of a reading
	// back to the start ends at its next step.
	connect(m_app, &messenger_app::opening_seen, this, [this](const QString &thread) {
		if (reading() && thread == m_thread && m_all) {
			m_reached = true;
			qInfo("messenger: reading %s: reached the conversation's start", qPrintable(m_thread));
		}
	});
	// A page sent to a sign-in or a check reads nothing; say so at once.
	connect(m_host, &site_app_host::state_changed, this, [this](site_app_host::state s) {
		if (!reading())
			return;
		if (s == site_app_host::state::needs_you)
			finish(QStringLiteral("failed: Messenger wants a sign-in or a check; open it in Hydra"));
		else if (s == site_app_host::state::failed)
			finish(QStringLiteral("failed: the page could not be loaded"));
	});
}

void messenger_fetch::say_modes() {
	const QString on = reading() ? m_thread : QString();
	QJsonObject full{ { QStringLiteral("thread"), on } };
	if (!on.isEmpty())
		full.insert(QStringLiteral("kept"), m_app->full_photos_kept(on));
	m_host->command(QStringLiteral("photos_full"), full);
	m_host->command(QStringLiteral("structure"),
	                QJsonObject{ { QStringLiteral("thread"), m_structure ? on : QString() } });
}

bool messenger_fetch::start(const QString &thread, int older, QString *why, bool structure,
                            const QString &asker, bool again) {
	if (reading()) {
		if (why)
			*why = QStringLiteral("already reading %1").arg(m_thread);
		return false;
	}
	if (!m_pace.may_ask()) {
		const QString at = m_pace.free_at().toLocalTime().toString(QStringLiteral("HH:mm"));
		qInfo("messenger: reading %s %s not started: Facebook was asked %d times in the last hour; from %s",
		      qPrintable(thread), qPrintable(asker), m_pace.in_the_hour(), qPrintable(at));
		if (why)
			*why = QStringLiteral("Facebook has been asked %1 times in the last hour, which is the "
			                      "limit; from %2").arg(m_pace.in_the_hour()).arg(at);
		return false;
	}
	m_thread = thread;
	m_structure = structure;
	m_again = again;
	m_asks = 0;
	m_pausing = false;
	m_unasked = 0;
	m_all = older == k_all;
	m_older_left = m_all ? 0 : qBound(0, older, 50);
	m_dry = 0;
	m_seen.clear();
	m_seen_before = 0;
	m_seen_lines = false;
	m_asked_again = false;
	m_told_again = false;
	m_reached = false;
	m_status = QStringLiteral("reading 0 shown 0 asks 0");
	qInfo("messenger: reading %s %s, %s older%s%s (%s)", qPrintable(thread), qPrintable(asker),
	      qPrintable(m_all ? QStringLiteral("all") : QString::number(m_older_left)),
	      structure ? ", shape recorded" : "", again ? ", kept lines read again" : "", qPrintable(m_app->kept_summary(thread)));
	m_host->start();
	m_host->retry();
	// Its photos at full size, to disk, while it is read, and its shape
	// when asked (#site-app-export).
	say_modes();
	ask_open();
	m_quiet->start(k_first_ms);
	m_ceiling->start();
	return true;
}

void messenger_fetch::still_wanted() {
	m_unasked = 0;
	if (reading() && !m_wanted->isActive())
		m_wanted->start();
}

void messenger_fetch::say_reading(const QString &more) {
	m_status = QStringLiteral("reading %1 shown %2 asks %3").arg(kept()).arg(m_seen.size()).arg(m_asks) + more;
}

void messenger_fetch::ask_open() {
	m_pace.asked();
	++m_asks;
	m_opened.start();
	// **Drawing until its first lines come**: a command wakes the page for
	// five seconds, and asleep it draws no list, however long it is waited
	// for (site_app_host::stay_awake).
	m_host->stay_awake(k_patience_ms + k_first_ms);
	m_open_live = m_host->current() == site_app_host::state::reading;
	say_open();
}

void messenger_fetch::say_open() {
	m_host->command(QStringLiteral("open"),
	                QJsonObject{ { QStringLiteral("thread"), m_thread },
	                             { QStringLiteral("e2ee"), m_app->encrypted(m_thread) } });
}

int messenger_fetch::kept() const {
	return int(m_store->lines(m_app->id(), m_thread).size());
}

void messenger_fetch::step() {
	if (!reading())
		return;
	// **Asked once more before giving up** (2026-12-14): a reading started
	// just after another had sent the page back to its list lost its open
	// while the list was still coming, under a loaded machine -- one run of
	// try_site_app in three at load 25. The page's own navigation, not the
	// conversation, had not answered.
	// **Not while it is on its way**: a page already at the conversation's
	// address is loading it, and a second open would begin that again.
	if (!m_seen_lines) {
		// Where the last page that began said it was; the view's own address
		// lags a navigation.
		QUrl at = m_host->page_url();
		if (!m_page_path.isEmpty())
			at.setPath(m_page_path);
		const bool there = messenger_app::thread_of(at) == m_thread;
		m_host->command(QStringLiteral("shows"));
		if (there && m_opened.elapsed() < k_patience_ms) {
			qInfo("messenger: reading %s: nothing drawn after %d s, and the page is there; waiting",
			      qPrintable(m_thread), int(m_opened.elapsed() / 1000));
			m_quiet->start(k_first_ms);
			m_ceiling->start();
			return;
		}
		if (!there && !m_asked_again && !m_told_again && m_pace.may_ask()) {
			qInfo("messenger: reading %s: the page never went there (it is at %s); asked again",
			      qPrintable(m_thread), qPrintable(at.path()));
			m_asked_again = true;
			ask_open();
			m_quiet->start(k_first_ms);
			return;
		}
		finish(there ? QStringLiteral("failed: the conversation drew nothing in %1 s").arg(m_opened.elapsed() / 1000)
		             : QStringLiteral("failed: the page would not go to the conversation, asked %1 times").arg(m_asks));
		return;
	}
	// Joined to what was kept before, which runs to the start.
	if (!m_again && (m_all || m_older_left > 0) && m_store->whole_before(m_app->id(), m_thread, m_seen)) {
		qInfo("messenger: reading %s: %d lines shown join what is kept, whole to the start; no more asked for",
		      qPrintable(m_thread), int(m_seen.size()));
		finish(QStringLiteral("done %1 start").arg(kept()));
		return;
	}
	if (m_all) {
		// The ask before this one: did it show anything not yet seen?
		const int seen = int(m_seen.size());
		// **The page's own word first** (holder, 2026-12-14): its opening
		// card drawn above the first message is the start, certain; six
		// asks with nothing new is the fallback, a judgement, and the
		// status and the store say which ended it.
		if (m_reached) {
			finish(QStringLiteral("done %1 start").arg(kept()));
			return;
		}
		m_dry = seen > m_seen_before ? 0 : m_dry + 1;
		qInfo("messenger: reading %s: %d lines shown so far, %d new in the last ask, %d dry of %d",
		      qPrintable(m_thread), seen, seen - m_seen_before, m_dry, k_dry_steps);
		m_seen_before = seen;
		if (m_dry >= k_dry_steps) {
			m_store->mark_start(m_app->id(), m_thread, QStringLiteral("dry"));
			qInfo("messenger: reading %s: stopped, nothing new in %d asks; taken as the start",
			      qPrintable(m_thread), k_dry_steps);
			finish(QStringLiteral("done %1 start").arg(kept()));
			return;
		}
	} else if (m_older_left > 0) {
		--m_older_left;
	} else {
		finish(QStringLiteral("done %1").arg(kept()));
		return;
	}
	if (m_asks >= m_pace.per_reading) {
		qInfo("messenger: reading %s: stopped at the limit of %d asks in one reading",
		      qPrintable(m_thread), m_pace.per_reading);
		finish(QStringLiteral("done %1 limit").arg(kept()));
		return;
	}
	m_pausing = true;
	m_ceiling->stop();
	m_pause->start(m_pace.delay_ms());
}

void messenger_fetch::ask_older() {
	if (!reading())
		return;
	const QDateTime free = m_pace.free_at();
	if (free.isValid()) {
		const QString at = free.toLocalTime().toString(QStringLiteral("HH:mm"));
		qInfo("messenger: reading %s: Facebook was asked %d times in the last hour; waiting until %s",
		      qPrintable(m_thread), m_pace.in_the_hour(), qPrintable(at));
		say_reading(QStringLiteral(" until ") + at);
		m_pause->start(int(qMax<qint64>(1000, QDateTime::currentDateTimeUtc().msecsTo(free))) + m_pace.delay_ms());
		return;
	}
	m_pausing = false;
	m_pace.asked();
	++m_asks;
	say_reading();
	m_host->command(QStringLiteral("older"));
	m_quiet->start(k_quiet_ms);
	m_ceiling->start();
}

void messenger_fetch::cancel(const QString &why) {
	if (reading())
		finish(QStringLiteral("failed: ") + why);
}

void messenger_fetch::finish(const QString &status) {
	m_quiet->stop();
	m_ceiling->stop();
	m_pause->stop();
	m_wanted->stop();
	m_pausing = false;
	m_status = status;
	m_host->stay_awake(0);
	qInfo("messenger: reading %s ended: %s, %d asks (%s)", qPrintable(m_thread), qPrintable(status), m_asks,
	      qPrintable(m_app->kept_summary(m_thread)));
	say_modes();   // both off: no longer reading
	// Back to the list, as the background reading leaves it: a page left in
	// a conversation goes on marking what arrives there seen.
	m_host->command(QStringLiteral("newest"));
	m_host->command(QStringLiteral("list"));
	emit finished(m_thread);
}
