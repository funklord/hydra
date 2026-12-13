#include "site_app_command.h"

#include "message_store.h"
#include "single_instance.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QStringList>

#include <cstdio>

// `hydra --messages`: what the site apps have read, for another program
// (project.md, #site-app-export). No window, no engine: it reads the store
// file and prints JSON lines. A running Hydra is first asked to write what it
// holds, since it saves at most once a minute while reading.

namespace {

void usage() {
	std::fprintf(stderr,
	  "usage: hydra --messages [--site SITE] [--thread ID] [--since WHEN]\n"
	  "                        [--threads] [--no-save]\n");
}

// An ISO date or time, or a span back from now: 30m, 6h, 2d.
QDateTime since_of(const QString &text) {
	static const QRegularExpression span(QStringLiteral("^(\\d{1,6})([mhd])$"));
	const QRegularExpressionMatch m = span.match(text);
	if (m.hasMatch()) {
		const qint64 n = m.captured(1).toLongLong();
		const qint64 unit = m.captured(2) == QLatin1String("m") ? 60
		                  : m.captured(2) == QLatin1String("h") ? 3600 : 86400;
		return QDateTime::currentDateTimeUtc().addSecs(-n * unit);
	}
	QDateTime t = QDateTime::fromString(text, Qt::ISODateWithMs);
	if (!t.isValid())
		t = QDateTime::fromString(text, Qt::ISODate);
	if (!t.isValid()) {
		const QDate d = QDate::fromString(text, Qt::ISODate);
		if (d.isValid())
			t = d.startOfDay();
	}
	return t;
}

}  // namespace

int site_app_command(int argc, char **argv) {
	QCoreApplication app(argc, argv);
	app.setApplicationName(QStringLiteral("Hydra"));
	const QStringList args = app.arguments();

	message_store::export_query query;
	bool ask_running = true;
	for (int i = 2; i < args.size(); ++i) {
		const QString &a = args.at(i);
		const bool has_value = i + 1 < args.size();
		if (a == QLatin1String("--site") && has_value) {
			query.site = args.at(++i);
		} else if (a == QLatin1String("--thread") && has_value) {
			query.thread = args.at(++i);
		} else if (a == QLatin1String("--since") && has_value) {
			query.seen_since = since_of(args.at(++i));
			if (!query.seen_since.isValid()) {
				std::fprintf(stderr, "hydra: --since %s: not a time\n", qPrintable(args.at(i)));
				return 2;
			}
		} else if (a == QLatin1String("--threads")) {
			query.threads_only = true;
		} else if (a == QLatin1String("--no-save")) {
			ask_running = false;
		} else {
			usage();
			return 2;
		}
	}

	// The running copy, if there is one, writes what it has read first.
	// Not being answered is not an error: no Hydra is running, and the file
	// is all there is. A refusal is said, and the file read regardless.
	if (ask_running) {
		single_instance guard(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
		QString reply;
		if (guard.ask(QStringLiteral("save-site-apps"), &reply, 10000) &&
		    reply != QLatin1String("saved"))
			std::fprintf(stderr, "hydra: the running copy did not save: %s\n",
			             qPrintable(reply));
	}

	message_store store;
	QString why;
	if (!store.load_from_disk(&why)) {
		std::fprintf(stderr, "hydra: %s\n", qPrintable(why));
		return 1;
	}
	const QByteArray out = store.export_lines(query);
	std::fwrite(out.constData(), 1, size_t(out.size()), stdout);
	return 0;
}
