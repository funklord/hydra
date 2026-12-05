// A list grown from the real Wikidata (project.md, #feed-ties): from
// BlackRock and Vanguard, what the query service gives at the depth asked,
// counted -- organisations by how they were reached, stakes by size,
// sites and Pages -- with a few chains as the reason would say them.
// Public data only; no account, no feed.
//
//   HYDRA_LIVE_OK=1 [HYDRA_TIES_DEPTH=1] [HYDRA_TIES_BOARDS=0] ./try_feed_ties_live
//
// The service may allow a request a minute (measured 2026-12-05, during
// an outage): the run waits as it is told, bounded by its own deadline.
#include "feed_ties.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QTimer>
#include <cstdio>

int main(int argc, char **argv) {
	QCoreApplication app(argc, argv);
	if (qgetenv("HYDRA_LIVE_OK") != "1") {
		std::printf("refused: set HYDRA_LIVE_OK=1 to ask Wikidata\n");
		return 2;
	}
	feed_list l;
	l.id = QStringLiteral("live");
	l.name = QStringLiteral("Live try");
	l.roots = { QStringLiteral("Q219635"), QStringLiteral("Q849363") };
	l.depth = qgetenv("HYDRA_TIES_DEPTH").isEmpty() ? 1 : qBound(1, qgetenv("HYDRA_TIES_DEPTH").toInt(), 3);
	l.boards = qgetenv("HYDRA_TIES_BOARDS") != "0";
	feed_ties_fetch fetch;
	std::shared_ptr<const feed_tie_index> got;
	QObject::connect(&fetch, &feed_ties_fetch::progress, [](const QString &s) {
		std::printf("  %s\n", qPrintable(s));
		std::fflush(stdout);
	});
	QObject::connect(&fetch, &feed_ties_fetch::finished, [&](std::shared_ptr<const feed_tie_index> x) {
		got = x;
		QCoreApplication::quit();
	});
	// Its own deadline: twenty minutes, whatever the service says.
	QTimer::singleShot(20 * 60 * 1000, &app, [] {
		std::printf("deadline: twenty minutes passed\n");
		QCoreApplication::exit(3);
	});
	QElapsedTimer t;
	t.start();
	fetch.start(l);
	const int rc = app.exec();
	if (!got)
		return rc ? rc : 1;
	QHash<QString, int> how, band;
	for (const feed_tie &x : got->ties) {
		how[x.via.isEmpty() ? QStringLiteral("root") : x.how]++;
		if (x.how == QLatin1String("owned"))
			band[x.share < 0 ? QStringLiteral("unsaid") : x.share < 0.05 ? QStringLiteral("<5%")
			     : x.share < 0.2 ? QStringLiteral("5-20%") : x.share < 0.5 ? QStringLiteral("20-50%")
			     : QStringLiteral("50%+")]++;
	}
	std::printf("\n== depth %d, boards %d, %.0f s ==\n  %d organisations, %d sites, %d Pages; note: %s\n", l.depth,
	            int(l.boards), t.elapsed() / 1000.0, int(got->ties.size()), got->sites_count(), got->pages_count(),
	            got->note.isEmpty() ? "none" : qPrintable(got->note));
	for (auto i = how.cbegin(); i != how.cend(); ++i)
		std::printf("  reached as %s: %d\n", qPrintable(i.key()), i.value());
	for (auto i = band.cbegin(); i != band.cend(); ++i)
		std::printf("  stake %s: %d\n", qPrintable(i.key()), i.value());
	int n = 0;
	for (const feed_tie &x : got->ties)
		if (x.depth == l.depth && !x.sites.isEmpty() && n++ < 6)
			std::printf("  e.g. %s: %s\n", qPrintable(x.sites.first()), qPrintable(got->chain(x.qid)));
	return 0;
}
