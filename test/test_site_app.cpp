// The site apps' data half, with no page: what a printed time means, and how
// screenfuls of a conversation merge into one.
//
// The times are the ones the session that read Messenger and Facebook through
// this browser met (project.md, *Planned: noisy sites as clean apps*): a bare
// clock for today, "Yesterday", a weekday for this week, a full date with the
// narrow no-break space Facebook puts before PM, and the feed's "3h".
#include "messenger_pace.h"
#include "box_crypto.h"
#include "credential_store.h"
#include "feed_app.h"
#include "console_log.h"
#include "message_store.h"
#include "messenger_app.h"
#include "site_time.h"

#include <QTemporaryDir>
#include <QLocale>
#include <QCoreApplication>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTimeZone>
#include <QJsonObject>
#include <QFile>
#include <QSignalSpy>
#include <QStandardPaths>
#include <cstdio>

#ifndef HYDRA_SRC_DIR
#define HYDRA_SRC_DIR "../src"
#endif

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const QString &w) {
	if (ok) { ++g_pass; std::printf("  ok    %s\n", qPrintable(w)); }
	else    { ++g_fail; std::printf("  FAIL  %s\n", qPrintable(w)); }
}
static void section(const char *n) { std::printf("\n== %s ==\n", n); }

using site_time::precision;

// Wednesday 2026-12-02, 15:00, the reading every case below is made against.
static const QDateTime k_read(QDate(2026, 12, 2), QTime(15, 0));

static QString at(const QString &text) {
	const site_time::stamp s = site_time::resolve(text, k_read);
	return s.valid() ? s.when.toString("yyyy-MM-dd HH:mm") : QStringLiteral("invalid");
}

static site_line line(const char *id, const char *text, const char *when = "") {
	site_line l;
	l.id   = QString::fromUtf8(id);
	l.text = QString::fromUtf8(text);
	l.when = site_time::resolve(QString::fromUtf8(when), k_read);
	return l;
}

static QString order(const message_store &s, const QString &thread) {
	QStringList ids;
	for (const site_line &l : s.lines("m", thread))
		ids << l.id;
	return ids.join(',');
}


