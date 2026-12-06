// What Hydra's own reader makes of a filter list on disk: the summary the
// settings line shows, and every Medium-like rule it kept, so a list can be
// tried through this parser before it is shipped (filter_subscription.cpp's
// rule for default_subscriptions).
//
//     ./test/build-make/try_list_read <list.txt> [site]
//
// HYDRA_TIME_GENERIC=<host>: read every list named and time what a page
// on that host is handed -- the generic selectors through
// `cosmetic_filters::selectors_json`, as the page script asks for them on
// every load of every frame (#cosmetic-chunks).
#include "cosmetic_filters.h"
#include "filter_list.h"
#include "filter_subscription.h"
#include "policy_engine.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <cstdio>

int main(int argc, char *argv[]) {
	QCoreApplication app(argc, argv);
	if (argc < 2)
		return 2;
	const QString timed = qEnvironmentVariable("HYDRA_TIME_GENERIC");
	if (!timed.isEmpty()) {
		generic_cosmetics generic;
		QSet<QString> seen;
		for (int i = 1; i < argc; ++i) {
			QFile f(QString::fromLocal8Bit(argv[i]));
			if (!f.open(QIODevice::ReadOnly))
				return 1;
			const subscription_read r = filter_subscription::read(QString::fromUtf8(f.readAll()), 0, true);
			for (const QString &sel : r.generic)
				if (!seen.contains(sel)) {
					seen.insert(sel);
					generic.selectors << sel;
				}
		}
		filter_list own;
		policy_engine policy;
		cosmetic_filters page(&own, &policy);
		page.set_generic(&generic);
		page.set_page_host(timed);
		// Unsealed, the long way; then sealed, as `main_window` leaves it.
		for (int sealed = 0; sealed < 2; ++sealed) {
			if (sealed)
				generic.seal();
			QElapsedTimer t;
			t.start();
			qsizetype bytes = 0;
			for (int i = 0; i < 10; ++i)
				bytes = page.selectors_json().size();
			std::printf("%lld generic selectors, %s; selectors_json %lld chars, %.1f ms each\n",
			            (long long)generic.selectors.size(), sealed ? "sealed" : "unsealed",
			            (long long)bytes, t.nsecsElapsed() / 1e7);
		}
		return 0;
	}
	QFile f(QString::fromLocal8Bit(argv[1]));
	if (!f.open(QIODevice::ReadOnly))
		return 1;
	const subscription_read r = filter_subscription::read(QString::fromUtf8(f.readAll()), 0, true);
	std::printf("%s\n%s\n", r.ok() ? "read" : qPrintable("REFUSED: " + r.refusal), qPrintable(r.summary()));
	const QString site = argc > 2 ? QString::fromLocal8Bit(argv[2]) : QString();
	if (!site.isEmpty()) {
		for (const scriptlet_call &c : r.calls)
			if (c.scope.contains(site))
				std::printf("  scriptlet on %s: %s %s\n", qPrintable(c.scope), qPrintable(c.name),
				            qPrintable(c.args.join(", ")));
		int cosmetic = 0;
		for (const filter_rule &fr : r.rules)
			cosmetic += fr.cosmetic && fr.text.contains(site);
		std::printf("  cosmetic rules naming %s: %d\n", qPrintable(site), cosmetic);
	}
	return r.ok() ? 0 : 1;
}
