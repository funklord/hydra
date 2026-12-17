// A site app end to end, through the real engine, against a local fixture.
//
// The hidden page loads test/fixture/site_app/messenger.html -- a stand-in
// shaped after what was recorded about Messenger's page -- with the capture
// script and the resource diet; the store fills from what the script posts.
// Checked: conversations and lines arrive, screenfuls merge as the list is
// scrolled back, times end on the right days, emoji come back as characters,
// and the page never asked for the images, font or video it names -- with a
// plain view of the same page as the control that does ask for them.
//
// What this cannot check is that the real Messenger still looks like this.
// That needs a logged-in page (project.md, *Site apps*).
#include "message_store.h"
#include "messenger_window.h"
#include "site_pictures.h"
#include "messenger_watch.h"
#include "messenger_app.h"
#include "messenger_download.h"
#include "messenger_fetch.h"
#include "messenger_cards.h"
#include "policy_engine.h"
#include "qtwebengine_factory.h"
#include "request_filter.h"
#include "site_app.h"
#include "web_view_backend.h"

#include <QApplication>
#include <QDialog>
#include <QMenu>
#include <QBuffer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QDate>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QLabel>
#include <QListWidget>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QMutex>
#include <QProcess>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QWidget>
#include <cstdio>
#include <functional>

#ifndef HYDRA_SRC_DIR
#define HYDRA_SRC_DIR "../src"
#endif

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const QString &w) {
	if (ok) { ++g_pass; std::printf("  ok    %s\n", qPrintable(w)); }
	else    { ++g_fail; std::printf("  FAIL  %s\n", qPrintable(w)); }
}
static void section(const char *n) { std::printf("\n== %s ==\n", n); }
static void spin(int ms) {
	QEventLoop l;
	QTimer::singleShot(ms, &l, &QEventLoop::quit);
	l.exec();
}
static bool wait_for(const std::function<bool()> &done, int ms) {
	for (int waited = 0; waited < ms; waited += 100) {
		if (done())
			return true;
		spin(100);
	}
	return done();
}

// Serves the fixture for every /messages/ path and answers 404 to anything
// else, writing down every path it was asked for.
class fixture_site : public QTcpServer {
public:
	QByteArray  page;
	QStringList asked;         // by the page: Chromium's own asks
	QStringList hydra_asked;   // by Hydra itself, which is not a browser
	QStringList page_fetched;  // by the page's own fetch(), with its session
	QByteArray  picture;       // served at /avatar/ana.png

protected:
	void incomingConnection(qintptr fd) override {
		auto *s = new QTcpSocket(this);
		s->setSocketDescriptor(fd);
		connect(s, &QTcpSocket::readyRead, s, [this, s] {
			const QByteArray head = s->readAll();
			const QByteArray path = head.split(' ').value(1);
			// The page's fetch() of a picture (Sec-Fetch-Dest: empty) is
			// not an image load, which is what the diet refuses.
			(!head.contains("Chrome/")                 ? hydra_asked
			 : head.contains("Sec-Fetch-Dest: empty") ? page_fetched
			                                           : asked) << QString::fromUtf8(path);
			if ((path == "/avatar/ana.png" || path == "/sticker/squirrel.png" || path == "/theme/leaves.png") &&
			    !picture.isEmpty())
				s->write("HTTP/1.1 200 OK\r\nContent-Type: image/png\r\n"
				         "Content-Length: " + QByteArray::number(picture.size()) +
				         "\r\nConnection: close\r\n\r\n" + picture);
			else if (path.startsWith("/messages/t/999"))   // a conversation that is gone
				s->write("HTTP/1.1 302 Found\r\nLocation: /messages/t/\r\nCache-Control: no-store\r\n"
				         "Content-Length: 0\r\nConnection: close\r\n\r\n");
			else if (path.startsWith("/messages/"))
				// no-store, as Facebook's own pages say: a page loaded
				// again is fetched again, not taken from the cache.
				s->write("HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
				         "Cache-Control: no-store\r\n"
				         "Content-Length: " + QByteArray::number(page.size()) +
				         "\r\nConnection: close\r\n\r\n" + page);
			else
				s->write("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n"
				         "Connection: close\r\n\r\n");
			s->disconnectFromHost();
		});
		connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
	}
};

static int count_asked(const fixture_site &site, const char *prefix) {
	int n = 0;
	for (const QString &p : site.asked)
		if (p.startsWith(QLatin1String(prefix)))
			++n;
	return n;
}