// One feed story node, shaped as the measured answers are (project.md,
// #site-app-feed-live): ids, time and link on the node, the author in
// `actors`, the words under `comet_sections.content`, the ad marker under
// `comet_sections.feedback`.
static QString story(const char *id, qint64 created, const char *author, const char *text,
                     bool ad = false) {
	return QString(R"({"__typename":"Story","id":"node-%1","post_id":"%1","creation_time":%2,)"
	               R"("permalink_url":"https://www.facebook.com/x/posts/%1",)"
	               R"("actors":[{"__typename":"User","name":"%3"}],)"
	               R"("comet_sections":{"content":{"story":{"message":{"text":"%4"}}},)"
	               R"("feedback":{"story":{"story_ufi_container":{"story":{"sponsored_data":%5}}}}},)"
	               R"("attachments":[]})")
	    .arg(QString::fromUtf8(id), QString::number(created), QString::fromUtf8(author),
	         QString::fromUtf8(text),
	         ad ? QStringLiteral(R"({"ad_id":"1"})") : QStringLiteral("null"));
}
static QString edge(const QString &node) {
	return QString(R"({"cursor":"c","node":%1})").arg(node);
}
static QString line_of(const QJsonObject &o) {
	return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

int main(int argc, char **argv) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	QCoreApplication app(argc, argv);

	section("a printed time, made absolute against the reading");
	{
		const struct { const char *text, *want; } cases[] = {
			{ "7:02 AM",                               "2026-12-02 07:02" },
			{ "7:02 PM",                          "2026-12-02 19:02" },
			{ "12:15 AM",                              "2026-12-02 00:15" },
			{ "19:02",                                 "2026-12-02 19:02" },
			{ "Today at 9:00 AM",                      "2026-12-02 09:00" },
			{ "Yesterday",                             "2026-12-01 00:00" },
			{ "Yesterday at 11:30 PM",                 "2026-12-01 23:30" },
			{ "Mon 2:01 PM",                           "2026-11-30 14:01" },
			{ "Monday at 2:01 PM",                     "2026-11-30 14:01" },
			{ "Wed 8:00 AM",                           "2026-11-25 08:00" },
			{ "Sep 1",                                 "2026-09-01 00:00" },
			{ "December 24",                           "2025-12-24 00:00" },
			{ "September 1, 2010 at 10:08 PM",    "2010-09-01 22:08" },
			{ "Wednesday, September 1, 2010 at 10:08 PM", "2010-09-01 22:08" },
			{ "1 September 2010",                      "2010-09-01 00:00" },
			{ "3h",                                    "2026-12-02 12:00" },
			{ "2 days ago",                            "2026-11-30 15:00" },
			{ "Just now",                              "2026-12-02 15:00" },
			{ "1w",                                    "2026-11-25 15:00" },
		};
		for (const auto &c : cases)
			check(at(QString::fromUtf8(c.text)) == QLatin1String(c.want),
			      QString("\"%1\" is %2 (%3)").arg(QString::fromUtf8(c.text),
			                                        QLatin1String(c.want),
			                                        at(QString::fromUtf8(c.text))));
		for (const char *bad : { "", "Active now", "42", "Sponsored", "13:61",
			                       "Feb 30", "Message sent by You" })
			check(at(QString::fromUtf8(bad)) == QLatin1String("invalid"),
			      QString("\"%1\" is not a time, and says so").arg(QString::fromUtf8(bad)));
		check(site_time::resolve("Sep 1", k_read).how == precision::day &&
		          site_time::resolve("7:02 AM", k_read).how == precision::minute &&
		          site_time::resolve("3h", k_read).how == precision::rough,
		      "and each says how precise it is");
	}

	section("a line's label: its time, who sent it, and what it says");
	{
		// The forms measured on the real page (the shape recording of
		// 2026-12-14, words masked): within the week a weekday and a clock,
		// before it a date with its year and a clock, each comma-separated
		// from the sender. A date's own commas are not the sender's: the
		// year was read as the time and "4" as the sender.
		const struct { const char *label, *when, *sender, *said; } cases[] = {
			{ "At Sunday 5:34pm, Ana Lind: hello there", "Sunday 5:34pm", "Ana Lind", "hello there" },
			{ "At December 9, 2026, 4:07 PM, Ana: Sent an attachment",
			  "December 9, 2026, 4:07 PM", "Ana", "Sent an attachment" },
			{ "At December 9, 2026, 4:07\u202fPM, You: ok", "December 9, 2026, 4:07 PM", "You", "ok" },
			{ "Enter, At Friday 5:22pm, Ana: A", "Friday 5:22pm", "Ana", "A" },
			{ "At 9:41 PM, Anna: hello", "9:41 PM", "Anna", "hello" },
			{ "At December 9, 2026, 4:08 PM, Ana: one, two: three", "December 9, 2026, 4:08 PM", "Ana",
			  "one, two: three" },
			{ "Message sent at 7:02 AM by Ana: hi", "7:02 AM", "Ana", "hi" },
		};
		for (const auto &c : cases) {
			const QString label = QString::fromUtf8(c.label);
			const auto r = messenger_app::read_label(label);
			check(r.when == QLatin1String(c.when) && r.sender == QString::fromUtf8(c.sender) &&
			          r.said == QString::fromUtf8(c.said),
			      QString("\"%1\": %2 / %3 / %4").arg(label, r.when, r.sender, r.said));
		}
		check(at(messenger_app::read_label(QStringLiteral("At December 9, 2026, 4:07 PM, Ana: x")).when) ==
		          QLatin1String("2026-12-09 16:07"),
		      "and the dated form's time resolves to its minute");
	}

	section("the start of a conversation is the page's word before a guess");
	{
		message_store s;
		s.take_lines("m", "t", { line("a", "first") });
		s.mark_start("m", "t", "dry");
		const site_thread guessed = s.thread("m", "t");
		s.mark_start("m", "t", "page", { "Ana Lind", "You're friends on Facebook" });
		const site_thread seen = s.thread("m", "t");
		s.mark_start("m", "t", "dry");
		check(guessed.start && guessed.start_by == "dry" && seen.start_by == "page" &&
		          seen.opening.size() == 2 && s.thread("m", "t").start_by == "page",
		      QString("a guess is made certain by the page, and not undone by a later guess (%1, %2, %3)")
		          .arg(guessed.start_by, seen.start_by, s.thread("m", "t").start_by));
		message_store back;
		back.from_json(s.to_json());
		check(back.thread("m", "t").start_by == "page" &&
		          back.thread("m", "t").opening == QStringList({ "Ana Lind", "You're friends on Facebook" }),
		      "and both are kept across a save");
	}

	section("a page's console line reaches the log without what it carried");
	{
		// The 0.72-022 trial: "Refused to connect to 'data:image/jpeg;base64,
		// /9j/4AAQ...'" thousands of times, the holder's photos in the log.
		const QString photo = QString("/9j/") + QString(1800, 'A');
		const QString said = "Refused to connect to 'data:image/jpeg;base64," + photo + "' because it violates";
		const QString kept = console_log::safe(said);
		check(!kept.contains("/9j/") && kept.contains("data:image/jpeg;base64,<1804 chars>") &&
		          kept.endsWith("because it violates"),
		      QString("a data: URL's payload is cut to its length (%1)").arg(kept.left(120)));
		check(console_log::safe(QString(3000, 'x')).size() < 600, "and a long line is capped");
		console_log::repeats r;
		int printed = 0;
		QString print, last;
		for (int i = 0; i < 10000; ++i)
			if (r.next(kept, &print)) {
				++printed;
				last = print;
			}
		check(printed == 14 && last.endsWith("(8192 times)"),
		      QString("ten thousand of one line print %1 times (%2)").arg(printed).arg(last.right(14)));
		check(r.next("something else", &print) && print == "something else",
		      "and a different line starts over");
	}

	section("a time is shown with its full date");
	{
		// Holder, 2026-12-14: "likely better to use the full date in front
		// of the time as there is almost always space for it".
		const QString clock = QLocale().toString(QTime(7, 2), QLocale::ShortFormat);
		const QString minute = site_time::shown(site_time::resolve("7:02 AM", k_read));
		const QString day = site_time::shown(site_time::resolve("Yesterday", k_read));
		const QString rough = site_time::shown(site_time::resolve("3h", k_read));
		check(minute == "2026-12-02 " + clock,
		      QString("a clock time today says its date (%1)").arg(minute));
		check(day == "2026-12-01", QString("a day says only the day (%1)").arg(day));
		check(rough.startsWith("~2026-12-02 "), QString("a rough one says it is rough (%1)").arg(rough));
		check(site_time::shown(site_time::stamp()).isEmpty(), "and none says nothing");
	}

	section("a stored time does not move when it is read again");
	{
		// The finding: read on Wednesday, "7:02 AM" is today; read on Friday
		// the same message says "Wed 7:02 AM". Both resolve to one instant,
		// and a day-only reading later never replaces a minute.
		const site_time::stamp first = site_time::resolve("7:02 AM", k_read);
		const site_time::stamp later = site_time::resolve(
		  "Wed 7:02 AM", k_read.addDays(2));
		check(first.when == later.when,
		      QString("the same message read two days apart is one time (%1 / %2)")
		          .arg(first.when.toString(Qt::ISODate), later.when.toString(Qt::ISODate)));
		const site_time::stamp vague = site_time::resolve("Yesterday", k_read.addDays(1));
		check(site_time::better(first, vague).when == first.when,
		      "a day-only reading does not replace a minute");
		check(site_time::better(vague, first).how == precision::minute,
		      "and a minute does replace a day");
		check(site_time::better(site_time::stamp(), first).valid() &&
		          site_time::better(first, site_time::stamp()).when == first.when,
		      "an unknown reading changes nothing either way");
	}

	section("screenfuls of a conversation merge by id, in the site's order");
	{
		message_store s;
		QSignalSpy changed(&s, &message_store::lines_changed);
		// The newest screenful first, as a thread opens at its bottom.
		check(s.take_lines("m", "t1", { line("d", "four"), line("e", "five"),
			                              line("f", "six") }) == 3,
		      "the first screenful is three new lines");
		// Scrolled up: two older lines, overlapping by one.
		check(s.take_lines("m", "t1", { line("b", "two"), line("c", "three"),
			                              line("d", "four") }) == 2,
		      "the screenful above adds two, the overlap is not doubled");
		check(order(s, "t1") == "b,c,d,e,f",
		      QString("and they sit above it (%1)").arg(order(s, "t1")));
		// A line the virtualised list never rendered in passing -- the
		// "Go to replied message" case -- arrives between two known ones.
		s.take_lines("m", "t1", { line("c", "three"), line("c2", "found late"),
			                        line("d", "four") });
		check(order(s, "t1") == "b,c,c2,d,e,f",
		      QString("a skipped line lands between its neighbours (%1)").arg(order(s, "t1")));
		// Read again, unchanged: nothing new, nothing announced.
		const int before = int(changed.count());
		check(s.take_lines("m", "t1", { line("e", "five"), line("f", "six") }) == 0 &&
		          changed.count() == before,
		      "a screenful already known adds nothing and says nothing");
		// An edit.
		s.take_lines("m", "t1", { line("f", "six, edited") });
		check(s.lines("m", "t1").last().text == "six, edited",
		      "an edited text replaces the old one");
		// No overlap at all: placed by time.
		message_store t;
		t.take_lines("m", "t2", { line("x", "late", "7:00 PM"), line("y", "later", "8:00 PM") });
		t.take_lines("m", "t2", { line("v", "early", "Mon 9:00 AM"),
			                        line("w", "earlier still", "Mon 10:00 AM") });
		QStringList ids;
		for (const site_line &l : t.lines("m", "t2"))
			ids << l.id;
		check(ids.join(',') == "v,w,x,y",
		      QString("a screenful sharing nothing is placed by its times (%1)").arg(ids.join(',')));
		// **The case a live run found**: one screenful whose top lines carry
		// only a rough time (their day break scrolled out) and whose lower
		// lines a precise one that sorts earlier. Its order is the site's.
		message_store u;
		site_line r1 = line("p", "rough", "11:30 PM");
		r1.when.how = precision::rough;
		u.take_lines("m", "t3", { r1, line("q", "today", "7:02 AM"), line("r", "today too", "7:05 AM") });
		QStringList kept;
		for (const site_line &l : u.lines("m", "t3"))
			kept << l.id;
		check(kept.join(',') == "p,q,r",
		      QString("a first screenful keeps its own order, rough times and all (%1)")
		          .arg(kept.join(',')));

		// **Stretches read apart go in order by their times** (the 0.72-018
		// trial: 27 November after 2 December, and the window's top stuck
		// there). The newest stretch; one above it sharing nothing, whose
		// times are still rough; one older again. Then the rough stretch is
		// read again with its clock times.
		const auto ids_of = [](const message_store &st, const QString &t) {
			QStringList ids;
			for (const site_line &l : st.lines("m", t))
				ids << l.id;
			return ids.join(',');
		};
		for (const bool timed : { true, false }) {
			message_store w;
			w.set_time_ordered("m", timed);
			w.take_lines("m", "t4", { line("a3", "", "Mon 9:00 AM"), line("a4", "", "Mon 9:05 AM") });
			site_line b1 = line("b1", "", "Sun 6:43 AM"), b2 = line("b2", "", "Sun 6:45 AM");
			b1.when.how = b2.when.how = precision::rough;
			w.take_lines("m", "t4", { b1, b2 });
			w.take_lines("m", "t4", { line("c1", "", "Sat 6:02 AM"), line("c2", "", "Sat 7:00 AM") });
			const QString placed = ids_of(w, "t4");
			w.take_lines("m", "t4", { line("b1", "", "Sun 6:43 AM"), line("b2", "", "Sun 6:45 AM") });
			const QString after = ids_of(w, "t4");
			if (timed)
				check(placed == "c1,c2,a3,a4,b1,b2" && after == "c1,c2,b1,b2,a3,a4",
				      QString("a stretch placed by rough times moves once its clock times are "
				              "read (%1, then %2)").arg(placed, after));
			else
				check(after == placed,
				      QString("and a site not ordered by time (a feed) keeps them as placed (%1)")
				          .arg(after));
		}
	}

	section("an unsent or edited message keeps its earlier text, when asked");
	{
		const auto prior = [](const message_store &s, const QString &id) {
			for (const site_line &l : s.lines("m", "t"))
				if (l.id == id)
					return l.extra.value(QLatin1String("prior")).toArray();
			return QJsonArray();
		};
		message_store s;
		s.set_keep_replaced("m", true);
		s.take_lines("m", "t", { line("a", "see you at six"), line("b", "ok") });
		// Unsent: the words become a notice that does not contain them.
		s.take_lines("m", "t", { line("a", "You unsent a message") });
		check(prior(s, "a").size() == 1 &&
		          prior(s, "a").first().toObject().value("text").toString() == "see you at six",
		      "the unsent wording is kept under the line");
		check(s.lines("m", "t").first().text == "You unsent a message",
		      "and the line now shows the notice");
		// Edited again: a second earlier version is kept, oldest first.
		s.take_lines("m", "t", { line("a", "totally different") });
		check(prior(s, "a").size() == 2 &&
		          prior(s, "a").at(1).toObject().value("text").toString() == "You unsent a message",
		      "a further change appends, oldest first");
		// A fuller re-read of the same words (emoji resolved late) is not a
		// change: the new text contains the old, so nothing is kept.
		message_store c;
		c.set_keep_replaced("m", true);
		c.take_lines("m", "t", { line("a", "haha") });
		c.take_lines("m", "t", { line("a", "haha 😄") });
		check(prior(c, "a").isEmpty(),
		      "a fuller reading of the same message keeps nothing");
		// A cleaner re-read: a reaction's emoji or a sender's name, once read
		// into the words, left out now (2026-12-12). Not an edit either.
		c.take_lines("m", "t", { line("b", "see you Ana Lind"), line("c", "great ❤️") });
		c.take_lines("m", "t", { line("b", "see you"), line("c", "great") });
		check(prior(c, "b").isEmpty() && prior(c, "c").isEmpty() &&
		          c.lines("m", "t").at(1).text == "see you",
		      "a cleaner reading that leaves something out keeps nothing, and takes the words");
		// Off by default: the same unsend keeps nothing.
		message_store off;
		off.take_lines("m", "t", { line("a", "secret") });
		off.take_lines("m", "t", { line("a", "You unsent a message") });
		check(prior(off, "a").isEmpty() &&
		          off.lines("m", "t").first().text == "You unsent a message",
		      "with the setting off, the earlier text is not kept");
		// It survives a round trip through the sealed store's JSON.
		message_store back;
		check(back.from_json(s.to_json()) && prior(back, "a").size() == 2,
		      "the kept text round-trips through the store's JSON");
	}

	// **One person's lines filed under another's conversation**
	// (#messenger-misfiled): read from a page whose address had moved and
	// whose log had not. Each copy stays where it was read first.
	section("a line filed under two conversations stays where it was read first");
	{
		message_store s;
		const QDateTime t0 = QDateTime::fromString("2026-12-11T10:00:00", Qt::ISODate);
		auto read = [](const char *id, const QDateTime &at) {
			site_line l = line(id, id);
			l.first_seen = at;
			return l;
		};
		s.take_lines("m", "ana", { read("a1", t0), read("a2", t0) });
		s.take_lines("m", "ben", { read("a1", t0.addSecs(5)), read("a2", t0.addSecs(5)), read("b1", t0.addSecs(6)) });
		check(s.thread_holding("m", "a1", "ben") == "ana" && s.thread_holding("m", "b1", "ben").isEmpty(),
		      "which other conversation holds a line");
		check(s.drop_misfiled("m") == 2 && order(s, "ben") == "b1" && order(s, "ana") == "a1,a2",
		      QString("the later copies go (ana %1, ben %2)").arg(order(s, "ana"), order(s, "ben")));
		check(s.drop_misfiled("m") == 0, "and a second pass finds nothing");
		message_store none;
		none.take_lines("m", "x", { line("n1", "n1") });
		none.take_lines("m", "y", { line("n1", "n1") });
		check(none.drop_misfiled("m") == 0, "lines with no first-read time decide nothing");
	}

	section("the conversation list");
	{
		message_store s;
		site_thread a, b;
		a.id = "100"; a.title = "Ana"; a.last = site_time::resolve("Mon 2:01 PM", k_read);
		b.id = "200"; b.title = "Ben"; b.last = site_time::resolve("7:02 AM", k_read);
		b.unread = true;
		s.take_threads("m", { a, b });
		const QList<site_thread> list = s.threads("m");
		check(list.size() == 2 && list.first().id == "200",
		      "newest activity first");
		s.take_lines("m", "200", { line("k", "hi") });
		s.mark_read("m", "200", "k");
		check(!s.thread("m", "200").unread && s.thread("m", "200").read_up_to == "k",
		      "a read position is kept, fuzznet's read record");
		s.forget_site("m");
		check(s.threads("m").isEmpty() && s.lines("m", "200").isEmpty(),
		      "forgetting a site takes everything kept for it");
	}

	section("kept between runs, sealed");
	{
		message_store s;
		site_thread t;
		t.id = "100"; t.title = "Ana"; t.last = site_time::resolve("Mon 2:01 PM", k_read);
		s.take_threads("m", { t });
		s.take_lines("m", "100", { line("a", "first", "Mon 2:01 PM"), line("b", "second å") });
		s.mark_read("m", "100", "a");

		message_store back;
		const bool read_back = back.from_json(s.to_json());
		if (back.to_json() != s.to_json())
			std::printf("  --    wrote %s\n  --    read  %s\n", s.to_json().constData(),
			            back.to_json().constData());
		check(read_back && back.to_json() == s.to_json(),
		      "the JSON form reads back to the same store");
		check(back.lines("m", "100").value(0).when.how == precision::minute &&
		          back.thread("m", "100").read_up_to == "a",
		      "times keep their precision, and the read position survives");

		if (box_crypto::available()) {
			const QByteArray key = box_crypto::random_bytes(box_crypto::secret_key_size());
			const QByteArray blob = s.sealed(key);
			check(!blob.isEmpty() && !blob.contains("first") && !blob.contains("Ana"),
			      "sealed, no text of it is readable in the file");
			message_store opened;
			check(opened.open_sealed(blob, key) && opened.to_json() == s.to_json(),
			      "and it opens with its key");
			message_store wrong;
			check(!wrong.open_sealed(blob, box_crypto::random_bytes(box_crypto::secret_key_size())) &&
			          wrong.threads("m").isEmpty(),
			      "not with another key");
			QByteArray bent = blob;
			bent[bent.size() - 3] = char(bent.at(bent.size() - 3) ^ 1);
			check(!wrong.open_sealed(bent, key), "and not once a byte of it has changed");
		} else {
			std::printf("--   skipped: built without libsodium\n");
		}
	}

	section("kept on disk in the clear, owner-only");
	{
		QStandardPaths::setTestModeEnabled(true);
		QFile::remove(message_store::file_path());
		message_store s;
		s.take_lines("m", "100", { line("a", "kept", "Mon 2:01 PM") });
		QString why;
		check(s.save_to_disk(&why), QString("written (%1)").arg(why));
		QFile f(message_store::file_path());
		check(f.open(QIODevice::ReadOnly) && f.readAll().contains("kept"),
		      "the store is plaintext JSON on disk, not sealed");
		const QFileDevice::Permissions perms = QFile::permissions(message_store::file_path());
		check(!perms.testFlag(QFileDevice::ReadGroup) && !perms.testFlag(QFileDevice::WriteGroup) &&
		          !perms.testFlag(QFileDevice::ReadOther) && !perms.testFlag(QFileDevice::WriteOther),
		      "readable and writable by its owner alone");
		message_store back;
		check(back.load_from_disk(&why) && back.lines("m", "100").value(0).text == "kept",
		      QString("a fresh store reads it back (%1)").arg(why));
		back.forget_all();
		check(!QFile::exists(message_store::file_path()), "forgetting takes the file");
	}

	section("an old sealed store that cannot be opened is not overwritten");
	{
		QStandardPaths::setTestModeEnabled(true);
		QFile::remove(message_store::file_path());
		// A sealing build's file is present but unreadable here (its key is not
		// in the keyring). Nothing must write a plaintext file over it, or the
		// old data is shadowed for ever; a later session migrates it instead.
		{
			QFile w(message_store::old_sealed_path());
			w.open(QIODevice::WriteOnly);
			w.write(QByteArray("not a store this session can open"));
		}
		message_store s;
		QString why;
		check(!s.load_from_disk(&why), "an unreadable old store fails to load, with a reason");
		s.take_lines("m", "100", { line("a", "this session", "Mon 2:01 PM") });
		check(!s.save_to_disk(&why) && !QFile::exists(message_store::file_path()),
		      "and this session does not write a file over it");
		QFile::remove(message_store::old_sealed_path());
	}

	section("a sealing build's store migrates to plaintext on next save");
	if (!credential_store::available() || !box_crypto::available() ||
	    qgetenv("HYDRA_SECRET_KIND").isEmpty()) {
		// Never against the person's own keyring item: only under the suite's
		// own kind, which `make test` sets.
		std::printf("--   skipped: no Secret Service, no libsodium, or no "
		            "HYDRA_SECRET_KIND to keep it apart\n");
	} else {
		QStandardPaths::setTestModeEnabled(true);
		QFile::remove(message_store::file_path());
		// Lay down what a sealing build left: a blob at the old path, with its
		// key in the keyring under the store's name.
		const QByteArray k = box_crypto::random_bytes(box_crypto::secret_key_size());
		check(credential_store::save_named(message_store::key_name(),
		                                   QStringLiteral("test store key"), k),
		      "a sealing build's key is placed in the keyring");
		message_store before;
		before.take_lines("m", "100", { line("a", "from before", "Mon 2:01 PM") });
		{
			QFile w(message_store::old_sealed_path());
			w.open(QIODevice::WriteOnly);
			w.write(before.sealed(k));
		}
		QString why;
		message_store mig;
		check(mig.load_from_disk(&why) && mig.lines("m", "100").value(0).text == "from before",
		      QString("the old sealed store opens through the keyring (%1)").arg(why));
		check(mig.save_to_disk(&why), QString("and saves (%1)").arg(why));
		QFile nf(message_store::file_path());
		check(nf.open(QIODevice::ReadOnly) && nf.readAll().contains("from before"),
		      "the new file is plaintext");
		QByteArray left;
		check(!QFile::exists(message_store::old_sealed_path()) &&
		          !credential_store::load_named(message_store::key_name(), &left),
		      "the old sealed file and its key are gone");
		mig.forget_all();
	}

	// **What another program reads** (`hydra --messages`, #site-app-export):
	// one JSON object a line, narrowed by site, conversation and when this
	// browser first read a line.
	section("the export: JSON lines another program can read");
	{
		message_store s;
		site_thread a; a.id = "/t/1/"; a.title = "Ana"; a.last = site_time::resolve("9:00 AM", k_read);
		site_thread b; b.id = "/t/2/"; b.title = "Ben"; b.last = site_time::resolve("Yesterday", k_read);
		s.take_threads("messenger", { b, a });
		site_line old_line = line("m1", "hello \"there\"\nsecond line", "Yesterday");
		old_line.first_seen = QDateTime(QDate(2026, 12, 1), QTime(10, 0), QTimeZone::UTC);
		site_line new_line = line("m2", "fresh", "9:00 AM");
		new_line.outgoing = true;
		new_line.first_seen = QDateTime(QDate(2026, 12, 2), QTime(14, 0), QTimeZone::UTC);
		s.take_lines("messenger", "/t/1/", { old_line, new_line });
		s.take_lines("messenger", "/t/2/", { line("m3", "from Ben", "Yesterday") });
		s.take_lines("feed", "f", { line("s1", "a story") });

		const auto parse = [](const QByteArray &out) {
			QList<QJsonObject> objects;
			for (const QByteArray &row : out.split('\n'))
				if (!row.isEmpty())
					objects << QJsonDocument::fromJson(row).object();
			return objects;
		};
		message_store::export_query all;
		const QList<QJsonObject> every = parse(s.export_lines(all));
		check(every.size() == 4, QString("every line kept, one object a line (%1)").arg(every.size()));
		message_store::export_query messenger;
		messenger.site = "messenger";
		const QList<QJsonObject> got = parse(s.export_lines(messenger));
		check(got.size() == 3 && got.value(0).value("thread").toString() == "/t/1/" &&
		          got.value(2).value("thread").toString() == "/t/2/",
		      "one site's, conversations newest first");
		const QJsonObject first = got.value(0);
		check(first.value("text").toString() == "hello \"there\"\nsecond line" &&
		          first.value("title").toString() == "Ana" && first.value("id").toString() == "m1",
		      "a text with quotes and a newline survives, on one line, with its conversation's name");
		check(first.value("when_precision").toString() == "day" &&
		          got.value(1).value("when_precision").toString() == "minute" &&
		          got.value(1).value("out").toBool(),
		      "each time says how exact it is, and which lines were sent");
		message_store::export_query fresh = messenger;
		fresh.seen_since = QDateTime(QDate(2026, 12, 2), QTime(0, 0), QTimeZone::UTC);
		const QList<QJsonObject> since = parse(s.export_lines(fresh));
		// m1 was read before; m3 says no first-read time (the app always
		// gives one), so it cannot be said to be new and is left out.
		check(since.size() == 1 && since.value(0).value("id").toString() == "m2",
		      QString("--since keeps what was first read at or after it (%1)").arg(since.size()));
		message_store::export_query threads = messenger;
		threads.threads_only = true;
		const QList<QJsonObject> heads = parse(s.export_lines(threads));
		check(heads.size() == 2 && heads.value(0).value("title").toString() == "Ana" &&
		          heads.value(0).value("lines").toInt() == 2,
		      "--threads gives one line per conversation, with how many lines are kept");
		message_store::export_query one = messenger;
		one.thread = "/t/2/";
		check(parse(s.export_lines(one)).size() == 1, "--thread narrows to one conversation");
	}

	// **What has not been seen** (reported 2026-12-13): each screenful is
	// one stretch, so a gap is a line not shown beside the one kept before it.
	section("continuity: which lines are known to follow each other");
	{
		message_store s;
		s.take_lines("messenger", "t", { line("a", "1"), line("b", "2"), line("c", "3") });
		s.take_lines("messenger", "t", { line("x", "8"), line("y", "9") });   // shares nothing
		message_store::export_query q;
		q.site = "messenger";
		const auto gaps = [](const message_store &st, const message_store::export_query &qq) {
			QStringList out;
			for (const QByteArray &row : st.export_lines(qq).split('\n'))
				if (!row.isEmpty()) {
					const QJsonObject o = QJsonDocument::fromJson(row).object();
					out << o.value("id").toString() + (o.value("gap_before").toBool() ? "|" : "");
				}
			return out.join(',');
		};
		const QString two_runs = gaps(s, q);
		check(two_runs.count('|') == 2 && two_runs.contains("b,") && two_runs.contains("y"),
		      QString("two screenfuls sharing nothing are two runs, each with a gap before it (%1)")
		        .arg(two_runs));
		message_store::export_query heads = q;
		heads.threads_only = true;
		QJsonObject head = QJsonDocument::fromJson(s.export_lines(heads).split('\n').value(0)).object();
		check(head.value("spans").toInt() == 2 && !head.value("start").toBool(),
		      QString("the conversation says how many runs, and no start (%1)").arg(head.value("spans").toInt()));

		// Read back from the file: the kept order is not a screenful, and
		// must not make the two runs one.
		message_store back;
		back.from_json(s.to_json());
		check(gaps(back, q) == two_runs, QString("read back, the same gaps (%1)").arg(gaps(back, q)));

		// A screenful bridging them joins the runs; the start, once reached, closes the first gap.
		const QStringList order = [&] {
			QStringList ids;
			for (const site_line &l : s.lines("messenger", "t"))
				ids << l.id;
			return ids;
		}();
		const int at = int(order.indexOf("x"));
		if (at > 0)
			s.take_lines("messenger", "t", { line(qPrintable(order.at(at - 1)), ""), line("x", "8") });
		s.mark_start("messenger", "t");
		head = QJsonDocument::fromJson(s.export_lines(heads).split('\n').value(0)).object();
		check(at > 0 && head.value("spans").toInt() == 1 && head.value("start").toBool() &&
		          !gaps(s, q).contains('|'),
		      QString("a screenful across the gap and the start reached: one run, no gaps (%1)")
		        .arg(gaps(s, q)));
		message_store again;
		again.from_json(s.to_json());
		check(!gaps(again, q).contains('|'), "and that, too, survives the file");

		// A message missing from a later screenful: not drawn yet, or deleted.
		message_store whole;
		whole.take_lines("messenger", "t", { line("a", "1"), line("b", "2"), line("c", "3"), line("d", "4") });
		whole.mark_start("messenger", "t");
		whole.take_lines("messenger", "t", { line("a", "1"), line("d", "4") });
		check(!gaps(whole, q).contains('|') && whole.whole_before("messenger", "t", { "d" }),
		      QString("a screenful without two lines known to be there makes no hole (%1)").arg(gaps(whole, q)));
		// What an earlier build wrote for the same.
		QByteArray marked = whole.to_json();
		marked.replace("\"after\":\"c\"", "\"after\":\"a\"");
		message_store old;
		old.from_json(marked);
		check(marked.contains("\"after\":\"a\"") && !gaps(old, q).contains('|'),
		      QString("nor does one kept with that mark (%1)").arg(gaps(old, q)));
		// And a real one is still one: the line before it unknown.
		whole.take_lines("messenger", "t", { line("y", "8"), line("z", "9") });
		check(gaps(whole, q).count('|') == 1, QString("lines sharing nothing still have one (%1)").arg(gaps(whole, q)));
	}

	section("when a message was sent, from its id");
	{
		const qint64 ms = 1765888610123;   // 2025-12-16 12:36:50 UTC
		const QString sent = QStringLiteral("msgr.%1").arg(quint64(ms) << 22 | 0x2aaaaa);
		const QString call = QStringLiteral("msgr.%1").arg((quint64(ms) << 22) / 1000 + 1);
		check(sent.size() == 24 && call.size() == 21, "a message's has 19 digits and a call's 16");
		const auto at = [](const QString &id) { return messenger_app::sent_at(id); };
		check(at(sent).when.toSecsSinceEpoch() == ms / 1000 && !at(sent).began, "read to the second");
		check(qAbs(at(call).when.toSecsSinceEpoch() - ms / 1000) <= 1 && at(call).began, "a call's is when it began");
		check(!at("mid.100.37").when.isValid() && !at("").when.isValid() && !at("1051464897494441").when.isValid() &&
		      !at("msgr.9223372036854775807").when.isValid() && !at("xmsgr1" + sent.mid(5)).when.isValid(),
		      "any other id, and one that says a time no message has, says nothing");

		// Over what the page prints, in what is kept already, and out again.
		message_store s;
		s.set_time_ordered("messenger", true);
		site_line l = line(qPrintable(sent), "hi");
		l.when = { QDateTime::fromMSecsSinceEpoch(ms + 3 * 60000), site_time::precision::rough };
		s.take_lines("messenger", "t", { l });
		messenger_app app(&s, QUrl("https://www.facebook.com/messages/"));
		check(s.lines("messenger", "t").first().when.when.toSecsSinceEpoch() == ms / 1000, "a kept line takes it");
		message_store::export_query q;
		QJsonObject o = QJsonDocument::fromJson(s.export_lines(q).split('\n').value(0)).object();
		check(o.value("when_precision") == "exact" && o.value("when") == "2025-12-16T12:36:50Z", "told as exact: " + o.value("when").toString());
		l.when = { QDateTime::fromMSecsSinceEpoch(ms + 60000), site_time::precision::minute };
		s.take_lines("messenger", "t", { l });
		check(s.lines("messenger", "t").first().when.when.toSecsSinceEpoch() == ms / 1000, "and a minute read later does not move it");
		site_line gone = line(qPrintable(QStringLiteral("msgr.%1").arg(quint64(ms + 600000) << 22)), "Ben deleted a message");
		gone.when = { QDateTime::fromMSecsSinceEpoch(ms - 60000), site_time::precision::minute };
		message_store del;
		messenger_app its(&del, QUrl("https://www.facebook.com/messages/"));
		del.take_lines("messenger", "t", { gone });
		check(del.lines("messenger", "t").first().when.when == gone.when.when,
		      "a deleted message's id says when it was deleted, and its time stays the sending's");
		s.take_lines("messenger", "t", { line(qPrintable(call), "call") });
		const QList<QByteArray> rows = s.export_lines(q).split('\n');
		check(rows.value(0).contains("\"when_is\":\"began\"") || rows.value(1).contains("\"when_is\":\"began\""),
		      "a call says its time is when it began");
		// Two stretches read in the wrong order, with only rough times printed.
		const auto id_at = [](qint64 t) { return QStringLiteral("msgr.%1").arg(quint64(t) << 22); };
		message_store two;
		messenger_app over(&two, QUrl("https://www.facebook.com/messages/"));
		two.take_lines("messenger", "t", { line(qPrintable(id_at(ms + 3600000)), "late"), line(qPrintable(id_at(ms + 3660000)), "later") });
		two.take_lines("messenger", "t", { line(qPrintable(id_at(ms)), "early"), line(qPrintable(id_at(ms + 60000)), "next") });
		QStringList words;
		for (const site_line &k : two.lines("messenger", "t"))
			words << k.text;
		check(words == QStringList({ "early", "next", "late", "later" }), "and stretches stand in the order they were sent: " + words.join(','));
	}

	section("what is kept whole is not asked for again");
	{
		message_store s;
		s.take_lines("messenger", "t", { line("a", "1"), line("b", "2"), line("c", "3") });
		check(!s.whole_before("messenger", "t", { "c" }), "with the start unknown, it is asked for");
		s.mark_start("messenger", "t");
		check(s.whole_before("messenger", "t", { "c" }) && s.whole_before("messenger", "t", { "b", "c" }),
		      "kept from the start on, nothing before what is shown is asked for");
		check(!s.whole_before("messenger", "t", { "z" }) && !s.whole_before("messenger", "t", {}) &&
		          !s.whole_before("messenger", "u", { "a" }),
		      "nothing kept among what is shown: it is");
		// Newer lines, sharing none with what was kept.
		s.take_lines("messenger", "t", { line("x", "8"), line("y", "9") });
		check(!s.whole_before("messenger", "t", { "x", "y" }), "nor does a gap before what is shown pass for whole");
		check(s.whole_before("messenger", "t", { "b", "x", "y" }),
		      "until the reading has gone back over the gap");
	}

	section("how often Facebook is asked");
	{
		QTemporaryDir dir;
		const QString file = dir.filePath("asks");
		const QDateTime now = QDateTime::currentDateTimeUtc();
		messenger_pace p;
		p.per_hour = 3;
		p.keep_in(file);
		check(p.may_ask(now), "a first ask may be made");
		p.asked(now.addSecs(-1800));
		p.asked(now.addSecs(-600));
		check(p.may_ask(now), "two of three in the hour, and a third may");
		p.asked(now);
		check(!p.may_ask(now) && p.free_at(now).toSecsSinceEpoch() == now.addSecs(1800).toSecsSinceEpoch(),
		      QString("a fourth waits until the first is an hour old (%1)").arg(p.free_at(now).toString()));
		messenger_pace again;
		again.per_hour = 3;
		again.keep_in(file);
		check(!again.may_ask(now) && again.in_the_hour(now) == 3, "and starting again does not start the hour again");
		check(again.may_ask(now.addSecs(1801)), "an hour after the first, it may");
		const messenger_pace own;
		bool within = true, differ = false;
		const int first = own.delay_ms();
		for (int i = 0; i < 200; ++i) {
			const int d = own.delay_ms();
			within = within && d >= 10000 && d < 25000;
			differ = differ || d != first;
		}
		check(within && differ, "the pause between two asks is ten to twenty-five seconds, never the same");
	}

	section("what a page sends is bounded");
	{
		message_store s;
		site_line big = line("id", "");
		big.text = QString(message_store::k_text_max * 2, QLatin1Char('x'));
		big.id   = QString(message_store::k_field_max * 3, QLatin1Char('i'));
		s.take_lines("m", "t", { big });
		const site_line kept = s.lines("m", "t").value(0);
		check(kept.text.size() == message_store::k_text_max &&
		          kept.id.size() == message_store::k_field_max,
		      "a text and an id are cut to their caps");
		QList<site_thread> flood;
		for (int i = 0; i < message_store::k_threads_max + 50; ++i) {
			site_thread t;
			t.id = QString::number(i);
			flood << t;
		}
		s.take_threads("flood", flood);
		check(s.threads("flood").size() == message_store::k_threads_max,
		      QString("a flood of conversations stops at %1").arg(message_store::k_threads_max));
		check(s.take_lines("", "t", { line("a", "x") }) == 0 &&
		          s.take_lines("m", "", { line("a", "x") }) == 0,
		      "a line with no site or no conversation is refused");
	}

	section("the feed: stories out of the page's own answers");
	{
		const qint64 t0 = QDateTime(QDate(2026, 12, 2), QTime(9, 0)).toSecsSinceEpoch();
		// A streamed answer: the first document carries the first edge
		// inside viewer.news_feed, later lines one edge each, then the page
		// info and a deferred piece that is not a story at all.
		const QString first = QString(R"({"data":{"viewer":{"news_feed":{"edges":[%1]}}}})")
		                        .arg(edge(story("1", t0, "Ana", "morning")));
		const QString answer = QStringList{
			first,
			QString(R"({"label":"x","path":["viewer"],"data":%1})")
			  .arg(edge(story("2", t0 + 3600, "Bo", "noon"))),
			QString(R"({"label":"x","data":%1})").arg(edge(story("3", t0 + 1800, "Shop", "buy", true))),
			QStringLiteral(R"({"label":"x","data":{"page_info":{"end_cursor":"c"}}})"),
			QStringLiteral(R"({"label":"y","data":{"dubbed_track_mapping":[]}})"),
			QStringLiteral("{not json"),
		}.join('\n');
		const QList<feed_story> got = feed_app::stories_in(answer);
		check(got.size() == 3, QString("three story edges, the broken line skipped (%1)").arg(got.size()));
		const feed_story a = got.value(0);
		check(a.id == "1" && a.author == "Ana" && a.text == "morning" && a.created == t0 &&
		          a.link == "https://www.facebook.com/x/posts/1" && !a.sponsored,
		      "id, author, words, time and link read off a story");
		check(got.value(2).sponsored && !got.value(1).sponsored,
		      "the ad is the one carrying sponsored_data, and only it");
		check(feed_app::stories_in("for (;;);" + first).size() == 1,
		      "the page's anti-JSON-hijacking prefix is taken off");
		// The first screen, served inline, nests the same edges deep inside
		// the page's own bootstrap arrays.
		const QString inline_data =
		  QString(R"({"require":[["ScheduledServerJS","handle",null,[{"__bbox":{"result":%1}}]]]})")
		    .arg(first);
		check(feed_app::stories_in(inline_data).size() == 1,
		      "a story found inside the inline bootstrap data");

		// A shared post, photos, and an outside link behind the click tracker.
		QJsonObject rich = QJsonDocument::fromJson(story("9", t0, "Cy", "look").toUtf8()).object();
		rich.insert("attached_story", QJsonDocument::fromJson(
		  R"({"actors":[{"name":"Di"}],"message":{"text":"orig"}})").object());
		rich.insert("attachments", QJsonDocument::fromJson(R"([{"styles":{"attachment":{)"
		  R"("url":"https://l.facebook.com/l.php?u=https%3A%2F%2Fexample.org%2Fa&h=z",)"
		  R"("all_subattachments":{"nodes":[{"media":{"__typename":"Photo"}},)"
		  R"({"media":{"__typename":"Photo"}}]}}}}])").array());
		rich.insert("permalink_url", "javascript:alert(1)");
		const feed_story r = feed_app::stories_in(edge(line_of(rich))).value(0);
		check(r.shared == "Di: orig" && r.photos == 2 && r.outside == "https://example.org/a",
		      QString("a share, two photos, and the link unwrapped (%1 / %2 / %3)")
		        .arg(r.shared).arg(r.photos).arg(r.outside));
		check(r.link.isEmpty(), "a permalink that is not a web address is not kept");
		check(feed_app::line_text(r) == QString("look\nShared — Di: orig"),
		      "the line's words are the post's and the share's");
		const QJsonObject rx = feed_app::extra_of(r);
		check(rx.value("photos").toInt() == 2 &&
		        rx.value("link").toObject().value("url").toString() == "https://example.org/a",
		      "the photos and the link go with it, beside the words");
		// **A photo's own page is not a link** (2026-12-14: every photo post
		// drew an empty link box over its picture): the attachment's address
		// is the photo on Facebook.
		QJsonObject photo = QJsonDocument::fromJson(story("11", t0, "Fa", "sun").toUtf8()).object();
		photo.insert("attachments", QJsonDocument::fromJson(R"([{"styles":{"attachment":{)"
		  R"("url":"https://www.facebook.com/photo.php?fbid=1&set=a.2",)"
		  R"("media":{"__typename":"Photo"}}}}])").array());
		const feed_story ph = feed_app::stories_in(edge(line_of(photo))).value(0);
		check(ph.photos == 1 && ph.outside.isEmpty() && !feed_app::extra_of(ph).contains("link"),
		      QString("a photo post's own page is not taken as its link (%1)").arg(ph.outside));

		// **A whole story** (#site-app-feed-whole), every part where the
		// measured answers keep it.
		QJsonObject whole = QJsonDocument::fromJson(story("10", t0, "Ed", "see").toUtf8()).object();
		whole.insert("attachments", QJsonDocument::fromJson(R"([)"
		  R"({"styles":{"attachment":{"all_subattachments":{"nodes":[)"
		  R"({"media":{"__typename":"Photo","image":{"uri":"https://scontent.xx.fbcdn.net/t1.jpg","width":300,"height":200},)"
		  R"("viewer_image":{"uri":"https://scontent.xx.fbcdn.net/b1.jpg","width":1200,"height":800}}},)"
		  R"({"media":{"__typename":"Photo","image":{"uri":"javascript:x"},"viewer_image":{"uri":"https://scontent.xx.fbcdn.net/b2.jpg"}}}]}}}},)"
		  R"({"media":{"__typename":"Video","preferred_thumbnail":{"image":{"uri":"https://scontent.xx.fbcdn.net/v.jpg"}},)"
		  R"("url":"https://www.facebook.com/v/1","videoDeliveryResponseFragment":{"videoDeliveryResponseResult":)"
		  R"({"progressive_urls":[{"progressive_url":"https://video.xx.fbcdn.net/sd.mp4","metadata":{"quality":"SD"}},)"
		  R"({"progressive_url":"https://video.xx.fbcdn.net/hd.mp4","metadata":{"quality":"HD"}}]}}},"styles":{"attachment":{}}},)"
		  R"({"source":{"text":"example.org"},"styles":{"attachment":{"title_with_entities":{"text":"A headline"},)"
		  R"("media":{"__typename":"GenericAttachmentMedia","large_share_image":{"uri":"https://external.xx.fbcdn.net/s.jpg"}},)"
		  R"("story_attachment_link_renderer":{"attachment":{"web_link":{"url":"https://l.facebook.com/l.php?u=https%3A%2F%2Fexample.org%2Fnews"}}}}}})"
		  R"(])").array());
		QJsonObject sections = whole.value("comet_sections").toObject();
		sections.insert("context_layout", QJsonDocument::fromJson(
		  R"({"story":{"comet_sections":{"title":{"story":{"to":{"__typename":"Group","name":"Allotments"}}}}}})").object());
		QJsonObject feedback = sections.value("feedback").toObject();
		feedback = QJsonDocument::fromJson(R"({"story":{"story_ufi_container":{"story":{"sponsored_data":null,)"
		  R"("feedback_context":{"interesting_top_level_comments":[{"comment":{"author":{"name":"Fi"},"body":{"text":"Lovely"}}}],)"
		  R"("feedback_target_with_context":{"comment_rendering_instance":{"comments":{"total_count":4}},)"
		  R"("comet_ufi_summary_and_actions_renderer":{"feedback":{"adaptive_ufi_action_renderers":[)"
		  R"({"feedback":{"reaction_count":{"count":12},"share_count":{"count":1}}}]}}}}}}}})").object();
		sections.insert("feedback", feedback);
		whole.insert("comet_sections", sections);
		const feed_story w = feed_app::stories_in(edge(line_of(whole))).value(0);
		check(w.pictures.size() == 2 && w.pictures.value(0).thumb.endsWith("/t1.jpg") &&
		        w.pictures.value(0).big.endsWith("/b1.jpg") && w.pictures.value(0).width == 1200 &&
		        w.pictures.value(1).thumb.endsWith("/b2.jpg"),
		      QString("two pictures, each with the feed's size and the largest; a script address "
		              "is no picture (%1)").arg(w.pictures.size()));
		check(w.video_thumb.endsWith("/v.jpg") && w.video_play.endsWith("/hd.mp4") &&
		        w.video_page == "https://www.facebook.com/v/1",
		      QString("a video's still, its HD file before its SD one, and its page (%1)").arg(w.video_play));
		check(w.outside == "https://example.org/news" && w.link_title == "A headline" &&
		        w.link_domain == "example.org" && w.link_image.endsWith("/s.jpg"),
		      QString("a link unwrapped, with its headline, its site and its picture (%1)").arg(w.outside));
		check(w.to == "Allotments" && w.to_kind == "Group", "posted in a group, and which");
		check(w.reactions == 12 && w.comments == 4 && w.shares == 1 && w.top_comment == "Fi: Lovely",
		      QString("the counts under it and the comment the page picked (%1 %2 %3)")
		        .arg(w.reactions).arg(w.comments).arg(w.shares));
		check(r.reactions == -1 && r.comments == -1, "and counts that were not said stay unsaid");
		// Through the store's file and back.
		message_store keep;
		site_line kl;
		kl.id = "10";
		kl.text = feed_app::line_text(w);
		kl.extra = feed_app::extra_of(w);
		kl.when.when = QDateTime::fromSecsSinceEpoch(t0);
		kl.when.how = site_time::precision::minute;
		keep.take_lines("feed", "all", { kl });
		message_store reread;
		reread.from_json(keep.to_json());
		check(reread.lines("feed", "all").value(0).extra == kl.extra &&
		        kl.extra.value("pics").toArray().size() == 2,
		      "the whole of it survives the store's file");
		site_line huge = kl;
		huge.id = "11";
		huge.extra.insert("pad", QString(message_store::k_extra_max, QLatin1Char('x')));
		keep.take_lines("feed", "all", { huge });
		check(keep.lines("feed", "all").last().extra.isEmpty(), "past the bound, the extra is dropped whole");

		// **A story's comments** (#site-app-feed-comments), shaped as the
		// measured CommentListComponentsRootQuery answer: edges whose node
		// is a Comment, a reply nested as depth 1.
		{
			const QString answer = QStringLiteral(
			  R"({"data":{"node":{"comment_rendering_instance_for_feed_location":{"comments":{)"
			  R"("page_info":{"has_next_page":true},"total_count":3,"edges":[)"
			  R"({"cursor":null,"node":{"__typename":"Comment","id":"c1","created_time":%1,"depth":0,)"
			  R"("author":{"name":"Fi"},"body":{"text":"Lovely"},"feedback":{"replies_fields":{"total_count":2}}}},)"
			  R"({"cursor":null,"node":{"__typename":"Comment","id":"c2","created_time":%2,"depth":1,)"
			  R"("author":{"name":"Gu"},"body":{"text":"Agreed"}}},)"
			  R"({"cursor":null,"node":{"__typename":"Comment","id":"","created_time":%2,)"
			  R"("author":{"name":"Hu"},"body":{"text":"no id"}}}]}}}}})")
			  .arg(t0 + 60).arg(t0 + 120);
			const QList<feed_comment> got = feed_app::comments_in(answer);
			check(got.size() == 2 && got[0].author == "Fi" && got[0].text == "Lovely" && got[0].replies == 2 &&
			        got[1].depth == 1 && got[1].created == t0 + 120,
			      QString("comments read with author, words, time, depth and replies; one with no id left out (%1)")
			        .arg(got.size()));
			message_store cs;
			feed_app cf(&cs);
			cf.take(QJsonObject{ { "kind", "graphql" }, { "source", "story" }, { "story", "9" }, { "text", answer } },
			        QDateTime::fromSecsSinceEpoch(t0 + 600));
			const QList<site_line> kept = cs.lines("feed", feed_app::comments_of("9"));
			check(kept.size() == 2 && kept[1].extra.value("depth").toInt() == 1 &&
			        cs.lines("feed", "all").isEmpty() && cs.lines("feed", "story").isEmpty(),
			      "kept as the story's own conversation, and nowhere among the sources");

			// **A reply, asked for on its own** (2026-12-04), shaped as the
			// measured Depth1CommentsListPaginationQuery answer: it names its
			// comment, and the pane puts it under that one, not by its time.
			const QString reply = QStringLiteral(
			  R"({"data":{"node":{"replies_connection":{"edges":[)"
			  R"({"node":{"__typename":"Comment","id":"r1","created_time":%1,"depth":1,)"
			  R"("comment_direct_parent":{"id":"c1"},"author":{"name":"Io"},"body":{"text":"Yes"}}}]}}}})")
			  .arg(t0 + 900);
			const QList<feed_comment> r = feed_app::comments_in(reply);
			check(r.size() == 1 && r[0].parent == "c1" && r[0].depth == 1, "a reply read with the comment it answers");
			cf.take(QJsonObject{ { "kind", "graphql" }, { "source", "story" }, { "story", "9" }, { "text", reply } },
			        QDateTime::fromSecsSinceEpoch(t0 + 1000));
			QList<site_line> all = cs.lines("feed", feed_app::comments_of("9"));
			site_line late;
			late.id = "c3";
			late.sender = "Jo";
			late.text = "later";
			late.when.when = QDateTime::fromSecsSinceEpoch(t0 + 950);
			all << late;
			QStringList order;
			for (const site_line &l : feed_app::threaded(all))
				order << l.id;
			check(all.size() == 4 && order.join(',') == "c1,r1,c2,c3",
			      QString("each comment followed by its replies, the rest in order (%1)").arg(order.join(',')));
			QList<site_line> ring = all.mid(0, 2);
			ring[0].extra.insert("parent", "c2");
			ring[1].extra.insert("parent", "c1");
			check(feed_app::threaded(ring).size() == 2, "replies naming each other are all kept");
		}

		// Into the store: ads left out, Home never kept, oldest first.
		message_store st;
		feed_app feed(&st);
		const QDateTime read_at = QDateTime::fromSecsSinceEpoch(t0 + 7200);
		feed.take(QJsonObject{ { "kind", "graphql" }, { "source", "friends" }, { "text", answer } },
		          read_at);
		feed.take(QJsonObject{ { "kind", "graphql" }, { "source", "home" }, { "text", answer } },
		          read_at);
		const QList<site_line> kept = st.lines("feed", "friends");
		check(kept.size() == 2 && kept.value(0).id == "1" && kept.value(1).id == "2",
		      QString("two stories kept for Friends, oldest first, the ad not among them (%1)")
		        .arg(kept.size()));
		check(feed.ads_dropped() == 1, "and the ad counted");
		check(st.lines("feed", "home").isEmpty(), "Home, ranked and ad-laden, is never kept");
		check(kept.value(1).when.when.toSecsSinceEpoch() == t0 + 3600 &&
		          kept.value(1).when.how == precision::minute && kept.value(1).sender == "Bo",
		      "a story's time is the page's own, exactly");
		feed.take(QJsonObject{ { "kind", "graphql" }, { "source", "friends" }, { "text", answer } },
		          read_at);
		check(st.lines("feed", "friends").size() == 2, "the same answer twice adds nothing");

		message_store back;
		check(back.from_json(st.to_json()) &&
		          back.lines("feed", "friends").value(0).link == "https://www.facebook.com/x/posts/1",
		      "a story's link survives the store's round trip");
		message_store plain;
		plain.take_lines("m", "t", { line("a", "x", "7:02 AM") });
		check(!plain.to_json().contains("\"link\""), "a line with no link writes no link key");

		// Kept newest: the oldest go first, the order of the rest untouched.
		QList<site_line> many;
		for (int i = 0; i < 10; ++i) {
			site_line l;
			l.id = QString::number(i);
			l.when.when = QDateTime::fromSecsSinceEpoch(t0 + i * 60);
			l.when.how = precision::minute;
			many << l;
		}
		message_store trim;
		trim.take_lines("feed", "all", many);
		trim.keep_newest("feed", "all", 4);
		QStringList left;
		for (const site_line &l : trim.lines("feed", "all"))
			left << l.id;
		check(left.join(',') == "6,7,8,9",
		      "keep_newest lets the six oldest of ten go");
	}

	section("the feed: the skeletons of the real answers, where kept");
	{
		// evidence/feed is the measured run's corpus (gitignored, on the
		// machine that captured it): every string a shape, every path real.
		const QDir corpus(QString::fromUtf8(HYDRA_SRC_DIR "/../evidence/feed"));
		const QStringList files = corpus.entryList({ "*.json" }, QDir::Files, QDir::Name);
		if (files.isEmpty()) {
			std::printf("  skip  no evidence/feed here\n");
		} else {
			QHash<QString, int> stories, ads;
			// No link check: a skeleton's address is its shape, "aaaaa://...",
			// which is rightly no web address.
			int no_id = 0, no_time = 0, no_author = 0, ads_timed = 0;
			int with_pics = 0, pics = 0, with_video = 0, playable = 0, titled = 0, counted = 0,
			    in_group = 0, photos_said = 0;
			for (const QString &name : files) {
				QFile f(corpus.filePath(name));
				if (!f.open(QIODevice::ReadOnly))
					continue;
				const QJsonArray docs = QJsonDocument::fromJson(f.readAll()).object()
				                          .value("documents").toArray();
				QStringList lines;
				for (const QJsonValue &d : docs)
					lines << QString::fromUtf8(QJsonDocument(d.toObject()).toJson(QJsonDocument::Compact));
				const QString page = name.section('-', 0, 0);
				// A skeleton's addresses are shapes, "aaaaa://...": given a
				// web scheme, every path the reading takes is exercised.
				for (const feed_story &s : feed_app::stories_in(
				       lines.join('\n').replace(QStringLiteral("aaaaa://"), QStringLiteral("https://")))) {
					stories[page]++;
					ads[page] += s.sponsored;
					no_id += s.id.isEmpty();
					if (s.sponsored)
						ads_timed += s.created > 0;
					else
						no_time += s.created <= 0;
					no_author += s.author.isEmpty();
					if (s.sponsored)
						continue;
					with_pics += !s.pictures.isEmpty();
					pics += int(s.pictures.size());
					photos_said += s.photos;
					with_video += !s.video_thumb.isEmpty();
					playable += !s.video_play.isEmpty();
					titled += !s.link_title.isEmpty();
					counted += s.reactions >= 0 && s.comments >= 0;
					in_group += !s.to.isEmpty();
				}
			}
			int total = 0, total_ads = 0;
			for (auto it = stories.cbegin(); it != stories.cend(); ++it) {
				total += it.value();
				total_ads += ads.value(it.key());
			}
			// The counts the measured run's own reading of the corpus gave.
			check(total == 237 && total_ads == 40,
			      QString("237 stories and 40 ads in %1 files (%2, %3)")
			        .arg(files.size()).arg(total).arg(total_ads));
			check(ads.value("favorites") == 0 && stories.value("favorites") == 64,
			      QString("Favorites: 64 stories, no ad (%1, %2)")
			        .arg(stories.value("favorites")).arg(ads.value("favorites")));
			check(ads.value("friends") == 12 && ads.value("all") == 13,
			      QString("Friends 12 ads, Everything 13 (%1, %2)")
			        .arg(ads.value("friends")).arg(ads.value("all")));
			check(!no_id && !no_time && !no_author,
			      QString("every story not an ad has an id, a time and an author (%1 %2 %3 missing)")
			        .arg(no_id).arg(no_time).arg(no_author));
			// The second marker: an ad has no creation_time, and a story
			// with none is never kept -- so an ad that lost sponsored_data
			// would still be left out.
			check(ads_timed == 0, QString("no ad carries a creation time (%1 do)").arg(ads_timed));
			// What makes them whole. A skeleton's address is a shape, not a
			// web address, so its pictures are counted by what was found,
			// and the floor is what the corpus measured (2026-12-03).
			std::printf("  --    of 197: %d with pictures (%d of %d photos said), %d videos with a "
			            "still, %d playable, %d links titled, %d counted, %d in a group or page\n",
			            with_pics, pics, photos_said, with_video, playable, titled, counted, in_group);
			check(counted == 197, QString("every story's counts are read (%1 of 197)").arg(counted));
			check(photos_said > 0 && pics == photos_said,
			      QString("every photo a story says it has is found, with its address (%1 of %2)")
			        .arg(pics).arg(photos_said));
			check(with_video >= 20 && playable == with_video,
			      QString("every video found has a still and a file to play (%1, %2)")
			        .arg(with_video).arg(playable));
			check(titled >= 30, QString("links carry their headline (%1)").arg(titled));
			check(in_group >= 30, QString("the stories posted in a group or page say where (%1)").arg(in_group));
		}
	}

	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
