// The site apps' data half, with no page: what a printed time means, and how
// screenfuls of a conversation merge into one.
//
// The times are the ones the session that read Messenger and Facebook through
// this browser met (project.md, *Planned: noisy sites as clean apps*): a bare
// clock for today, "Yesterday", a weekday for this week, a full date with the
// narrow no-break space Facebook puts before PM, and the feed's "3h".
#include "box_crypto.h"
#include "credential_store.h"
#include "message_store.h"
#include "site_time.h"

#include <QCoreApplication>
#include <QFile>
#include <QSignalSpy>
#include <QStandardPaths>
#include <cstdio>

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

	section("kept on disk, the key in the keyring");
	if (!credential_store::available() || !box_crypto::available() ||
	    qgetenv("HYDRA_SECRET_KIND").isEmpty()) {
		// Never against the person's own keyring item: only under the suite's
		// own kind, which `make test` sets.
		std::printf("--   skipped: no Secret Service, no libsodium, or no "
		            "HYDRA_SECRET_KIND to keep it apart\n");
	} else {
		QStandardPaths::setTestModeEnabled(true);
		message_store s;
		s.take_lines("m", "100", { line("a", "kept", "Mon 2:01 PM") });
		QString why;
		check(s.save_to_disk(&why), QString("written (%1)").arg(why));
		QFile f(message_store::file_path());
		check(f.open(QIODevice::ReadOnly) && !f.readAll().contains("kept"),
		      "and nothing of it readable in the file");
		message_store back;
		check(back.load_from_disk(&why) && back.lines("m", "100").value(0).text == "kept",
		      QString("a fresh store reads it back with the keyring's key (%1)").arg(why));
		back.forget_all();
		QByteArray left;
		check(!QFile::exists(message_store::file_path()) &&
		          !credential_store::load_named("site-app-store", &left),
		      "forgetting takes the file and the key");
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

	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