int main(int argc, char **argv) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
	QApplication app(argc, argv);
	// The away checks, run by this binary in a child of its own (below).
	const bool away_only = argc > 1 && qstrcmp(argv[1], "--away") == 0;

	if (!away_only) {
		section("what a Messenger aria-label says, read without a page");
		const auto r = messenger_app::read_label(
		  "Enter, Message sent 7:36 AM by You: hello there");
		check(r.when == "7:36 AM" && r.sender == "You",
		      QString("time and sender out of the label (%1 / %2)").arg(r.when, r.sender));
		const auto in = messenger_app::read_label("Message sent Mon 2:01 PM by Ana Lind: hi: you");
		check(in.when == "Mon 2:01 PM" && in.sender == "Ana Lind",
		      QString("an incoming one, with a colon in the text (%1 / %2)").arg(in.when, in.sender));
		{
			// **Unread is what the list shows now** (holder, 2026-12-13): a
			// conversation a drawn list no longer shows loses its mark, and a
			// list of fewer than five rows -- a page half drawn -- clears none.
			message_store us;
			messenger_app ua(&us);
			const auto reading = [&](const QStringList &ids, const QString &bold) {
				QJsonArray items;
				for (const QString &id : ids)
					items.append(QJsonObject{ { "id", id }, { "title", "T" + id }, { "unread", id == bold } });
				ua.take(QJsonObject{ { "kind", "threads" }, { "items", items } }, QDateTime::currentDateTime());
			};
			const auto unread = [&](const QString &id) { return us.thread("messenger", id).unread; };
			reading({ "1", "2", "3", "4", "5", "6" }, "6");
			reading({ "1", "2" }, "");
			const bool kept = unread("6");
			reading({ "1", "2", "3", "4", "5" }, "");
			check(kept && !unread("6") && us.thread("messenger", "6").title == "T6",
			      "an unread mark the list no longer shows goes; a half-drawn list takes none");
		}
		const auto at = messenger_app::read_label("At 9:41 PM, Anna: hello: there");
		check(at.when == "9:41 PM" && at.sender == "Anna" && at.said == "hello: there" && in.said == "hi: you",
		      QString("the other form, and what both quote of the message (%1 / %2 / %3)").arg(at.when, at.sender, at.said));
		check(messenger_app::read_label("Like, 3 reactions").when.isEmpty(),
		      "a label that is not a line's says nothing");
		check(messenger_app::thread_of(QUrl("https://www.facebook.com/messages/t/123456/")) == "123456" &&
		          messenger_app::thread_of(QUrl("https://www.messenger.com/t/abc")) == "abc" &&
		          messenger_app::thread_of(QUrl("https://www.facebook.com/messages/")).isEmpty(),
		      "the conversation id out of both sites' addresses");
		message_store s;
		messenger_app fb(&s);
		check(fb.picture_allowed(QUrl("https://scontent-arn2-1.xx.fbcdn.net/v/t39.30808-1/a.jpg?stp=x")) &&
		          !fb.picture_allowed(QUrl("http://scontent.xx.fbcdn.net/a.jpg")) &&
		          !fb.picture_allowed(QUrl("https://evil.example/fbcdn.net/a.jpg")) &&
		          !fb.picture_allowed(QUrl("https://fbcdn.net.evil.example/a.jpg")) &&
		          !fb.picture_allowed(QUrl("https://user@scontent.xx.fbcdn.net/a.jpg")) &&
		          !fb.picture_allowed(QUrl("file:///etc/passwd")),
		      "a picture is fetched only from the site's image servers, over https");
		check(fb.owns(QUrl("https://www.facebook.com/messages/t/1/")) &&
		          fb.owns(QUrl("https://www.messenger.com/t/1/")) &&
		          !fb.owns(QUrl("https://www.facebook.com/login/?next=x")) &&
		          !fb.owns(QUrl("https://www.facebook.com/checkpoint/1")) &&
		          !fb.owns(QUrl("https://evil.example/messages/t/1/")),
		      "the site is facebook.com and messenger.com, less its login and checkpoint");
	}

	fixture_site site;
	{
		// A person's picture, blue, for Hydra to fetch (#messenger-pictures).
		QImage pic(48, 48, QImage::Format_RGB32);
		pic.fill(QColor(0, 90, 200));
		QBuffer buf(&site.picture);
		buf.open(QIODevice::WriteOnly);
		pic.save(&buf, "PNG");
	}
	QFile f(QString::fromUtf8(HYDRA_SRC_DIR "/../test/fixture/site_app/messenger.html"));
	if (!f.open(QIODevice::ReadOnly) || !site.listen(QHostAddress::LocalHost, 0)) {
		std::printf("no fixture or no port\n");
		return 1;
	}
	site.page = f.readAll();
	const QUrl base(QStringLiteral("http://127.0.0.1:%1/").arg(site.serverPort()));

	policy_engine       policy;
	request_filter      filter(&policy);
	qtwebengine_factory factory(&filter);
	message_store       store;
	messenger_app       messenger(&store, base);
	// Photos written for another program go here, never to the real data
	// directory (#site-app-export).
	QTemporaryDir photo_dir;
	messenger.set_photo_dir(photo_dir.path());
	site_app_host       host(&factory, &messenger);

	if (away_only) {
		section("away, the page goes and is looked at now and then");
		site.page.replace("<video src=\"/media/clip.mp4\" autoplay muted></video>", "");
		message_store kept;
		messenger_app away_app(&kept, base);
		site_app_host away_host(&factory, &away_app);
		// The plan in seconds: gone two seconds after it sleeps, a look
		// every three, let go again a second and a half after a look sleeps.
		const site_app_host::away_plan quick{ 2000, 3000, 1500 };
		int loads = 0;
		away_host.start();
		QObject::connect(away_host.view(), &web_view_backend::load_finished, [&loads](bool) { ++loads; });
		QObject::connect(&away_host, &site_app_host::state_changed, [&away_host](site_app_host::state st) {
			// No view once stopped: stop() says so last.
			std::printf("  --    state %d, discarded %d, checking %d\n", int(st),
			            away_host.view() ? int(away_host.view()->discarded()) : -1,
			            int(away_host.checking()));
		});
		check(wait_for([&] { return kept.threads("messenger").size() == 2; }, 20000),
		      "the page loads and its list is read");
		messenger_window w(&away_host, &away_app, &kept);
		// Announced, by name, only what arrives while nobody looks: Ben Ek
		// was unread before the window opened, and stays unannounced. The
		// watch, not the window, says so: it outlives the window
		// (#site-app-background), and is told only whether anybody looks.
		bool window_open = true;
		messenger_watch watch(&away_host, &away_app, &kept);
		watch.set_looking([&] { return window_open && w.isActiveWindow(); });
		QSignalSpy arrivals(&watch, &messenger_watch::arrived);
		QSignalSpy seen_again(&w, &messenger_window::seen);
		watch.set_notify(true);
		w.set_let_wait(false, quick);
		check(wait_for([&] { return !away_host.awake(); }, site_app_host::k_idle_ms + 4000), "asleep");
		loads = 0;
		spin(3000);
		check(!away_host.view()->discarded(), "not chosen, the page stays however long nobody looks");
		w.set_let_wait(true, quick);   // the window was never activated: in the background
		const bool gone = wait_for([&] { return away_host.view()->discarded(); }, 5000);
		check(gone && loads == 0, QString("chosen, a page in the background goes (%1 loads)").arg(loads));
		// A conversation that arrives while it is gone, seen at the next look.
		site.page.replace("</a>\n</nav>", "</a>\n  <a href=\"/messages/t/300/\"><span>Cai Berg</span>"
		                                  "<span>Hello? &#xB7; now</span>"
		                                  "<span aria-label=\"Unread message\"></span></a>\n</nav>");
		const bool seen = wait_for([&] { return kept.threads("messenger").size() == 3; }, 10000);
		check(seen && loads == 1, QString("a look loads it once and reads what arrived (%1 conversations, "
		                                  "%2 loads)").arg(kept.threads("messenger").size()).arg(loads));
		const bool again = wait_for([&] { return away_host.view()->discarded() && !away_host.checking(); },
		                            site_app_host::k_idle_ms + 1500 + 4000);
		check(again, "and it goes again soon after the look");
		check(arrivals.size() == 1 && arrivals.value(0).value(0).toString() == "300" &&
		        arrivals.value(0).value(1).toString() == "Cai Berg" &&
		        arrivals.value(0).value(2).toString() == "Hello?",
		      QString("what the look found is announced once, with its name and line (%1: %2 / %3)")
		        .arg(arrivals.size())
		        .arg(arrivals.isEmpty() ? QString() : arrivals.value(0).value(1).toString(),
		             arrivals.isEmpty() ? QString() : arrivals.value(0).value(2).toString()));
		const int before = loads;
		w.set_let_wait(false, quick);
		const bool back = wait_for([&] { return away_host.current() == site_app_host::state::reading &&
		                                        !away_host.view()->discarded(); }, 10000);
		check(back && loads == before + 1, QString("turned off, a page that went comes back at once (%1 loads)")
		                                     .arg(loads - before));
		spin(4000);
		check(!away_host.view()->discarded() && loads == before + 1, "and no more looks are taken");
		w.show();
		w.activateWindow();
		const bool active = wait_for([&] { return w.isActiveWindow(); }, 5000);
		check(active && seen_again.size() >= 1, QString("looked at, what was announced is seen (active %1)")
		                                          .arg(int(active)));
		// Looked at, nothing is announced: the person is reading.
		site.page.replace(">Did you get it?", ">Still there?");
		away_host.view()->load(away_app.start_url());
		const bool reread = wait_for([&] {
			return kept.thread("messenger", "200").snippet.startsWith("Still there?");
		}, 10000);
		check(reread, "the page is read again with Ben Ek's new line");
		check(arrivals.size() == 1, QString("and nothing is announced while the window is active (%1)")
		                              .arg(arrivals.size()));

		section("the window closed, the page kept and read now and then");
		// What `main_window::apply_messenger_background` does when the window
		// closes and the person chose it: the page to the list, the watch plan.
		// Ben Ek's, not Ana Lind's: hers draws a photo through a canvas, and
		// leaving a page with one takes this process down in the offscreen
		// platform's in-process GPU thread -- Qt WebEngine's fault, the same
		// one the video is taken out of this child for.
		away_host.command("open", { { "thread", "200" } });
		const bool opened = wait_for([&] { return away_host.page_url().path().endsWith("/t/200/"); }, 15000);
		check(opened, QString("a conversation is open while the window is (%1)")
		                .arg(away_host.page_url().path()));
		w.hide();
		window_open = false;
		away_host.command("list");
		away_host.set_away(quick);
		// The list is `/messages/t/`; a conversation has its id after `t/`.
		const auto on_list = [&] { return messenger_app::thread_of(away_host.page_url()).isEmpty(); };
		const bool listed = wait_for(on_list, 10000);
		check(listed, QString("closed, the page goes back to the list (%1)")
		                .arg(away_host.page_url().path()));
		const int arrivals_before = int(arrivals.size());
		loads = 0;
		check(wait_for([&] { return away_host.view()->discarded(); }, site_app_host::k_idle_ms + 2000 + 4000),
		      "and is let go");
		site.page.replace("</a>\n</nav>", "</a>\n  <a href=\"/messages/t/500/\"><span>Dag Ros</span>"
		                                  "<span>Are you there? &#xB7; now</span>"
		                                  "<span aria-label=\"Unread message\"></span></a>\n</nav>");
		const bool found = wait_for([&] { return kept.threads("messenger").size() == 4; }, 10000);
		check(found && loads >= 1, QString("a look with no window reads what arrived (%1 conversations, %2 loads)")
		                             .arg(kept.threads("messenger").size()).arg(loads));
		check(arrivals.size() == arrivals_before + 1 &&
		        arrivals.last().value(0).toString() == "500" &&
		        arrivals.last().value(1).toString() == "Dag Ros",
		      QString("and it is announced, by name, with no window open (%1 new)")
		        .arg(arrivals.size() - arrivals_before));
		check(on_list(), QString("the look stayed on the list, opening nothing (%1)")
		                   .arg(away_host.page_url().path()));
		check(wait_for([&] { return away_host.view()->discarded() && !away_host.checking(); },
		               site_app_host::k_idle_ms + 1500 + 4000),
		      "and the page goes again after it");

		// **What the real list does while it loads, which is not news**
		// (measured live 2026-12-08: fourteen announced, none a message). Rows
		// surface lower down -- an old unread conversation the first read did
		// not have -- and a row's line is read again different, its time not.
		site.page.replace("</a>\n</nav>", "</a>\n  <a href=\"/messages/t/600/\"><span>Eva Sund</span>"
		                                  "<span>an old one &#xB7; Sep 1</span>"
		                                  "<span aria-label=\"Unread message\"></span></a>\n</nav>");
		site.page.replace(">Still there?", ">Still there, then?");
		const int quiet_before = int(arrivals.size());
		const bool surfaced = wait_for([&] {
			return kept.threads("messenger").size() == 5 &&
			       kept.thread("messenger", "200").snippet.startsWith("Still there, then?") &&
			       kept.thread("messenger", "200").unread;
		}, 10000);
		spin(500);
		check(surfaced && arrivals.size() == quiet_before,
		      QString("an old row surfacing and a line redrawn are not announced (%1 conversations, %2 new)")
		        .arg(kept.threads("messenger").size()).arg(arrivals.size() - quiet_before));
		check(wait_for([&] { return away_host.view()->discarded() && !away_host.checking(); },
		               site_app_host::k_idle_ms + 1500 + 4000),
		      "and the page goes again");

		section("stopped and started again, what was waiting is not news");
		away_host.stop();
		away_host.start();
		const bool reread2 = wait_for([&] {
			return away_host.current() == site_app_host::state::reading &&
			       kept.threads("messenger").size() == 5;
		}, 20000);
		spin(1000);
		check(reread2 && arrivals.size() == arrivals_before + 1,
		      QString("a fresh page's first list primes the watch, announcing nothing (%1 new)")
		        .arg(arrivals.size() - arrivals_before - 1));
		away_host.stop();
		std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
		return g_fail ? 1 : 0;
	}
	{
		// **In a process of its own, with no media on its page.** Under the
		// offscreen platform Qt WebEngine dies with SIGSEGV in its
		// in-process GPU thread when a page holding a <video> or <audio> is
		// torn down -- a bare QWebEngineView, no hydra code, does it within
		// seconds (control, 2026-12-03, Qt 6.8.2; project.md, #site-app-away).
		// The diet keeps this fixture's video from loading and the page
		// lives until something tears it down: the discard did at once, and
		// the end of the run does -- this driver exited 139 after its tally
		// before the away checks existed. Under xcb, with the GPU in a process of its own as a
		// person has it, the away checks pass beside the video. So they run
		// in a child with the video taken out, bounded, and count here.
		section("away, in a process of its own");
		QProcess child;
		child.setProcessChannelMode(QProcess::ForwardedChannels);
		child.start(QCoreApplication::applicationFilePath(), { QStringLiteral("--away") });
		const bool ended = child.waitForFinished(120000);
		if (!ended) {
			child.kill();
			child.waitForFinished(5000);
		}
		check(ended && child.exitStatus() == QProcess::NormalExit && child.exitCode() == 0,
		      QString("the away checks pass (%1, exit %2)")
		        .arg(ended ? (child.exitStatus() == QProcess::NormalExit ? "ended" : "crashed")
		                   : "killed after two minutes")
		        .arg(child.exitCode()));
	}

	section("the hidden page reads the conversation list");
	host.start();
	check(wait_for([&] { return host.current() == site_app_host::state::reading; }, 20000),
	      "the page loads and is read");
	const bool both = wait_for([&] { return store.threads("messenger").size() == 2; }, 10000);
	check(both, QString("both conversations arrive (%1)").arg(store.threads("messenger").size()));
	const site_thread ana = store.thread("messenger", "100");
	const site_thread ben = store.thread("messenger", "200");
	check(ana.title == "Ana Lind" && ana.snippet.startsWith("You: see you then"),
	      QString("with their names and last lines (%1 / %2)").arg(ana.title, ana.snippet));
	check(ana.last.valid() && ana.last.how == site_time::precision::rough,
	      "\"3h\" is a time, counted back");
	check(ben.unread && !ana.unread, "and the unread one says so");
	// Most real conversations live at an encrypted address (2026-12-04),
	// whose plain twin takes no reply: the list's link says which.
	check(messenger.encrypted("200") && !messenger.encrypted("100") &&
	          messenger.address("200").path() == "/messages/e2ee/t/200/" &&
	          messenger.address("100").path() == "/messages/t/100/",
	      QString("a conversation's address is the one its link gives (%1, %2)")
	          .arg(messenger.address("200").path(), messenger.address("100").path()));

	{
		// **Does an unshown page get frames?** Scroll events, IntersectionObserver
		// and rAF all ride them, and a virtualised list loads older lines on
		// those; a page that gets none can be scrolled and never answer.
		QString frames;
		host.view()->run_page_probe(
		  "(function(){window.__f=0;(function t(){window.__f++;requestAnimationFrame(t);})();return 'armed';})()",
		  [](const QString &) {});
		spin(1000);
		host.view()->run_page_probe("String(window.__f)", [&frames](const QString &r) { frames = r; });
		wait_for([&] { return !frames.isEmpty(); }, 3000);
		check(frames.toInt() > 10,
		      QString("the hidden page gets animation frames (%1 in a second)").arg(frames));
	}

	section("opening a conversation, and reading it back to its start");
	host.command("open", { { "thread", "100" } });
	const bool opened = wait_for([&] { return !store.lines("messenger", "100").isEmpty(); }, 15000);
	check(opened, QString("the open conversation's lines arrive (%1)")
	                  .arg(store.lines("messenger", "100").size()));
	const int first_screen = int(store.lines("messenger", "100").size());
	// Scrolled back screenful by screenful until nothing new comes. Asked
	// by probe, not by command, so nothing wakes the page for it: kept
	// drawing a round at a time, as the page that opened the conversation by
	// loading was.
	// Opened in place, as the real page does (#messenger-misfiled), it fell
	// asleep five seconds in and the last screenful never came.
	// Until all forty are in, twenty rounds at most: the capture steps up a
	// screen at a time (#messenger-history), so a round may pass over lines
	// already read and bring nothing new.
	for (int round = 0; round < 20 && store.lines("messenger", "100").size() < 40; ++round) {
		host.stay_awake(2500);   // a round at a time, so it can sleep after
		// Asked directly, so a refusal is printed rather than read as "nothing
		// older": a scroller the script could not find looks exactly like a
		// conversation read to its start.
		QString said;
		host.view()->run_probe(
		  "window.__hydraSiteApp ? window.__hydraSiteApp.command({name:'older'}) : 'absent'",
		  [&said](const QString &r) { said = r; });
		wait_for([&] { return !said.isEmpty(); }, 3000);
		if (round == 0)
			std::printf("  --    older: %s\n", qPrintable(said));
		spin(2000);
	}
	const QList<site_line> lines = store.lines("messenger", "100");
	check(first_screen < 40 && lines.size() == 40,
	      QString("a virtualised list read whole: %1 at first, %2 after scrolling back")
	          .arg(first_screen).arg(lines.size()));
	bool in_order = true;
	for (int i = 0; i < lines.size(); ++i)
		if (lines.at(i).id != QString("mid.100.%1").arg(i))
			in_order = false;
	if (!in_order) {
		QStringList ids;
		for (const site_line &l : lines)
			ids << l.id.mid(8);
		std::printf("  --    order held: %s\n", qPrintable(ids.join(',')));
	}
	check(lines.size() == 40 && in_order, "in the order the site shows them, each once");
	bool sides = true;
	for (int i = 0; i < lines.size(); ++i)
		if (lines.at(i).outgoing != (i % 2 == 1))
			sides = false;
	check(lines.size() == 40 && sides, "who sent each, from the side of the bubble and the label");
	check(lines.value(1).sender == "You" && lines.value(0).sender == "Ana Lind",
	      "and by name where the label gives one");

	const QDateTime now = QDateTime::currentDateTime();
	const auto day_of = [&](const char *brk) {
		return site_time::resolve(QString::fromUtf8(brk), now).when.date();
	};
	const struct { int line; const char *brk; const char *clock; } days[] = {
		{ 0, "Sep 1, 2025", "09:15" }, { 15, "Mon 2:01 PM", "14:01" },
		{ 26, "Yesterday", "23:30" },  { 39, "7:02 AM", "07:02" },
	};
	for (const auto &d : days) {
		const site_line l = lines.value(d.line);
		check(l.when.how == site_time::precision::minute &&
		          l.when.when.date() == day_of(d.brk) &&
		          l.when.when.time().toString("HH:mm") == QLatin1String(d.clock),
		      QString("line %1 is on %2's day at %3 (%4)")
		          .arg(d.line).arg(QString::fromUtf8(d.brk), QString::fromUtf8(d.clock),
		                           l.when.when.toString(Qt::ISODate)));
	}
	check(lines.value(33).text.contains(QString::fromUcs4(U"\U0001F600")),
	      QString("an emoji comes back as its character (%1)").arg(lines.value(33).text));

	section("asleep between tasks: no frames, still reading");
	{
		check(wait_for([&] { return !host.awake(); }, site_app_host::k_idle_ms + 4000),
		      "the page goes back to sleep once it has nothing to do");
		QString frames;
		host.view()->run_page_probe("String(window.__f)", [&frames](const QString &r) { frames = r; });
		wait_for([&] { return !frames.isEmpty(); }, 3000);
		const int before_sleep = frames.toInt();
		spin(2000);
		frames.clear();
		host.view()->run_page_probe("String(window.__f)", [&frames](const QString &r) { frames = r; });
		wait_for([&] { return !frames.isEmpty(); }, 3000);
		check(frames.toInt() - before_sleep <= 4,
		      QString("asleep, it draws next to nothing (%1 frames in two seconds)")
		          .arg(frames.toInt() - before_sleep));
		// A message arriving while it sleeps, as a page's own script adds one.
		host.view()->run_page_probe(
		  "(function(){var b=document.getElementById('scroll');"
		  "var r=document.createElement('div');r.setAttribute('role','row');"
		  "r.innerHTML='<div aria-label=\"Message sent 7:40 AM by Ana Lind: late\">"
		  "<div class=\"bubble left\" data-message-id=\"mid.100.40\"><span>late</span></div></div>';"
		  "b.appendChild(r);return 'added';})()",
		  [](const QString &) {});
		const bool late = wait_for([&] { return store.lines("messenger", "100").size() == 41; }, 8000);
		check(late, QString("a message that arrives while it sleeps is still read (%1 lines)")
		                .arg(store.lines("messenger", "100").size()));
		check(!host.awake(), "without waking it");
	}

	section("the native window draws what was read");
	{
		// **Nothing opened by itself** (holder, 2026-12-03): the page back on
		// the list first, then the window up with its list focused as a
		// keyboard user would reach it.
		host.command("list");
		check(wait_for([&] { return host.page_url().path() == "/messages/t/" &&
		                            host.current() == site_app_host::state::reading; }, 15000),
		      "the page can go back to the conversation list");
		messenger_window w(&host, &messenger, &store);
		w.resize(900, 640);
		w.show();
		w.activateWindow();
		spin(300);
		if (QListWidget *first = w.findChild<QListWidget *>()) {
			first->setFocus(Qt::TabFocusReason);
			spin(1500);
		}
		check(w.current_thread().isEmpty() && host.page_url().path() == "/messages/t/",
		      QString("focusing the list opens no conversation, unread or not (%1)").arg(host.page_url().path()));
		QListWidget *threads = w.findChild<QListWidget *>();
		QListView *msgs = nullptr;
		for (QListView *l : w.findChildren<QListView *>())
			if (l->accessibleName() == "Messages")
				msgs = l;
		// The messages are a model now (#messenger-history): a row's text,
		// flags and picture as the view has them.
		const auto msg_count = [&] { return msgs ? msgs->model()->rowCount() : 0; };
		const auto msg_text = [&](int i) { return msgs->model()->index(i, 0).data().toString(); };
		check(threads && threads->count() == 2 &&
		          threads->item(0)->text().startsWith("Ana Lind"),
		      QString("both conversations listed, newest activity first (%1)")
		          .arg(threads ? threads->item(0)->text().section('\n', 0, 0) : QString()));
		// **Their picture and whether they are active** (holder, 2026-12-12;
		// #messenger-pictures): read from the row; one on the site's own host
		// fetched once by the page with its session, never loaded as an image
		// and never asked by Hydra, which has no session.
		{
			const auto row_of = [&](const char *name) -> QListWidgetItem * {
				for (int i = 0; threads && i < threads->count(); ++i)
					if (threads->item(i)->text().startsWith(name))
						return threads->item(i);
				return nullptr;
			};
			const bool came = wait_for([&] {
				QListWidgetItem *a = row_of("Ana Lind");
				return a && !a->data(messenger_cards::picture_role).value<QImage>().isNull();
			}, 10000);
			QListWidgetItem *a = row_of("Ana Lind"), *b = row_of("Ben Ek");
			const QImage pic = a ? a->data(messenger_cards::picture_role).value<QImage>() : QImage();
			check(came && !pic.isNull() && QColor(pic.pixel(20, 20)).blue() > 180,
			      "a conversation's picture is drawn in its row");
			check(a && b && a->data(messenger_cards::active_role).toBool() &&
			          !b->data(messenger_cards::active_role).toBool(),
			      "and the one with the green dot is active, the other not");
			// Once each time the page is loaded: the stand-in loads again on
			// every move between list and conversation, as the real one does not.
			check(site.page_fetched.count("/avatar/ana.png") == 1 && count_asked(site, "/avatar/") == 0 &&
			          site.hydra_asked.isEmpty(),
			      QString("fetched once by the page itself, not as an image, not by Hydra (%1 / %2 / %3)")
			          .arg(site.page_fetched.count("/avatar/ana.png")).arg(count_asked(site, "/avatar/"))
			          .arg(site.hydra_asked.size()));
		}
		// Chosen as a person chooses: a click on the row.
		for (int i = 0; threads && i < threads->count(); ++i)
			if (threads->item(i)->text().startsWith("Ana Lind")) {
				const QPoint at = threads->visualItemRect(threads->item(i)).center();
				QMouseEvent press(QEvent::MouseButtonPress, at, threads->viewport()->mapToGlobal(at),
				                  Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
				QMouseEvent release(QEvent::MouseButtonRelease, at, threads->viewport()->mapToGlobal(at),
				                    Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
				QApplication::sendEvent(threads->viewport(), &press);
				QApplication::sendEvent(threads->viewport(), &release);
			}
		check(wait_for([&] { return host.page_url().path() == "/messages/t/100/"; }, 15000),
		      "a click on a conversation opens it");
		spin(1500);
		int dated = 0, said = 0;
		// From the second row: the first says where the history starts.
		for (int i = 1; msgs && i < msg_count(); ++i) {
			if (msgs->model()->flags(msgs->model()->index(i, 0)) == Qt::NoItemFlags)
				++dated;
			else
				++said;
		}
		// Four days in the fixture -- Sep 1 2025, a Monday, yesterday, today --
		// and three on a Tuesday, when the Monday is yesterday: the window
		// draws one heading per day, not per heading the page wrote.
		const int days = QDate::currentDate().dayOfWeek() == Qt::Tuesday ? 3 : 4;
		check(said == 41 && dated == days,
		      QString("the conversation, 41 lines under %1 day headings (%2 / %3)").arg(days)
		          .arg(said).arg(dated));
		// **A photo, as the page decrypted it** (#messenger-photos): copied
		// out through a canvas, shown beside its message, nothing fetched.
		{
			const bool got = wait_for([&] { return !messenger.photos("100", "mid.100.37").isEmpty(); }, 15000);
			const QList<QImage> pics = messenger.photos("100", "mid.100.37");
			const QColor c = pics.isEmpty() ? QColor() : QColor(pics.first().pixel(100, 75));
			check(got && pics.first().width() == 200 && c.red() > 230 && c.green() < 30,
			      QString("the message's photo arrives as the page drew it (%1 photos, %2)")
			        .arg(pics.size()).arg(c.name()));
			spin(300);
			bool drawn = false;
			for (int i = 0; msgs && i < msg_count(); ++i)
				if (!msgs->model()->index(i, 0).data(Qt::DecorationRole).isNull() && msg_text(i).contains("[photo]"))
					drawn = true;
			check(drawn, "and the window shows it with the message, said as a photo");
			check(count_asked(site, "/emoji/") + count_asked(site, "/avatar/") == 0,
			      "with no picture fetched for it");
		}
		// **A sticker, drawn as one** (#messenger-art): its picture fetched by
		// Hydra, the line shown with no words and no bubble.
		{
			int row = -1;
			const bool came = wait_for([&] {
				for (int i = 0; msgs && i < msg_count(); ++i) {
					const QVariantList art = msgs->model()->index(i, 0).data(messenger_cards::art_role).toList();
					if (!art.isEmpty() && !art.first().value<QImage>().isNull()) {
						row = i;
						return true;
					}
				}
				return false;
			}, 10000);
			const QModelIndex at = msgs && row >= 0 ? msgs->model()->index(row, 0) : QModelIndex();
			check(came && at.data(messenger_cards::bare_role).toBool() &&
			          at.data(Qt::DisplayRole).toString().contains("Squirrel waving"),
			      QString("a sticker arrives as a picture, with its name for a reader (%1)")
			          .arg(QString::fromUtf8(QJsonDocument([&] {
				          for (const site_line &l : store.lines("messenger", "100"))
					          if (l.id == "mid.100.35")
						          return l.extra;
				          return QJsonObject{ { "missing", true } };
			          }()).toJson(QJsonDocument::Compact))));
			check(site.page_fetched.count("/sticker/squirrel.png") >= 1 && count_asked(site, "/sticker/") == 0,
			      QString("fetched by the page's own fetch, never loaded as an image (%1 / %2)")
			          .arg(site.page_fetched.count("/sticker/squirrel.png")).arg(count_asked(site, "/sticker/")));
		}
		// **Older lines by scrolling, not a button** (#messenger-history): the
		// view scrolled to its top asks the page for older lines, which
		// scrolls the page's log to its top; scrolled back down, the page is
		// sent to its newest again, where it draws what arrives.
		{
			const auto page_top = [&] {
				QString at;
				host.view()->run_page_probe(
				  "(function(){var s=document.getElementById('scroll');"
				  "return s ? (s.scrollTop === 0 ? 'top' : (s.scrollTop >= s.scrollHeight - s.clientHeight - 2 ? 'bottom' : 'middle')) : 'none';})()",
				  [&at](const QString &r) { at = r; });
				wait_for([&] { return !at.isEmpty(); }, 3000);
				return at;
			};
			const QString was = page_top();
			bool no_button = true;
			for (QPushButton *b : w.findChildren<QPushButton *>())
				no_button &= !b->text().contains("Older");
			msgs->scrollToTop();
			const bool up = wait_for([&] { return page_top() == "top"; }, 8000);
			check(no_button && was == "bottom" && up,
			      QString("scrolled to the top, the page is asked for older lines, with no button (%1 then %2)")
			          .arg(was, page_top()));
			msgs->scrollToBottom();
			const bool down = wait_for([&] { return page_top() == "bottom"; }, 10000);
			check(down, QString("scrolled back down, the page goes to its newest (%1)").arg(page_top()));
		}
		// **A reaction and a sender's face are not words** (2026-12-12): the
		// page draws both inside the message element.
		{
			site_line reacted, faced;
			for (const site_line &l : store.lines("messenger", "100")) {
				if (l.id == "mid.100.34")
					reacted = l;
				if (l.id == "mid.100.36")
					faced = l;
			}
			site_line headed, replied, two, changed;
			for (const site_line &l : store.lines("messenger", "100")) {
				if (l.id == "mid.100.38")
					two = l;
				if (l.id == "mid.100.28")
					changed = l;
				if (l.id == "mid.100.30")
					headed = l;
				if (l.id == "mid.100.32")
					replied = l;
			}
			check(headed.text == "line 30" && !headed.extra.contains("context"),
			      QString("a group's name over the message is not its words (%1)").arg(headed.text));
			check(changed.text == "line 28" && changed.extra.value("edited").toBool(),
			      QString("the page's Edited mark is the line's, not its words (%1)").arg(changed.text));
			check(two.text == "line 38\nand its second line" && !two.extra.contains("context"),
			      QString("a message keeps its line break, and both names over it go (%1)")
			          .arg(QString(two.text).replace('\n', " / ")));
			check(replied.text == "line 32" &&
			          replied.extra.value("context").toString() == "Ana Lind replied to you: line 31",
			      QString("a reply's heading and quote are kept apart from its words (%1 | %2)")
			          .arg(replied.text, replied.extra.value("context").toString()));
			const QJsonArray rx = reacted.extra.value("reactions").toArray();
			check(reacted.text == "line 34" && rx.size() == 1 &&
			          rx.first().toObject().value("e").toString() == QString::fromUtf8("\u2764\uFE0F"),
			      QString("a reaction is kept as one, out of the words (%1)").arg(reacted.text));
			check(faced.text == "line 36" &&
			          faced.extra.value("face").toString().endsWith("/avatar/ana-small.png"),
			      QString("a sender's small picture is kept as theirs, out of the words (%1)").arg(faced.text));
			QString presence;
			for (QLabel *l : w.findChildren<QLabel *>())
				if (l->isVisible() && l->text().startsWith("Active"))
					presence = l->text();
			check(presence == "Active 9m ago",
			      QString("the header says what the conversation's own header says (%1)").arg(presence));
			// The theme's background, fetched by the page, behind the lines.
			const bool behind = wait_for([&] {
				return msgs && msgs->palette().brush(QPalette::Window).style() == Qt::TexturePattern &&
				       msgs->viewport()->backgroundRole() == QPalette::Window;
			}, 10000);
			check(behind && site.page_fetched.contains("/theme/leaves.png") && count_asked(site, "/theme/") == 0,
			      "the theme's background picture is drawn behind the lines, fetched by the page");
			// And the bubbles keep their colours: they are mixed from Base,
			// which a picture there had turned black.
			check(msgs && msgs->palette().brush(QPalette::Base).style() == Qt::SolidPattern &&
			          msgs->palette().color(QPalette::Base).lightness() > 128,
			      QString("the bubbles' base stays a colour (%1)")
			          .arg(msgs ? msgs->palette().color(QPalette::Base).name() : QString()));
			check(msgs && msgs->palette().color(QPalette::Highlight) == QColor("#ff7a00"),
			      QString("one's own bubbles take the conversation's theme colour (%1)")
			          .arg(msgs ? msgs->palette().color(QPalette::Highlight).name() : QString()));
		}
		QSignalSpy asked(&w, &messenger_window::open_in_tab);
		for (QPushButton *b : w.findChildren<QPushButton *>())
			if (b->text().contains("Tab"))
				b->click();
		check(asked.count() == 1 &&
		          asked.at(0).at(0).toUrl().path() == QLatin1String("/messages/t/100/"),
		      QString("Open in a Tab asks for that conversation's page (%1)")
		          .arg(asked.isEmpty() ? QString() : asked.at(0).at(0).toUrl().toString()));
		const QString shot = QString::fromLocal8Bit(qgetenv("HYDRA_SHOTS"));
		if (!shot.isEmpty()) {
			w.grab().save(shot + "/messenger-window.png");
			// And with a dark desktop's colours, which is what the holder
			// sees (#messenger-design): every colour the window draws with
			// comes from the palette, so this is the dark window.
			QPalette dark;
			dark.setColor(QPalette::Window, QColor(0x2f, 0x31, 0x34));
			dark.setColor(QPalette::WindowText, QColor(0xe8, 0xe8, 0xe8));
			dark.setColor(QPalette::Base, QColor(0x23, 0x25, 0x28));
			dark.setColor(QPalette::AlternateBase, QColor(0x2b, 0x2d, 0x30));
			dark.setColor(QPalette::Text, QColor(0xe8, 0xe8, 0xe8));
			dark.setColor(QPalette::PlaceholderText, QColor(0x9a, 0x9d, 0xa2));
			dark.setColor(QPalette::Button, QColor(0x35, 0x37, 0x3a));
			dark.setColor(QPalette::ButtonText, QColor(0xe8, 0xe8, 0xe8));
			dark.setColor(QPalette::Highlight, QColor(0x3d, 0xae, 0xe9));
			dark.setColor(QPalette::HighlightedText, QColor(0xff, 0xff, 0xff));
			dark.setColor(QPalette::Mid, QColor(0x50, 0x52, 0x56));
			const QPalette was = w.palette();
			w.setPalette(dark);
			spin(300);
			w.grab().save(shot + "/messenger-window-dark.png");
			w.setPalette(was);
			spin(100);
		}

		// **Another conversation chosen while one is shown** (#messenger-
		// misfiled, reported by the holder 2026-12-11: "loading different
		// people into the same chat log"). The page's address moves at once
		// and its log a moment later; nothing read in between may land in
		// the conversation chosen.
		{
			for (int i = 0; threads && i < threads->count(); ++i)
				if (threads->item(i)->text().startsWith("Ben Ek"))
					threads->setCurrentRow(i);
			const bool there = wait_for([&] {
				return host.page_url().path() == "/messages/e2ee/t/200/" &&
				       !store.lines("messenger", "200").isEmpty(); }, 15000);
			spin(2500);
			int foreign = 0;
			for (const site_line &l : store.lines("messenger", "200"))
				foreign += l.id.startsWith("mid.100.");
			int shown_ana = 0;
			for (int i = 0; msgs && i < msg_count(); ++i)
				shown_ana += msg_text(i).startsWith("Ana Lind");
			check(there && foreign == 0 && shown_ana == 0,
			      QString("choosing another conversation shows only its own lines "
			              "(%1 of Ana's stored under Ben, %2 shown)").arg(foreign).arg(shown_ana));
			// Ben's conversation is labelled "At <when>, <who>: ..." as the
			// real page labels now, a dated one with its year among them.
			{
				int named = 0, timed = 0, total = 0;
				QString dated, monday;
				for (const site_line &l : store.lines("messenger", "200")) {
					++total;
					named += l.sender == (l.outgoing ? QStringLiteral("You") : QStringLiteral("Ben Ek"));
					timed += l.when.how == site_time::precision::minute;
					const QString at = l.when.when.toLocalTime().toString("yyyy-MM-dd HH:mm");
					if (l.id == "mid.200.0")
						dated = at;
					if (l.id == "mid.200.2")
						monday = l.when.when.toLocalTime().date().dayOfWeek() == 1
						           ? l.when.when.toLocalTime().toString("HH:mm") : at;
				}
				check(total >= 8 && named == total && timed == total && dated == "2025-09-01 09:15" &&
				          monday == "14:01",
				      QString("the page's \"At ...\" labels give each line its sender and minute "
				              "(%1 of %2 named, %3 to the minute, dated %4, Monday %5)")
				        .arg(named).arg(total).arg(timed).arg(dated, monday));
			}
			w.show_thread("100");
			check(wait_for([&] { return host.page_url().path() == "/messages/t/100/"; }, 15000),
			      "and back to the first");
			spin(2500);
			// **The other order** (2026-12-14): the page draws the chosen
			// conversation before its address moves. A kept block of one
			// person's lines in another's conversation pointed here.
			QString flipped;
			host.view()->run_page_probe(
			  "(function(){document.documentElement.setAttribute('data-late-address','1');return 'set';})()",
			  [&flipped](const QString &r) { flipped = r; });
			wait_for([&] { return !flipped.isEmpty(); }, 3000);
			// As if Ben's conversation had never been read: the capture's
			// other guard refuses a line another conversation already holds,
			// and the kept block that pointed here was of one never read.
			const int ben_before = int(store.lines("messenger", "200").size());
			store.keep_newest("messenger", "200", 0);
			// What the capture sends, before the store's own repair has a
			// say: a line it already holds under Ben would be dropped there.
			int bens_under_ana = 0;
			const QMetaObject::Connection counting = QObject::connect(
			  &messenger, &messenger_app::lines_read, [&](const QString &thread, const QStringList &ids) {
				if (thread == "100")
					for (const QString &id : ids)
						bens_under_ana += id.startsWith("mid.200.");
			});
			for (int i = 0; threads && i < threads->count(); ++i)
				if (threads->item(i)->text().startsWith("Ben Ek"))
					threads->setCurrentRow(i);
			spin(700);
			QString between;
			host.view()->run_page_probe(
			  "(function(){var m=document.querySelector('[data-message-id]');"
			  "return location.pathname+' '+(m?m.getAttribute('data-message-id'):'none');})()",
			  [&between](const QString &r) { between = r; });
			wait_for([&] { return !between.isEmpty(); }, 3000);
			const bool moved = wait_for([&] { return host.page_url().path() == "/messages/e2ee/t/200/"; }, 15000);
			spin(3000);
			QObject::disconnect(counting);
			check(flipped == "set" && moved && bens_under_ana == 0,
			      QString("drawn before its address moves, none of it is filed under the one before "
			              "(%1 of Ben's under Ana, %2 under Ben before; between: %3)")
			          .arg(bens_under_ana).arg(ben_before).arg(between));
			host.view()->run_page_probe(
			  "(function(){document.documentElement.removeAttribute('data-late-address');return 'off';})()",
			  [](const QString &) {});
			w.show_thread("100");
			wait_for([&] { return host.page_url().path() == "/messages/t/100/"; }, 15000);
			spin(2500);
		}

		// **Against the stand-in only** (holder, 2026-12-03: built, not sent
		// yet). Nothing here reaches a real conversation.
		section("replying, against the stand-in, and only when turned on");
		QPlainTextEdit *box = nullptr;
		for (QPlainTextEdit *e : w.findChildren<QPlainTextEdit *>())
			if (e->accessibleName() == "Reply")
				box = e;
		QSignalSpy answers(&messenger, &messenger_app::sent);
		check(box && !box->isVisible(), "off, as it is by default: no reply box");
		const int before = int(store.lines("messenger", "100").size());
		host.command("send", QJsonObject{ { "thread", "200" }, { "text", "stray" }, { "nonce", "n1" } });
		const bool refused = wait_for([&] { return answers.count() >= 1; }, 5000);
		check(refused && !answers.at(0).at(1).toBool() && answers.at(0).at(2).toString() == "not open",
		      QString("the page writes only in the conversation that is open (%1)")
		        .arg(answers.isEmpty() ? QString("no answer") : answers.at(0).at(2).toString()));
		w.set_sending(true);
		spin(100);
		check(box && box->isVisible() && box->isEnabled(), "turned on, the box is there");
		QLabel *status = nullptr;
		QPushButton *send = nullptr;
		for (QPushButton *b : w.findChildren<QPushButton *>())
			if (b->text() == "&Send")
				send = b;
		box->setPlainText("Hello from the window");
		if (send)
			send->click();
		for (QLabel *l : w.findChildren<QLabel *>())
			if (l->text().startsWith("Sending"))
				status = l;
		check(status != nullptr && !box->isEnabled(), "while it goes, it says so and takes no second one");
		const bool sent = wait_for([&] { return status && status->text() == "Sent."; }, 15000);
		const QList<site_line> after = store.lines("messenger", "100");
		check(sent && after.size() == before + 1 && after.last().outgoing &&
		        after.last().text == "Hello from the window",
		      QString("Sent once the line is in the conversation, outgoing, with the text (%1, %2 lines)")
		        .arg(status ? status->text() : QString("no status")).arg(after.size() - before));
		check(box->toPlainText().isEmpty() && box->isEnabled(), "and the box is empty and ready again");
		// **Drawn is not gone** (2026-12-04): the first live send was drawn
		// at once and then marked "Couldn't send" by Messenger itself.
		box->setPlainText("this one does not go [fail]");
		send->click();
		const bool refused_there = wait_for([&] {
			return status && status->text().startsWith("Messenger couldn't send it"); }, 15000);
		bool marked = false;
		for (int i = 0; msgs && i < msg_count(); ++i)
			marked |= msg_text(i).contains("this one does not go [fail]") &&
			          msg_text(i).contains("couldn't send this") &&
			          !msg_text(i).contains("You sent");
		check(refused_there && box->toPlainText() == "this one does not go [fail]",
		      QString("a line Messenger could not send is said so, never Sent, and its text kept (%1)")
		        .arg(status ? status->text() : QString("no status")));
		check(marked, "and the conversation shows it as not sent, without the page's own status words");
		box->clear();
		// **No box on the page, no box here** (2026-12-04): the real account's
		// conversation with itself showed a notice and Continue instead.
		w.show_thread("400");
		auto no_box_said = [&] {
			for (QLabel *l : w.findChildren<QLabel *>())
				if (l->isVisible() && l->text().startsWith("Messenger takes no reply"))
					return true;
			return false;
		};
		const bool told = wait_for([&] { return no_box_said() && !box->isEnabled() && !send->isEnabled(); },
		                           15000);
		check(told && host.page_url().path() == "/messages/t/400/",
		      QString("a conversation the page offers no box for: the window says so and takes nothing (%1)")
		        .arg(host.page_url().path()));
		w.show_thread("100");
		const bool back = wait_for([&] { return !no_box_said() && box->isEnabled(); }, 15000);
		check(back, "and back in one that has a box, it is offered again");
		const int while_on = int(store.lines("messenger", "100").size());
		w.set_sending(false);
		box->setPlainText("not this");
		send->click();
		spin(1500);
		check(!box->isVisible() && int(store.lines("messenger", "100").size()) == while_on,
		      "turned off again, nothing more is sent");

		// **In the background, the conversation is closed**, so nothing that
		// arrives in it is marked seen while nobody looks; looked at again,
		// it is opened again.
		section("in the background, the open conversation is left");
		w.set_leave_after(300);
		QWidget other;
		other.show();
		other.activateWindow();
		const bool left = wait_for([&] { return !w.isActiveWindow() && host.page_url().path() == "/messages/t/"; }, 15000);
		check(left, QString("another window active, the page goes back to the list (%1)").arg(host.page_url().path()));
		other.hide();
		w.activateWindow();
		const bool reopened = wait_for([&] { return host.page_url().path() == "/messages/t/100/"; }, 15000);
		check(reopened, "looked at again, the conversation is opened again");
		// **Read back all the way** (holder, 2026-12-13: "the messenger
		// window cannot scroll back all the way"). A conversation of 200
		// lines, 15 on the page at a time, that answers each ask for older
		// lines in nine seconds, as a slow page can: kept at the top of the
		// view, as a person reading back does, every line comes, the first
		// included. Three asks unanswered in 2.5 s each had ended it for good.
		{
			w.show_thread("300");
			wait_for([&] { return !store.lines("messenger", "300").isEmpty(); }, 15000);
			spin(1500);
			for (int i = 0; i < 480 && store.lines("messenger", "300").size() < 200; ++i) {
				msgs->scrollToTop();
				spin(500);
			}
			const QList<site_line> all = store.lines("messenger", "300");
			check(all.size() == 200 && !all.isEmpty() && all.first().id == "mid.300.0",
			      QString("scrolled up, a long conversation reads back to its first line (%1 of 200, first %2)")
			          .arg(all.size()).arg(all.isEmpty() ? QString() : all.first().id));
			// Every line, in order: the page draws only what is near its
			// viewport, and jumping to its top passed over the lines between.
			int in_place = 0;
			for (int i = 0; i < all.size(); ++i)
				in_place += all.at(i).id == QString("mid.300.%1").arg(i);
			check(in_place == 200, QString("every line between, in order (%1 of 200 in place)").arg(in_place));
		}

	}

	section("what was fetched is kept, not fetched again (holder, 2026-12-13)");
	{
		// The window's pictures are kept on disk: across the whole run, with
		// the page loaded again many times and the window made again, the
		// person's picture was fetched once.
		check(site.page_fetched.count("/avatar/ana.png") == 1,
		      QString("the person's picture fetched once in the whole run (%1)")
		          .arg(site.page_fetched.count("/avatar/ana.png")));
		const QString dir = QDir::tempPath() + "/site-pictures-kept-test";
		QDir(dir).removeRecursively();
		QImage pic(10, 10, QImage::Format_RGB32);
		pic.fill(Qt::red);
		const QUrl at("https://www.facebook.com/kept/1");
		{
			site_pictures a(dir);
			a.set_fetchable([](const QUrl &) { return false; });
			a.put(at, pic);
		}
		site_pictures b(dir);
		b.set_fetchable([](const QUrl &) { return false; });
		const QImage back = b.get(at);
		check(!back.isNull() && QColor(back.pixel(5, 5)) == QColor(Qt::red) && b.kept_fresh(10).contains(at.toString()) &&
		          b.fetched() == 0,
		      "a picture kept by one window is there for the next, without asking anyone");
		QDir(dir).removeRecursively();
	}

	section("the diet: nothing nobody sees is fetched");
	check(count_asked(site, "/messages/") >= 2, "the pages themselves were fetched");
	const int images = count_asked(site, "/avatar/") + count_asked(site, "/emoji/");
	const int fonts  = count_asked(site, "/font/");
	const int media  = count_asked(site, "/media/");
	check(images == 0 && fonts == 0 && media == 0,
	      QString("no image, font or video requested by the hidden page (%1, %2, %3)")
	          .arg(images).arg(fonts).arg(media));
	// The control: the same page in a plain view asks for all three, so the
	// zeros above are the diet and not a page that asks for nothing.
	site.asked.clear();
	QWidget holder;
	holder.setAttribute(Qt::WA_DontShowOnScreen);
	web_view_backend *plain = factory.create_view(&holder);
	plain->set_background_active(true);
	plain->load(base.resolved(QUrl("/messages/t/100/")));
	wait_for([&] { return count_asked(site, "/avatar/") > 0; }, 10000);
	spin(1500);
	check(count_asked(site, "/avatar/") > 0 && count_asked(site, "/font/") > 0,
	      QString("a plain view of the same page does fetch them (%1 images, %2 fonts, "
	              "%3 media)")
	          .arg(count_asked(site, "/avatar/") + count_asked(site, "/emoji/"))
	          .arg(count_asked(site, "/font/")).arg(count_asked(site, "/media/")));

	// **Read on another program's request** (`hydra --messages --read THREAD
	// --force`, #site-app-export): the conversation opened, older pages
	// asked for, done when the page has drawn nothing new for a while.
	section("a conversation read on request, older pages included");
	{
		// 500 is a long conversation, 200 lines, that nothing else reads.
		const int before = int(store.lines("messenger", "500").size());
		messenger_fetch fetch(&host, &messenger, &store);
		// The stand-in may be asked as fast as it answers.
		fetch.pace().min_delay_ms = fetch.pace().max_delay_ms = 0;
		fetch.pace().per_hour = 100000;
		QString why;
		check(fetch.start("500", 6, &why) && fetch.status().startsWith("reading"), "a reading starts");
		const bool second = fetch.start("100", 0, &why);
		check(!second && why.contains("already reading"),
		      QString("a second waits for the first (%1)").arg(why));
		const bool ended = wait_for([&] { return !fetch.status().startsWith("reading"); },
		                            messenger_fetch::k_ceiling_ms);
		const int after = int(store.lines("messenger", "500").size());
		check(ended && fetch.status() == QString("done %1").arg(after),
		      QString("it ends, saying how many lines are kept (%1)").arg(fetch.status()));
		check(after > 15 && after > before,
		      QString("with older lines than the first screen (%1, %2 before)").arg(after).arg(before));

		// **All of it, back to the start, ended by nothing new** (reported
		// 2026-12-13): the stand-in's 500 has 200 lines.
		check(fetch.start("500", messenger_fetch::k_all, &why, true), "a reading back to the start begins");
		const bool whole = wait_for([&] { return !fetch.status().startsWith("reading"); },
		                            15 * 60 * 1000);
		const int all = int(store.lines("messenger", "500").size());
		check(whole && fetch.status() == QString("done %1 start").arg(all) && all == 200,
		      QString("it reads to the start and says so (%1, %2 lines)").arg(fetch.status()).arg(all));
		message_store::export_query q;
		q.site = "messenger";
		q.thread = "500";
		q.threads_only = true;
		const QJsonObject head = QJsonDocument::fromJson(store.export_lines(q).split('\n').value(0)).object();
		check(head.value("start").toBool() && head.value("spans").toInt() == 1,
		      QString("one run with no gap, from the start (%1 runs)").arg(head.value("spans").toInt()));
		// **The start as the page says it** (holder, 2026-12-14): the
		// opening card above the first message, not six empty asks.
		const QJsonArray card = head.value("opening").toArray();
		check(head.value("start_by").toString() == "page" &&
		          card.contains(QJsonValue("You're friends on Facebook")) &&
		          card.contains(QJsonValue("Messages and calls are secured with end-to-end encryption.")),
		      QString("the start is the page's opening card, its lines exported (%1, %2 lines)")
		          .arg(head.value("start_by").toString()).arg(card.size()));

		// **One that takes longer to come than the first wait** (the
		// 0.72-040 trial: "drew nothing in 60 s, asked twice", both times).
		{
			const int loads = count_asked(site, "/messages/t/700/");
			QElapsedTimer took;
			took.start();
			check(fetch.start("700", 0, &why), "a slow conversation is opened");
			wait_for([&] { return !fetch.status().startsWith("reading"); }, 200000);
			check(fetch.status().startsWith("done") && !store.lines("messenger", "700").isEmpty(),
			      QString("it is waited for, awake, and read (%1, after %2 s)").arg(fetch.status()).arg(took.elapsed() / 1000));
			check(count_asked(site, "/messages/t/700/") == loads + 1, "and loaded once, not begun again");
		}

		// **One that is gone**, which Facebook sends back to the list: every
		// time it is asked for is in the tally, and that is twice.
		{
			const int before = fetch.pace().in_the_hour();
			check(fetch.start("999", 0, &why), "a conversation that is gone is opened");
			wait_for([&] { return !fetch.status().startsWith("reading"); }, 200000);
			const int counted = fetch.pace().in_the_hour() - before, loads = count_asked(site, "/messages/t/999");
			check(fetch.status().startsWith("failed") && loads >= 1 && loads <= counted && counted <= 2,
			      QString("given up on, loaded %1 times and %2 counted (%3)").arg(loads).arg(counted).arg(fetch.status()));
		}

		// **Read again, only what is new** (2026-12-17): kept whole, so one
		// screen joins it and nothing older is asked for.
		const auto asks = [&] { return fetch.status().section(' ', 5, 5).toInt(); };
		int most = 0;
		check(fetch.start("500", messenger_fetch::k_all, &why), "the same conversation is read again");
		wait_for([&] { most = qMax(most, asks()); return !fetch.status().startsWith("reading"); }, 90000);
		check(fetch.status() == "done 200 start" && most == 1,
		      QString("kept whole, it is opened and no older line asked for (%1, %2 asks)").arg(fetch.status()).arg(most));
		// **Unless told to**, which is also how one is ended part of the way.
		const bool reads_on = fetch.start("500", messenger_fetch::k_all, &why, false, "on request", true) &&
		                      wait_for([&] { return asks() >= 4; }, 90000);
		check(reads_on,
		      QString("told to, it reads the kept lines again (%1)").arg(fetch.status()));
		fetch.cancel("the one who asked gave up");
		const int at_end = fetch.pace().in_the_hour();
		spin(8000);
		check(fetch.status() == "failed: the one who asked gave up" && fetch.pace().in_the_hour() == at_end,
		      QString("ended, nothing more is asked (%1)").arg(fetch.status()));
		// **The limit of one reading**, and of the hour.
		fetch.pace().per_reading = 3;
		fetch.start("500", messenger_fetch::k_all, &why, false, "on request", true);
		wait_for([&] { return !fetch.status().startsWith("reading"); }, 90000);
		check(fetch.status() == "done 200 limit", QString("a reading ends at its limit of asks (%1)").arg(fetch.status()));
		fetch.pace().per_reading = 240;
		fetch.pace().per_hour = fetch.pace().in_the_hour() + 2;
		fetch.start("500", messenger_fetch::k_all, &why, false, "on request", true);
		const bool waits = wait_for([&] { return fetch.status().contains(" until "); }, 90000);
		check(waits && !fetch.pace().may_ask(), QString("and waits where the hour's are used up (%1)").arg(fetch.status()));
		fetch.cancel("enough");
		const bool none = !fetch.start("500", 0, &why);
		check(none && why.contains("limit"), QString("with none left, none starts (%1)").arg(why));
		fetch.pace().per_hour = 100000;
		// **Nobody asking after it**: the command was killed.
		fetch.pace().min_delay_ms = fetch.pace().max_delay_ms = 20000;
		fetch.start("500", messenger_fetch::k_all, &why, false, "on request", true);
		fetch.still_wanted();
		wait_for([&] { return !fetch.status().startsWith("reading"); }, 3 * messenger_fetch::k_wanted_ms);
		check(fetch.status() == "failed: whoever asked for it has gone",
		      QString("a reading nobody asks after is ended (%1)").arg(fetch.status()));
		fetch.pace().min_delay_ms = fetch.pace().max_delay_ms = 0;

		// **Its photo, full size, on disk** (reported 2026-12-13): the
		// stand-in's line 37 holds one, 200 by 150, decrypted into a blob.
		const QString file = photo_dir.filePath("500/mid.500.37-0.png");
		const QImage written(file);
		const QJsonArray listed = store.line_extra("messenger", "500", "mid.500.37", "photos").toArray();
		{
			QFile own(file);
			check(own.open(QIODevice::ReadOnly) && own.read(4) == QByteArray("\x89PNG", 4),
			      "the photo is the page's own file, not redrawn and re-encoded");
			// **No count on what is kept** (holder, 2026-12-14: "no arbitrary
			// limits"): line 36 holds fifteen.
			const QJsonArray many = store.line_extra("messenger", "500", "mid.500.36", "photos").toArray();
			int on_disk = 0;
			for (int k = 0; k < 15; ++k)
				on_disk += QImage(photo_dir.filePath(QString("500/mid.500.36-%1.png").arg(k))).width() == 200;
			// **A data: photo, which the page's policy will not let a script
			// fetch** (the 0.72-022 trial: 155 of 376 written).
			const QImage from_data(photo_dir.filePath("500/mid.500.35-0.png"));
			check(from_data.width() == 120 && from_data.pixelColor(5, 5) == QColor(0, 255, 0),
			      QString("a photo held as a data: address is written too (%1x%2)")
			          .arg(from_data.width()).arg(from_data.height()));
			check(many.size() == 15 && on_disk == 15,
			      QString("a message's fifteen photos all kept (%1 listed, %2 on disk)").arg(many.size()).arg(on_disk));
		}
		check(written.width() == 200 && written.height() == 150,
		      QString("the photo is written at its own size (%1x%2)").arg(written.width()).arg(written.height()));
		check(listed.size() == 1 && listed.at(0).toObject().value("file").toString() == "500/mid.500.37-0.png",
		      QString("and listed on its line (%1)").arg(listed.size()));
		message_store::export_query lines_q;
		lines_q.site = "messenger";
		lines_q.thread = "500";
		lines_q.photo_dir = photo_dir.path();
		bool exported = false;
		for (const QByteArray &row : store.export_lines(lines_q).split('\n'))
			if (row.contains("mid.500.37"))
				exported = QJsonDocument::fromJson(row).object().value("photo_files").toArray()
				             .at(0).toString() == file;
		check(exported, "and the export gives its full path");

		// **The page's shape, without its words** (#site-app-export): the
		// stand-in's labels say "Message sent 7:02 AM by Ben Ek: line 37".
		QFile shape(photo_dir.filePath("500/structure.jsonl"));
		const QByteArray rows = shape.open(QIODevice::ReadOnly) ? shape.readAll() : QByteArray();
		const int count = int(rows.count('\n'));
		check(count >= 150, QString("a shape for each message read (%1)").arg(count));
		check(rows.contains("Message sent") && rows.contains("7:02") && rows.contains("Xxx Xx"),
		      "Messenger's own words and the clock kept, a name masked to its shape");
		check(!rows.contains("Ben") && !rows.contains("line 3"),
		      "and no name or message word left in it");
	}

	// **What a conversation holds, fetched with no window** (holder,
	// 2026-12-14, #messenger-download): after a look reads the list, a
	// conversation with nothing unread is opened and read; one unread never.
	section("conversations fetched in the background, never an unread one");
	{
		// A call is kept by when it began and listed by when it ended.
		const QDateTime began = QDateTime::fromSecsSinceEpoch(QDateTime::currentSecsSinceEpoch() - 7200);
		const auto      row   = [&](int minutes) {
			site_thread t;
			t.id   = "1";
			t.last = { began.addSecs(minutes * 60), site_time::precision::minute };
			return t;
		};
		site_line call;
		call.id   = QStringLiteral("msgr.%1").arg((quint64(began.toMSecsSinceEpoch()) << 22) / 1000 + 1);
		call.when = { began, site_time::precision::minute };
		site_line said = call;
		said.id = "mid.1";
		using seen = messenger_download::last_read;
		const auto newer = &messenger_download::has_newer;
		check(newer(row(70), { call }, seen{}) && !newer(row(70), { call }, seen{ row(70).last.when, 0 }),
		      "a long call read once is not read again for having ended later than it began");
		check(newer(row(75), { call }, seen{ row(70).last.when, 1 }), "a line after it is");
		check(!newer(row(70), { said }, seen{ row(70).last.when, 1 }) && newer(row(75), { said }, seen{ row(70).last.when, 1 }),
		      "one that brought nothing is left until it moves");
		check(!newer(row(75), { said }, seen{ row(70).last.when, 3 }), "and for the run after three");
		messenger_fetch fetch(&host, &messenger, &store);
		// The stand-in may be asked as fast as it answers.
		fetch.pace().min_delay_ms = fetch.pace().max_delay_ms = 0;
		fetch.pace().per_hour = 100000;
		messenger_download download(&host, &messenger, &store, &fetch);
		host.command("list");
		wait_for([&] { return !store.threads("messenger").isEmpty(); }, 10000);
		const bool ben_unread = store.thread("messenger", "200").unread;
		QStringList read;
		QObject::connect(&download, &messenger_download::busy_changed, [&](bool busy) {
			if (busy)
				read << fetch.thread();
		});
		// **Minimal** (holder, 2026-12-14): Ana's conversation has been
		// read; with nothing moved since, a look reads nothing more.
		// Ana's conversation has lines the store does not hold -- as when
		// a line came and was read on the phone -- and Ben's is unread.
		store.keep_newest("messenger", "100", 0);
		const messenger_download::choice moved = download.next();
		check(ben_unread && !moved.thread.isEmpty(),
		      QString("one that moved is chosen (%1, %2)").arg(moved.thread, moved.why));
		download.set_on(true);   // on, with the page already on the list
		const bool started = wait_for([&] { return download.busy(); }, 30000);
		const bool ended = started && wait_for([&] { return !download.busy(); }, messenger_fetch::k_ceiling_ms);
		check(started && ended && fetch.status().startsWith("done"),
		      QString("a look's list starts a reading, and it ends (%1)").arg(fetch.status()));
		spin(messenger_download::k_settle_ms + 1000);
		wait_for([&] { return !download.busy(); }, messenger_fetch::k_ceiling_ms);
		download.set_on(false);
		check(read.contains("100") && read.count("100") == 1,
		      QString("what moved is read, each once a look (%1)").arg(read.join(',')));
		// Unread ones are read too (holder, 2026-12-14), and stay unread:
		// a page nobody sees marks nothing seen.
		check(!ben_unread || store.thread("messenger", "200").unread,
		      "and an unread conversation stays unread on Facebook for it");
	}

	// **The shape of a conversation the person opens** (holder, 2026-12-14:
	// no --force, which would mark unread messages seen): `hydra --messages
	// --structure` arms the window, and the next conversation opened there
	// is recorded, and only it.
	section("the shape of the next conversation opened in the window");
	{
		QFile::remove(photo_dir.filePath("300/structure.jsonl"));
		QFile::remove(photo_dir.filePath("100/structure.jsonl"));
		QFile::remove(photo_dir.filePath("100/mid.100.37-0.png"));
		QFile::remove(photo_dir.filePath("100/mid.100.37-v0.mp4"));
		messenger_window w(&host, &messenger, &store);
		w.resize(900, 640);
		w.show();
		spin(300);
		w.record_structure_next();
		check(w.structure_armed() && w.structure_thread().isEmpty(),
		      "armed, and nothing recorded before a conversation is opened");
		w.show_thread("300");
		const bool wrote = wait_for([&] {
			return QFileInfo(photo_dir.filePath("300/structure.jsonl")).size() > 0;
		}, 20000);
		check(wrote && w.structure_thread() == "300" && !w.structure_armed(),
		      QString("the conversation opened is recorded (%1 bytes)")
		          .arg(QFileInfo(photo_dir.filePath("300/structure.jsonl")).size()));
		// **A picture drawn behind the log from outside it** (the
		// 0.72-018 trial: a conversation's background not shown): 300's is
		// a pseudo-element of the main area.
		const bool behind = wait_for([&] {
			return messenger.looks_of("300").background.path() == "/theme/leaves.png";
		}, 10000);
		check(behind, QString("a background drawn from outside the log is found (%1)")
		                  .arg(messenger.looks_of("300").background.toString()));
		// The background may be known from an earlier look, so the file is
		// what is waited for.
		QByteArray shape;
		wait_for([&] {
			QFile recorded(photo_dir.filePath("300/structure.jsonl"));
			shape = recorded.open(QIODevice::ReadOnly) ? recorded.readAll() : QByteArray();
			return shape.contains("\"id\":\"backdrop\"");
		}, 10000);
		check(shape.contains("\"id\":\"backdrop\"") && shape.contains("\"before\":\"url\""),
		      "and what lies behind the log is in the recorded shape");
		w.show_thread("100");
		spin(4000);
		check(w.structure_thread().isEmpty() &&
		          !QFileInfo::exists(photo_dir.filePath("100/structure.jsonl")),
		      "and the next one opened is not");
		// **Its photos written as it is looked at** (the 0.72-018 trial:
		// only `--read` wrote them): the stand-in's 100 has one, line 37.
		const QString photo = photo_dir.filePath("100/mid.100.37-0.png");
		const bool shown = wait_for([&] { return QImage(photo).width() == 200; }, 15000);
		check(shown, "a conversation opened in the window has its photos written at full size");
		// **And its videos, whole** (holder, 2026-12-14): 100's line 37
		// holds 5 MB, read by the page in pieces.
		const QString video = photo_dir.filePath("100/mid.100.37-v0.mp4");
		const bool whole = wait_for([&] { return QFileInfo(video).size() == 5 * 1024 * 1024 + 123; }, 30000);
		QFile vf(video);
		const QByteArray vb = vf.open(QIODevice::ReadOnly) ? vf.readAll() : QByteArray();
		bool same = vb.size() == 5 * 1024 * 1024 + 123;
		for (int i = 0; same && i < vb.size(); i += 4099)
			same = quint8(vb.at(i)) == quint8((i * 7 + 3) & 255);
		const QJsonArray vlisted = store.line_extra("messenger", "100", "mid.100.37", "videos").toArray();
		check(whole && same && !QFileInfo::exists(video + ".part") && vlisted.size() == 1,
		      QString("and its videos, whole, listed on their line (%1 bytes, %2 listed)")
		          .arg(QFileInfo(video).size()).arg(vlisted.size()));
		message_store::export_query vq;
		vq.site = "messenger";
		vq.thread = "100";
		vq.photo_dir = photo_dir.path();
		bool vexported = false;
		for (const QByteArray &row : store.export_lines(vq).split('\n'))
			if (row.contains("mid.100.37"))
				vexported = QJsonDocument::fromJson(row).object().value("video_files").toArray()
				              .at(0).toString() == video;
		check(vexported, "and the export gives the video's full path");
		// **A shared video's link is kept** (holder, 2026-12-15): line 39
		// is a card through Facebook's redirect, beside a profile link.
		{
			const QJsonArray held = store.line_extra("messenger", "100", "mid.100.39", "links").toArray();
			check(held.size() == 1 && held.at(0).toString() == "https://www.facebook.com/reel/1234567890",
			      QString("a shared video's link is kept, unwrapped, a profile's not (%1)")
			        .arg(QString::fromUtf8(QJsonDocument(held).toJson(QJsonDocument::Compact))));
		}
		// **A click opens what the line holds** (holder, 2026-12-15: "we
		// can't click on photos to see full size, nor on videos to watch
		// them"): line 37 has a photo and a video, so a menu of both.
		{
			QListView *rows = nullptr;
			for (QListView *l : w.findChildren<QListView *>())
				if (l->accessibleName() == "Messages")
					rows = l;
			QModelIndex line37;
			for (int i = 0; rows && i < rows->model()->rowCount(); ++i)
				if (rows->model()->index(i, 0).data(messenger_cards::line_key_role).toString() == "mid.100.37")
					line37 = rows->model()->index(i, 0);
			QStringList offered;
			QString viewer_said;
			QUrl played;
			const QMetaObject::Connection watch =
			  QObject::connect(&w, &messenger_window::open_link, [&played](const QUrl &u) { played = u; });
			const auto pick = [&](const QString &which) {
				QTimer::singleShot(800, [&, which] {
					auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
					if (!menu)
						return;
					offered.clear();
					QAction *chosen = nullptr;
					for (QAction *a : menu->actions()) {
						offered << a->text();
						if (a->text().startsWith(which))
							chosen = a;
					}
					QTimer::singleShot(800, [&] {
						for (QWidget *top : QApplication::topLevelWidgets())
							if (auto *d = qobject_cast<QDialog *>(top); d && d->isVisible() && d->windowTitle() == "Photos") {
								for (QLabel *l : d->findChildren<QLabel *>())
									if (l->text().contains(" of "))
										viewer_said = l->text();
								d->reject();
							}
					});
					if (chosen)
						chosen->trigger();
					menu->close();
				});
				if (line37.isValid())
					emit rows->clicked(line37);
				spin(2500);
			};
			pick("View photos");
			check(line37.isValid() && offered.size() >= 2 && offered.contains("View photos") &&
			          offered.contains("Play the video"),
			      QString("a click on a line with a photo and a video offers both (%1)").arg(offered.join(" | ")));
			check(viewer_said.startsWith("1 of 1") && viewer_said.contains("200"),
			      QString("and its photo opens large, at the size kept on disk (%1)").arg(viewer_said));
			pick("Play the video");
			check(played.isLocalFile() && played.toLocalFile() == video,
			      QString("and its video plays from the kept file (%1)").arg(played.toString()));
			QObject::disconnect(watch);
		}
		// And not encoded again when it is opened again: the page is told
		// which are on disk.
		const QDateTime written = QFileInfo(photo).lastModified();
		w.show_thread("300");
		spin(1500);
		w.show_thread("100");
		spin(5000);
		check(shown && QFileInfo(photo).lastModified() == written,
		      "and one already written is not written again");
		// **A picture on a layer that takes no pointer events** (the
		// holder's conversation with a duck and a rabbit, 2026-12-15: five
		// readings said "background none found"): a hit test never
		// returns such a layer, so the search has to walk the page.
		w.show_thread("500");
		const bool layered = wait_for([&] {
			return messenger.looks_of("500").background.path() == "/theme/leaves.png";
		}, 10000);
		check(layered, QString("a background on a layer that takes no pointer events is found (%1)")
		                   .arg(messenger.looks_of("500").background.toString()));
		// **The photos past the tiles** (holder, 2026-12-15: "the 6 photos
		// she just sent are only 4"): 500's line 34 says six and draws four;
		// the rest come through its viewer.
		{
			const auto colour_of = [&](int k) {
				for (const char *ext : { ".png", ".jpg" }) {
					const QImage im(photo_dir.filePath(QString("500/mid.500.34-%1%2").arg(k).arg(QLatin1String(ext))));
					if (!im.isNull())
						return QColor(im.pixel(im.width() / 2, im.height() / 2));
				}
				return QColor();
			};
			const bool all6 = wait_for([&] { return colour_of(4).isValid() && colour_of(5).isValid(); }, 25000);
			check(all6 && colour_of(4).red() > 200 && colour_of(4).blue() > 200 && colour_of(4).green() < 60 &&
			          colour_of(5).green() > 200 && colour_of(5).blue() > 200 && colour_of(5).red() < 60,
			      QString("the two photos past the tiles are taken through the viewer, each its own (%1, %2)")
			        .arg(colour_of(4).name(), colour_of(5).name()));
		}
		// **A picture with no address** (the duck and the rabbit, still none
		// found with the walk): 400's is a blob the page made; the page reads
		// it and hands it over, under an address of the site's own.
		{
			QImage handed;
			const QMetaObject::Connection got = QObject::connect(
			  &messenger, &messenger_app::picture, [&handed](const QUrl &at, const QImage &image) {
				  if (at.path().startsWith("/hydra-backdrop/"))
					  handed = image;
			  });
			w.show_thread("400");
			const bool blobbed = wait_for([&] {
				return messenger.looks_of("400").background.path() == "/hydra-backdrop/400" && !handed.isNull();
			}, 12000);
			QObject::disconnect(got);
			check(blobbed && handed.size() == QSize(64, 48) && QColor(handed.pixel(10, 10)).green() > 150,
			      QString("a blob picture behind the log is read by the page and handed over (%1, %2x%3)")
			        .arg(messenger.looks_of("400").background.toString()).arg(handed.width()).arg(handed.height()));
		}
		// **The top of a conversation says where its history stands**: 300,
		// read only near its newest, says older lines are not loaded; 500,
		// read to its start, shows the page's opening card.
		{
			QListView *rows = nullptr;
			for (QListView *l : w.findChildren<QListView *>())
				if (l->accessibleName() == "Messages")
					rows = l;
			const auto top_text = [&] {
				return rows && rows->model()->rowCount() ? rows->model()->index(0, 0).data().toString() : QString();
			};
			w.show_thread("300");
			const bool partial = wait_for([&] { return top_text().startsWith("Older messages not loaded"); }, 10000);
			check(partial, QString("a conversation not read to its start says so at the top (%1)").arg(top_text()));
			w.show_thread("500");
			const bool card = wait_for([&] { return top_text().contains("You're friends on Facebook"); }, 10000);
			check(card, QString("and one read to its start shows the opening card (%1)").arg(top_text().left(80)));
			// Each conversation's own card: just after a switch the page can
			// still hold the last one's (Ben's card was once kept for Ana).
			const QStringList ana = store.thread("messenger", "100").opening;
			check(!ana.isEmpty() && ana.first() == "Ana Lind" && !ana.contains("Ben Ek"),
			      QString("and a conversation keeps its own card, not the last one's (%1)").arg(ana.join(" / ")));
			w.show_thread("100");
			spin(1500);
		}
		// **Seen only when the person says so** (holder, 2026-12-14): Ben's
		// conversation, unread, read in the window, stays unread; Mark as
		// Seen marks it, as Facebook does for a page looked at.
		if (store.thread("messenger", "200").unread) {
			w.show_thread("200");
			spin(4000);
			check(store.thread("messenger", "200").unread && w.mark_seen_button()->isVisible(),
			      "an unread conversation read in the window stays unread, with Mark as Seen shown");
			w.mark_seen_button()->click();
			const bool marked = wait_for([&] { return !store.thread("messenger", "200").unread; }, 20000);
			check(marked && !w.mark_seen_button()->isVisible(),
			      "Mark as Seen marks it seen on the page, and the button goes");
		} else {
			check(false, "Ben's conversation is unread on the stand-in when the window opens it");
		}
	}

	section("a page that leaves the site wants the person");
	host.command("scan");
	if (web_view_backend *v = host.view())
		v->load(base.resolved(QUrl("/login/?next=%2Fmessages")));
	check(wait_for([&] { return host.current() == site_app_host::state::needs_you; }, 10000),
	      "a login page is reported, not read");
	// **It stayed there** (2026-12-11, the walk signed out): the window said
	// "open it in a tab, then come back", and coming back changed nothing.
	// Brought back, the window asks for the start address again.
	host.retry();
	check(wait_for([&] { return host.current() == site_app_host::state::reading; }, 15000),
	      "and asked again, it is back on the site and reading");

	section("a page that stopped working is tried again when asked");
	{
		// **Closing and opening the window did not**, with the page kept in
		// the background: the host outlives its window (2026-12-11). A site
		// that does not answer is what "failed" means here.
		QTcpServer gone;
		gone.listen(QHostAddress::LocalHost);
		const QUrl dead(QStringLiteral("http://127.0.0.1:%1/").arg(gone.serverPort()));
		gone.close();
		message_store kept;
		messenger_app dead_app(&kept, dead);
		site_app_host dead_host(&factory, &dead_app);
		dead_host.start();
		check(wait_for([&] { return dead_host.current() == site_app_host::state::failed; }, 15000),
		      "a site that does not answer: failed");
		int loading = 0;
		QObject::connect(&dead_host, &site_app_host::state_changed, [&loading](site_app_host::state st) {
			loading += st == site_app_host::state::loading;
		});
		dead_host.retry();
		check(loading == 1 && wait_for([&] { return dead_host.current() == site_app_host::state::failed; }, 15000),
		      "asked again, it loads again -- and, still unanswered, says so again");
		dead_host.stop();
	}

	host.stop();
	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
