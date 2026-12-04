// The feed site app on the real Facebook, read-only, on a COPY of a
// logged-in profile: does what the window would show arrive, are the ads
// left out, and does one page survive moving between the feed's addresses
// (project.md, *Site apps*, #site-app-feed-live). The holder lent their
// profile read-only for the feed on 2026-12-03.
//
//   HYDRA_LIVE_OK=1 ./try_feed_app_live
//
// **What it does to the account: loads the feed's own addresses and
// scrolls them** -- what feed_app does and nothing else. No like, no click,
// no post; nothing typed.
//
// **What it prints: counts.** No name, no text, no id, no address beyond the
// feed's own. The store is in memory and never written.
//
// Refuses without HYDRA_LIVE_OK=1, and needs the profile copy at
//   ~/.qttest/share/try_feed_app_live/QtWebEngine/hydra
#include "feed_app.h"
#include "message_store.h"
#include "policy_engine.h"
#include "qtwebengine_factory.h"
#include "request_filter.h"
#include "site_app.h"
#include "web_view_backend.h"

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QSet>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTimer>
#include <algorithm>
#include <cstdio>
#include <functional>
#include <unistd.h>

static void spin(int ms) {
	QEventLoop l;
	QTimer::singleShot(ms, &l, &QEventLoop::quit);
	l.exec();
}
static bool wait_for(const std::function<bool()> &done, int ms) {
	for (int waited = 0; waited < ms; waited += 250) {
		if (done())
			return true;
		spin(250);
	}
	return done();
}

static double engine_rss_mib() {
	QHash<int, int> parent;
	QHash<int, qint64> rss;
	for (const QString &d : QDir("/proc").entryList(QDir::Dirs)) {
		bool num = false;
		const int pid = d.toInt(&num);
		if (!num)
			continue;
		QFile st(QStringLiteral("/proc/%1/status").arg(pid));
		if (!st.open(QIODevice::ReadOnly))
			continue;
		for (const QByteArray &line : st.readAll().split('\n')) {
			if (line.startsWith("PPid:"))
				parent.insert(pid, line.mid(5).trimmed().toInt());
			else if (line.startsWith("VmRSS:"))
				rss.insert(pid, line.mid(6).trimmed().split(' ').value(0).toLongLong());
		}
	}
	const int me = int(::getpid());
	qint64 kib = rss.value(me);
	for (auto it = parent.cbegin(); it != parent.cend(); ++it) {
		int p = it.value(), hops = 0;
		while (p > 1 && p != me && hops++ < 16)
			p = parent.value(p, 0);
		if (p == me)
			kib += rss.value(it.key());
	}
	return kib / 1024.0;
}

static void report(const message_store &store, const char *source) {
	const QList<site_line> lines = store.lines("feed", source);
	int author = 0, text = 0, link = 0, fb_link = 0;
	qint64 oldest = QDateTime::currentSecsSinceEpoch(), newest = 0;
	for (const site_line &l : lines) {
		author += !l.sender.isEmpty();
		text += !l.text.isEmpty();
		link += !l.link.isEmpty();
		fb_link += QUrl(l.link).host().endsWith(QLatin1String("facebook.com"));
		oldest = qMin(oldest, l.when.when.toSecsSinceEpoch());
		newest = qMax(newest, l.when.when.toSecsSinceEpoch());
	}
	const qint64 now = QDateTime::currentSecsSinceEpoch();
	std::printf("  %-9s %3d stories: author %d, words or media %d, link %d (facebook.com %d); "
	            "newest %.1f h, oldest %.1f h ago\n",
	            source, int(lines.size()), author, text, link, fb_link,
	            lines.isEmpty() ? 0.0 : (now - newest) / 3600.0,
	            lines.isEmpty() ? 0.0 : (now - oldest) / 3600.0);
}

