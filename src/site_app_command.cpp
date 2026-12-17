#include "site_app_command.h"
#include "data_dirs.h"

#include "message_store.h"
#include "messenger_app.h"
#include "messenger_cards.h"
#include "single_instance.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QStringList>
#include <QThread>

#include <cstdio>
#include <unistd.h>

// `hydra --messages`: what the site apps have read, for another program
// (project.md, #site-app-export). No window, no engine: it reads the store
// file and prints JSON lines. A running Hydra is first asked to write what it
// holds, since it saves at most once a minute while reading.

namespace {

void usage() {
	std::fprintf(stderr,
	  "usage: hydra --messages [--site SITE] [--thread ID] [--since WHEN]\n"
	  "                        [--threads] [--no-save]\n"
	  "       hydra --messages --read THREAD [--older N|all] [--again] [--structure]\n"
	  "       hydra --messages --structure\n");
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

// A conversation as the store names it -- its number -- from what a person
// types: the number, or an address or path ending /t/<number>/.
QString thread_of(const QString &text) {
	static const QRegularExpression path(QStringLiteral("/t/(\\d+)/?$"));
	const QRegularExpressionMatch m = path.match(text);
	return m.hasMatch() ? m.captured(1) : text;
}

// **The running copy reads one conversation now** (#site-app-export), any
// conversation, unread ones included (holder, 2026-12-14: "drop the
// --force requirement too"): reading on Hydra's hidden page marks nothing
// seen on Facebook, as the holder found, so nothing needs forcing. --force
// is still accepted, and means nothing. Needs a running Hydra: the page and
// the sign-in are its.
//
// Whatever it returns, what was read is kept, and printed by the caller.
int read_command(const QString &thread, int older, bool structure, bool again, bool *started) {
	single_instance guard(data_dirs::data());
	QString reply;
	QString request = QStringLiteral("read-thread\t%1\t%2").arg(thread).arg(older);
	if (structure)
		request += QStringLiteral("\tstructure");
	if (again)
		request += QStringLiteral("\tagain");
	if (!guard.ask(request, &reply, 10000)) {
		std::fprintf(stderr, "hydra: --read needs Hydra running, signed in to Facebook\n");
		return 1;
	}
	if (reply != QLatin1String("reading")) {
		std::fprintf(stderr, "hydra: %s\n", qPrintable(reply));
		return 1;
	}
	*started = true;
	QElapsedTimer still;
	still.start();
	QString last;
	// **A line rewritten in place only on a terminal** (the 0.72-022 trial:
	// in a log the \r lines ran together, "hydra: read 0 lineshydra: read 274
	// lines..."). Anywhere else, a whole line at most every 30 seconds.
	const bool terminal = isatty(fileno(stderr));
	QElapsedTimer said;
	said.start();
	// The reading ends by itself; this is for a Hydra that has stopped
	// getting anywhere, and then it is told to stop. Its status moves with
	// every ask and every line shown, kept before or not: on 2026-12-17 only
	// the lines kept were counted, and this gave up on a reading that went on.
	while (still.elapsed() < 600000) {
		QThread::msleep(1000);
		if (!guard.ask(QStringLiteral("read-status\t%1").arg(thread), &reply, 5000)) {
			std::fprintf(stderr, "hydra: the running copy stopped answering\n");
			return 1;
		}
		if (reply.startsWith(QLatin1String("done"))) {
			std::fprintf(stderr, "hydra: %s lines%s\n", qPrintable(reply.section(' ', 1, 1)),
			             reply.endsWith(QLatin1String(" start")) ? ", back to the start"
			             : reply.endsWith(QLatin1String(" limit"))
			               ? "; stopped at the most Facebook is asked in one reading" : "");
			if (structure)
				std::fprintf(stderr, "hydra: the page's shape is in %s\n",
				             qPrintable(QDir(messenger_app::photo_dir())
				                            .filePath(thread + QStringLiteral("/structure.jsonl"))));
			return 0;
		}
		if (!reply.startsWith(QLatin1String("reading"))) {
			std::fprintf(stderr, "hydra: %s\n", qPrintable(reply));
			return 1;
		}
		const bool waiting = reply.contains(QLatin1String(" until "));
		if (waiting)
			still.restart();   // it said until when
		if (reply != last) {
			last = reply;
			still.restart();
			if (waiting) {
				std::fprintf(stderr, "hydra: read %s lines; Facebook is not asked again until %s\n",
				             qPrintable(reply.section(' ', 3, 3)), qPrintable(reply.section(' ', -1)));
				continue;
			}
			if (terminal) {
				std::fprintf(stderr, "hydra: read %s lines\r", qPrintable(reply.section(' ', 3, 3)));
			} else if (said.elapsed() >= 30000) {
				said.restart();
				std::fprintf(stderr, "hydra: read %s lines\n", qPrintable(reply.section(' ', 3, 3)));
			}
		}
	}
	guard.ask(QStringLiteral("read-cancel\t%1").arg(thread), &reply, 5000);
	std::fprintf(stderr, "hydra: the reading stopped moving, and was ended\n");
	return 1;
}

}  // namespace

int site_app_command(int argc, char **argv) {
	QCoreApplication app(argc, argv);
	app.setApplicationName(QStringLiteral("Hydra"));
	const QStringList args = app.arguments();

	message_store::export_query query;
	bool ask_running = true;
	QString read_thread;
	int older = 0;
	bool structure = false;
	bool again = false;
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
		} else if (a == QLatin1String("--read") && has_value) {
			read_thread = thread_of(args.at(++i));
		} else if (a == QLatin1String("--older") && has_value) {
			const QString n = args.at(++i);
			older = n == QLatin1String("all") ? -1 : n.toInt();
		} else if (a == QLatin1String("--force")) {
			// Once needed for an unread conversation; nothing now.
		} else if (a == QLatin1String("--again")) {
			again = true;
		} else if (a == QLatin1String("--structure")) {
			structure = true;
		} else {
			usage();
			return 2;
		}
	}

	// **The shape, from a conversation the person opens** (holder,
	// 2026-12-14: no --force): the running copy records the next one opened
	// in its Messenger window, and nothing is opened from here.
	if (structure && read_thread.isEmpty()) {
		single_instance guard(data_dirs::data());
		QString reply;
		if (!guard.ask(QStringLiteral("structure-next"), &reply, 10000)) {
			std::fprintf(stderr, "hydra: --structure needs Hydra running\n");
			return 1;
		}
		if (reply != QLatin1String("armed")) {
			std::fprintf(stderr, "hydra: %s\n", qPrintable(reply));
			return 1;
		}
		std::fprintf(stderr,
		  "hydra: the next conversation you open in Hydra's Messenger window has its\n"
		  "       shape written to %s/<conversation>/structure.jsonl, words masked,\n"
		  "       until you open another or close the window. Nothing was opened.\n",
		  qPrintable(messenger_app::photo_dir()));
		return 0;
	}

	// Read now, then print that conversation as it was kept -- also when the
	// reading failed part of the way: what came is kept, and the exit status
	// and the message say it was not all.
	int read = 0;
	if (!read_thread.isEmpty()) {
		bool started = false;
		read = read_command(read_thread, older, structure, again, &started);
		if (!started)
			return read;
		query.site = QStringLiteral("messenger");
		query.thread = read_thread;
	}

	// The running copy, if there is one, writes what it has read first.
	// Not being answered is not an error: no Hydra is running, and the file
	// is all there is. A refusal is said, and the file read regardless.
	if (ask_running) {
		single_instance guard(data_dirs::data());
		QString reply;
		if (guard.ask(QStringLiteral("save-site-apps"), &reply, 10000) &&
		    reply != QLatin1String("saved"))
			std::fprintf(stderr, "hydra: the running copy did not save: %s\n",
			             qPrintable(reply));
	}

	message_store store;
	store.set_time_ordered(QStringLiteral("messenger"), true);
	store.set_id_times(QStringLiteral("messenger"), &messenger_app::time_of);
	QString why;
	if (!store.load_from_disk(&why)) {
		std::fprintf(stderr, "hydra: %s\n", qPrintable(why));
		return 1;
	}
	query.photo_dir = messenger_app::photo_dir();
	query.text_for.insert(QStringLiteral("messenger"), &messenger_cards::exported_text);
	const QByteArray out = store.export_lines(query);
	std::fwrite(out.constData(), 1, size_t(out.size()), stdout);
	return read;
}
