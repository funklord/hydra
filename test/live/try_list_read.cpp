// What Hydra's own reader makes of a filter list on disk: the summary the
// settings line shows, and every Medium-like rule it kept, so a list can be
// tried through this parser before it is shipped (filter_subscription.cpp's
// rule for default_subscriptions).
//
//     ./test/build-make/try_list_read <list.txt> [site]
#include "filter_subscription.h"

#include <QCoreApplication>
#include <QFile>
#include <cstdio>

int main(int argc, char *argv[]) {
	QCoreApplication app(argc, argv);
	if (argc < 2)
		return 2;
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