int main(int argc, char **argv) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	if (qgetenv("HYDRA_LIVE_OK") != "1") {
		std::printf("refusing: set HYDRA_LIVE_OK=1 -- this reads a real account\n");
		return 2;
	}
	QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
	QApplication app(argc, argv);
	const QString profile = QDir(QStandardPaths::writableLocation(
	                           QStandardPaths::AppDataLocation)).filePath("QtWebEngine/hydra");
	if (!QFile::exists(profile + "/Cookies")) {
		std::printf("no profile copy at %s\n", qPrintable(profile));
		return 2;
	}

	policy_engine       policy;
	request_filter      filter(&policy);
	qtwebengine_factory factory(&filter);
	message_store       store;
	feed_app            feed(&store);
	site_app_host       host(&factory, &feed);
	QSignalSpy          moved(&feed, &feed_app::source_changed);

	host.start();
	const bool up = wait_for([&] { return host.current() == site_app_host::state::reading ||
	                                      host.current() == site_app_host::state::needs_you; },
	                         60000);
	std::printf("start: %s, state %d\n", up ? "loaded" : "no load in 60 s", int(host.current()));
	if (host.current() != site_app_host::state::reading) {
		host.stop();
		return 1;
	}
	// Favorites, Friends, Everything, and Favorites again: the fourth
	// address in one view is past where the capture tool crashed.
	const char *tour[] = { "favorites", "friends", "all", "favorites" };
	// HYDRA_FEED_SHORT=1: Favorites only, for a run about something else.
	const int stops = qgetenv("HYDRA_FEED_SHORT") == "1" ? 1 : 4;
	for (int stop = 0; stop < stops; ++stop) {
		const char *src = tour[stop];
		const int before = int(moved.count());
		host.command("source", { { "source", src } });
		const bool there = wait_for([&] {
			return moved.count() > before && moved.last().at(0).toString() == src;
		}, 40000);
		spin(8000);
		for (int i = 0; i < 4; ++i) {
			host.command("more");
			spin(5000);
		}
		std::printf("\n== %s: %s, state %d, engine %.0f MiB, ads left out so far %d ==\n", src,
		            there ? "arrived" : "did not say it arrived", int(host.current()),
		            engine_rss_mib(), feed.ads_dropped());
		for (const char *s : { "favorites", "friends", "all" })
			report(store, s);
	}
	// **A story's comments, through the app's own path** (holder,
	// 2026-12-03: the View comments click is allowed). HYDRA_FEED_COMMENTS=1:
	// a story with comments from what Favorites showed, its comments asked
	// for as the window does, and then two Load Mores. Counts only.
	if (qgetenv("HYDRA_FEED_COMMENTS") == "1") {
		QString story, link;
		int said = 0;   // the most comments a story says it has
		for (const site_line &l : store.lines("feed", "favorites"))
			if (l.extra.value("comments").toInt() > qMax(said, 2) && l.link.contains("facebook.com") &&
			    !l.extra.contains("video")) {
				story = l.id;
				link = l.link;
				said = l.extra.value("comments").toInt();
			}
		std::printf("\n== comments: the story chosen says it has %d ==\n", said);
		QSignalSpy asked(&feed, &feed_app::comments_asked);
		if (story.isEmpty()) {
			std::printf("\n== comments: no story with three in what was read ==\n");
		} else {
			const QString thread = feed_app::comments_of(story);
			for (int round = 0; round < 3; ++round) {
				const int before = int(store.lines("feed", thread).size());
				host.command("comments", { { "url", link }, { "story", story } });
				wait_for([&] { return int(store.lines("feed", thread).size()) > before; }, 40000);
				spin(4000);
				int with_all = 0, replies = 0, placed = 0;
				QSet<QString> ids;
				for (const site_line &l : store.lines("feed", thread))
					ids.insert(l.id);
				for (const site_line &l : store.lines("feed", thread)) {
					with_all += !l.sender.isEmpty() && !l.text.isEmpty() && l.when.valid();
					replies += l.extra.value("depth").toInt() > 0;
					placed += l.extra.value("depth").toInt() > 0 && ids.contains(l.extra.value("parent").toString());
				}
				std::printf("  replies whose comment was read: %d\n", placed);
				std::printf("\n== comments, round %d: %d read (%d with author, words and time, %d replies), "
				            "pressed %d of %d asks ==\n", round + 1, int(store.lines("feed", thread).size()),
				            with_all, replies,
				            int(std::count_if(asked.cbegin(), asked.cend(),
				                               [](const QList<QVariant> &a) { return a.at(1).toBool(); })),
				            int(asked.size()));
			}
		}
	}
	host.stop();
	std::printf("\nstopped cleanly\n");
	return 0;
}
