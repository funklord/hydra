// The feed site app end to end, through the real engine, against a local
// stand-in for Facebook's feed.
//
// The stand-in serves the feed addresses with one story inline, as the real
// page does, and answers the page's scroll-time GraphQL fetch with streamed
// edges -- two stories and an ad per answer, shaped as the measured run's
// skeletons are (project.md, #site-app-feed-live). Checked: the main-world
// hook and the isolated relay hand both to the store, the ad never arrives,
// an answer past a megabyte still does, the page moves between the feed's
// addresses again and again without the crash the capture tool met, the
// diet holds, and the window shows what was read.
//
// What this cannot check is that the real feed still answers like this:
// try_feed_live and a logged-in page are for that.
#include "feed_app.h"
#include "feed_cards.h"
#include "feed_filter_dialog.h"
#include "feed_ties.h"
#include "feed_window.h"
#include "message_store.h"
#include "policy_engine.h"
#include "remote_images.h"
#include "qtwebengine_factory.h"
#include "request_filter.h"
#include "site_app.h"
#include "web_view_backend.h"

#include <QApplication>
#include <QBuffer>
#include <QCheckBox>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QHash>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QKeyEvent>
#include <QListWidget>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrlQuery>
#include <cstdio>
#include <functional>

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

// One story edge, shaped as the measured answers are; an ad as they are,
// with sponsored_data set and no creation time. `padding` makes it long.
static QByteArray story(const QString &id, qint64 created, bool ad = false, int padding = 0) {
	return QString(R"({"cursor":"c","node":{"__typename":"Story","id":"node-%1","post_id":"%1",)"
	               R"("creation_time":%2,"permalink_url":"https://www.facebook.com/p/%1",)"
	               R"("actors":[{"__typename":"User","name":"Author %1"}],)"
	               R"("comet_sections":{"content":{"story":{"message":{"text":"words of %1"}}},)"
	               R"("feedback":{"story":{"story_ufi_container":{"story":{"sponsored_data":%3}}}}},)"
	               R"("padding":"%4"}})")
	    .arg(id, ad ? QStringLiteral("null") : QString::number(created),
	         ad ? QStringLiteral(R"({"ad_id":"7"})") : QStringLiteral("null"),
	         QString(padding, QLatin1Char('x')))
	    .toUtf8();
}

// Serves the feed's addresses and its GraphQL endpoint, writing down every
// path it was asked for.
class fixture_feed : public QTcpServer {
public:
	QStringList asked;
	int answers = 0;
	int pictures = 0;
	QHash<QString, int> mutations;   // what a story page sent: react, comment
	int comment_pages = 0;           // comment answers asked for
	int sorted_pages = 0;            // ... on the post behind a sort menu
	int reply_pages = 0;             // replies asked for there
	qint64 now = QDateTime::currentSecsSinceEpoch();

protected:
	void incomingConnection(qintptr fd) override {
		auto *s = new QTcpSocket(this);
		s->setSocketDescriptor(fd);
		connect(s, &QTcpSocket::readyRead, s, [this, s] {
			if (s->property("answered").toBool()) {
				s->readAll();   // the rest of a POST body
				return;
			}
			s->setProperty("answered", true);
			const QByteArray head = s->readAll();
			const QUrl url(QString::fromUtf8(head.split(' ').value(1)));
			asked << url.toString();
			const QString f = QUrlQuery(url).queryItemValue("filter");
			QByteArray body, type = "text/html; charset=utf-8";
			if (url.path() == "/" && f == "signedout") {
				// Facebook's sign-in form, at the feed's own address.
				body = "<!doctype html><html><body><form action=\"/login/\">"
				       "<input name=email><input type=password name=pass>"
				       "</form></body></html>";
			} else if (url.path() == "/") {
				const QString src = f.isEmpty() ? QStringLiteral("home") : f;
				// The first screen inline, nested as the page's bootstrap is.
				const QByteArray inline_data =
				  R"({"require":[["ScheduledServerJS","handle",null,[{"__bbox":{"result":)"
				  R"({"data":{"viewer":{"news_feed":{"edges":[)" + story(src + "-0", now - 60) +
				  "]}}}}}}]]]}";
				body = "<!doctype html><html><head><title>Feed</title></head><body>"
				       "<img src=\"/avatar/a.png\" width=40 height=40>"
				       "<div style=\"height:40000px\">feed</div>"
				       "<script type=\"application/json\">" + inline_data + "</script>"
				       "<script>(function(){var f=new URLSearchParams(location.search).get('filter')||'home';"
				       "var n=0,busy=false;addEventListener('scroll',function(){if(busy)return;busy=true;"
				       "fetch('/api/graphql/?f='+f+'&n='+(++n),{method:'POST',"
				       "body:'fb_api_req_friendly_name=CometNewsFeedPaginationQuery'})"
				       ".then(function(r){return r.text();}).then(function(){busy=false;},"
				       "function(){busy=false;});});})();</script></body></html>";
			} else if (url.path().startsWith("/p/sorted")) {
				// A post whose comments are behind its sort menu and in a box
				// of their own, as the real one's are (measured 2026-12-04):
				// "Most relevant" opens a menu of three, only its "All
				// comments" asks for them, and then scrolling the box to its
				// end asks for the next ones -- no button, and the window's
				// scroll reaches nothing.
				body = "<!doctype html><html><body><div role=\"main\"><p>the story</p>"
				       "<div role=\"button\" id=\"sort\">Most relevant</div>"
				       "<div id=\"list\" style=\"height:200px;overflow-y:auto\"></div>"
				       "</div><script>"
				       "var page=0,busy=false,sort=document.getElementById('sort'),list=document.getElementById('list');"
				       "var ask=function(){busy=true;page++;fetch('/api/graphql/?s=1&c='+page,{method:'POST',"
				       "body:'fb_api_req_friendly_name=CommentsListComponentsPaginationQuery'})"
				       ".then(function(r){return r.text();}).then(function(){"
				       "for(var i=0;i<2;i++){var a=document.createElement('div');a.setAttribute('role','article');"
				       "a.setAttribute('aria-label','Comment by Commenter '+page+'-'+i);a.style.height='150px';"
				       "a.textContent='comment';var rb=document.createElement('div');rb.setAttribute('role','button');"
				       "rb.textContent='View 1 reply';rb.dataset.p=page+'-'+i;rb.addEventListener('click',function(){"
				       "fetch('/api/graphql/?r='+this.dataset.p,{method:'POST',"
				       "body:'fb_api_req_friendly_name=Depth1CommentsListPaginationQuery'});});"
				       "a.appendChild(rb);list.appendChild(a);}busy=false;});};"
				       "list.addEventListener('scroll',function(){"
				       "if(!busy&&page&&list.scrollTop+list.clientHeight>=list.scrollHeight-10)ask();});"
				       "sort.addEventListener('click',function(){if(document.querySelector('[role=menu]'))return;"
				       "var menu=document.createElement('div');menu.setAttribute('role','menu');"
				       "['Most relevant\\nFriends first','Newest\\nNewest first','All comments\\nEvery comment'].forEach(function(t,i){"
				       "var it=document.createElement('div');it.setAttribute('role','menuitem');it.innerText=t;"
				       "it.addEventListener('click',function(){menu.remove();if(i===2){sort.textContent='All comments';ask();}});"
				       "menu.appendChild(it);});document.body.appendChild(menu);});"
				       "</script></body></html>";
			} else if (url.path().startsWith("/p/")) {
				// A story's own page, as the real one is for this purpose
				// (measured 2026-12-05): the post in a [role=dialog] over a
				// [role=main] holding an undrawn Like and, drawn but marked
				// aria-hidden behind the dialog, another post with a Like of
				// its own; the dialog's Like drawn only after three seconds
				// (both measured 2026-12-05), labelled as a post's page
				// labels it, beside the
				// reaction picker's button, a
				// comment with a Like of its own, and the dialog's Like
				// button and comment box each sending its
				// own request when used -- the comment box taking only
				// beforeinput, as an editor keeping its own state does.
				body = "<!doctype html><html><body><div role=\"main\">"
				       "<div role=\"button\" aria-label=\"Like\" style=\"display:none\">Like</div>"
				       "<div aria-hidden=\"true\"><p>another post</p>"
				       "<div role=\"button\" aria-label=\"React with Like to Some One's post\" id=\"behind\">Like</div>"
				       "<div role=\"textbox\" contenteditable=\"true\" aria-label=\"Write a comment\" style=\"min-height:20px\"></div></div></div>"
				       "<div role=\"dialog\">"
				       "<p>the story</p><div role=\"button\" aria-label=\"React with Like to A Page's post\" id=\"like\""
				       " style=\"display:none\">Like</div>"
				       "<div role=\"button\" aria-label=\"React to A Page's post\" id=\"picker\">...</div>"
				       "<div role=\"textbox\" contenteditable=\"true\" aria-label=\"Write a comment\" id=\"c\"></div>"
				       "<div role=\"button\" id=\"show\">4 comments</div>"
				       "<div role=\"article\" aria-label=\"Comment by Someone\">a comment"
				       "<div role=\"button\" aria-label=\"Like\">Like</div></div>"
				       "</div><script>"
				       // The closing slash dropped on arrival, as a video's
				       // page does (2026-12-05); /p/moved goes elsewhere.
				       "if(location.pathname==='/p/moved')history.replaceState(null,'','/q/elsewhere');"
				       "else if(/.\\/$/.test(location.pathname))"
				       "history.replaceState(null,'',location.pathname.replace(/\\/+$/,'')+location.search);"
				       // Comments behind a click, as on Facebook: the first
				       // press asks for two, and a "View more comments" then
				       // appears for the next two.
				       "var page=0,show=document.getElementById('show');show.addEventListener('click',function(){"
				       "page++;fetch('/api/graphql/?c='+page,{method:'POST',body:'fb_api_req_friendly_name=CommentListComponentsRootQuery'})"
				       ".then(function(r){return r.text();}).then(function(){"
				       "if(page===1){var m=document.createElement('div');m.setAttribute('role','button');"
				       "m.textContent='View more comments';m.addEventListener('click',function(){show.click();});"
				       "show.parentNode.appendChild(m);}});});"
				       "var tell=function(m){fetch('/api/graphql/?m='+m,{method:'POST',"
				       "body:'fb_api_req_friendly_name='+(m==='react'?'CometUFIFeedbackReactMutation':'useCometUFICreateCommentMutation')});};"
				       // Reacted to already, as /p/liked and /p/loved say:
				       // the button then offers to remove the reaction.
				       "var like=document.getElementById('like');"
				       "if(/^\\/p\\/liked/.test(location.pathname))like.setAttribute('aria-label',\"Remove Like A Page's post\");"
				       "if(/^\\/p\\/loved/.test(location.pathname))like.setAttribute('aria-label',\"Remove Love A Page's post\");"
				       "like.addEventListener('click',function(){"
				       "like.setAttribute('aria-label','Remove Like');tell('react');});"
				       "document.getElementById('picker').addEventListener('click',function(){tell('picker');});"
				       "document.getElementById('behind').addEventListener('click',function(){tell('behind');});"
				       "setTimeout(function(){like.style.display='';},3000);"
				       // Like Facebook's Lexical editor (2026-12-04): text is
				       // taken in beforeinput and drawn a moment later, and
				       // what changes the DOM otherwise -- execCommand, which
				       // raises no beforeinput -- is put back.
				       "var c=document.getElementById('c'),typed='',model='';"
				       "c.addEventListener('input',function(){if(c.innerText.trim()!==model.trim())c.innerText=model;});"
				       "c.addEventListener('beforeinput',function(e){e.preventDefault();var t=e.inputType,d=e.data||'';"
				       "setTimeout(function(){if(t==='insertText')model+=d;else if(t==='insertLineBreak')model+='\\n';"
				       "else if(t.indexOf('delete')===0)model='';c.innerText=model;typed=model.trim();},150);});"
				       "c.addEventListener('keydown',function(e){if(e.key==='Enter'&&typed){e.preventDefault();"
				       "tell('comment');c.textContent='';typed='';model='';}});"
				       "</script></body></html>";
			} else if (url.path().startsWith("/img/")) {
				// A picture of one colour, the colour its name says, so a
				// drawn card can be checked for it.
				++pictures;
				QImage img(320, 200, QImage::Format_RGB32);
				img.fill(url.path().contains("red") ? Qt::red : Qt::blue);
				QBuffer buf(&body);
				buf.open(QIODevice::WriteOnly);
				img.save(&buf, "PNG");
				type = "image/png";
			} else if (url.path() == "/api/graphql/" && QUrlQuery(url).hasQueryItem("c")) {
				const int n = QUrlQuery(url).queryItemValue("c").toInt();
				const bool sorted = QUrlQuery(url).hasQueryItem("s");
				++(sorted ? sorted_pages : comment_pages);
				QStringList edges;
				for (int i = 0; i < 2; ++i)
					edges << QString(R"({"cursor":null,"node":{"__typename":"Comment","id":"%4-%1-%2",)"
					                 R"("created_time":%3,"depth":0,"author":{"name":"Commenter %1-%2"},)"
					                 R"("body":{"text":"comment %1-%2"},%5"x":0}})")
					           .arg(n).arg(i).arg(now - 600 + n * 60 + i)
					           .arg(sorted ? QStringLiteral("cs") : QStringLiteral("cm"))
					           .arg(sorted ? QStringLiteral(R"("feedback":{"replies_fields":{"total_count":1}},)")
					                       : QString());
				body = QString(R"({"data":{"node":{"comment_rendering_instance_for_feed_location":)"
				               R"({"comments":{"edges":[%1]}}}}})").arg(edges.join(',')).toUtf8();
				type = "application/json";
			} else if (url.path() == "/api/graphql/" && QUrlQuery(url).hasQueryItem("r")) {
				// One reply to the comment the button sat under, naming it.
				const QString of = QUrlQuery(url).queryItemValue("r");
				++reply_pages;
				body = QString(R"({"data":{"node":{"replies_connection":{"edges":[{"node":{"__typename":"Comment",)"
				               R"("id":"re-%1","created_time":%2,"depth":1,"comment_direct_parent":{"id":"cs-%1"},)"
				               R"("author":{"name":"Replier %1"},"body":{"text":"reply %1"}}}]}}}})")
				         .arg(of).arg(now - 30).toUtf8();
				type = "application/json";
			} else if (url.path() == "/api/graphql/" && QUrlQuery(url).hasQueryItem("m")) {
				++mutations[QUrlQuery(url).queryItemValue("m")];
				body = R"({"data":{}})";
				type = "application/json";
			} else if (url.path() == "/api/graphql/") {
				++answers;
				const QString src = QUrlQuery(url).queryItemValue("f");
				const QString n = QUrlQuery(url).queryItemValue("n");
				// Older as the page scrolls on, as a newest-first feed is.
				const qint64 at = now - 3600 * n.toInt();
				// The first past the bridge's default megabyte.
				const QByteArray first = story(src + "-" + n + "-a", at, false,
				                               n == "1" ? 1500000 : 0);
				body = R"({"data":{"viewer":{"news_feed":{"edges":[)" + first + "]}}}}\n" +
				       R"({"label":"x","data":)" + story(src + "-" + n + "-ad", 0, true) + "}\n" +
				       R"({"label":"x","data":)" + story(src + "-" + n + "-b", at - 600) + "}\n" +
				       R"({"label":"x","data":{"page_info":{"end_cursor":"c"}}})";
				type = "application/json";
			}
			if (body.isEmpty())
				s->write("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
			else
				s->write("HTTP/1.1 200 OK\r\nContent-Type: " + type + "\r\nContent-Length: " +
				         QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
			s->disconnectFromHost();
		});
		connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
	}
};

// The feed as built, but quick to let its page go, so a suite need not
// wait the minute.
class quick_feed : public feed_app {
public:
	using feed_app::feed_app;
	int discard_after_ms() const override { return 2000; }
};

static QStringList ids(const message_store &s, const char *source) {
	QStringList out;
	for (const site_line &l : s.lines("feed", source))
		out << l.id;
	return out;
}

int main(int argc, char **argv) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
	QApplication app(argc, argv);

	fixture_feed site;
	if (!site.listen(QHostAddress::LocalHost, 0)) {
		std::printf("no port\n");
		return 1;
	}
	const QUrl base(QStringLiteral("http://127.0.0.1:%1/").arg(site.serverPort()));

	policy_engine       policy;
	request_filter      filter(&policy);
	qtwebengine_factory factory(&filter);
	message_store       store;
	feed_app            feed(&store, base);
	site_app_host       host(&factory, &feed);
	QSignalSpy          moved(&feed, &feed_app::source_changed);

	section("Favorites: the inline first screen, then what scrolling fetches");
	host.start();
	check(wait_for([&] { return host.current() == site_app_host::state::reading; }, 20000),
	      "the page loads and is read");
	{
		const bool done = wait_for([&] { return ids(store, "favorites").contains("favorites-0"); }, 10000);
		check(done, QString("the story served inline arrives (%1)").arg(ids(store, "favorites").join(',')));
	}
	check(moved.count() >= 1 && moved.last().at(0).toString() == "favorites",
	      "the page says which source it is on");
	host.command("more");
	{
		const bool done = wait_for([&] { return ids(store, "favorites").size() == 3; }, 10000);
		check(done, QString("an answer's two stories arrive, one of them past a megabyte (%1)")
		              .arg(ids(store, "favorites").join(',')));
	}
	check(!ids(store, "favorites").contains("favorites-1-ad") && feed.ads_dropped() == 1,
	      QString("its ad does not (%1 left out)").arg(feed.ads_dropped()));
	check(ids(store, "favorites").join(',') == "favorites-1-b,favorites-1-a,favorites-0",
	      QString("kept oldest first (%1)").arg(ids(store, "favorites").join(',')));
	const site_line top = store.lines("feed", "favorites").value(2);
	check(top.sender == "Author favorites-0" && top.text == "words of favorites-0" &&
	          top.link == "https://www.facebook.com/p/favorites-0" &&
	          top.when.when.toSecsSinceEpoch() == site.now - 60,
	      "with author, words, link and the page's own time");

	section("between the feed's addresses, again and again");
	// **The capture tool crashed (SIGSEGV) on its third address in one
	// view.** A site app moves its one page between sources for as long as
	// its window is open, so it is moved here eight times.
	const char *tour[] = { "friends", "all", "favorites", "friends", "all", "friends",
		                     "favorites", "friends" };
	int arrived = 0;
	for (const char *src : tour) {
		const int before = int(moved.count());
		host.command("source", { { "source", src } });
		if (wait_for([&] { return moved.count() > before && moved.last().at(0).toString() == src; },
		             15000))
			++arrived;
		wait_for([&] { return host.current() == site_app_host::state::reading; }, 10000);
	}
	check(arrived == 8, QString("the page went to each of eight sources in turn (%1)").arg(arrived));
	check(host.current() == site_app_host::state::reading, "and is still being read");
	check(ids(store, "friends").contains("friends-0") && ids(store, "all").contains("all-0"),
	      "each source's first screen is kept under its own name");
	host.command("more");
	{
		const bool done = wait_for([&] { return ids(store, "friends").contains("friends-1-a"); }, 10000);
		check(done, QString("and scrolling reads the source the page is on (%1)")
		              .arg(ids(store, "friends").join(',')));
	}

	section("Home is never kept");
	host.view()->load(base);
	wait_for([&] { return site.asked.contains("/"); }, 10000);
	spin(5000);
	check(ids(store, "home").isEmpty(), "the ranked feed with its ads is read past");

	section("the window shows what was read");
	{
		host.command("source", { { "source", "favorites" } });
		wait_for([&] { return moved.last().at(0).toString() == "favorites"; }, 15000);
		const int answers_before = site.answers;
		feed_window w(&host, &feed, &store);
		w.resize(900, 700);
		w.show();
		spin(300);
		QListWidget *sources = nullptr, *stories = nullptr;
		for (QListWidget *l : w.findChildren<QListWidget *>())
			(l->accessibleName() == "Sources" ? sources : stories) = l;
		check(sources && sources->count() == 6 && sources->currentRow() == 0 &&
		          sources->item(0)->text().startsWith("Favorites"),
		      QString("Favorites, Friends, Groups, Pages, Everything and Filtered, Favorites chosen (%1)")
		        .arg(sources ? sources->item(0)->text() : QString()));
		check(stories && stories->count() >= 3 &&
		          stories->item(0)->text().startsWith("Author favorites-0") &&
		          stories->item(0)->data(feed_cards::fresh_role).toBool(),
		      QString("newest first, new in bold (%1)")
		        .arg(stories && stories->count() ? stories->item(0)->text().section('\n', 0, 0) : QString()));
		{
			const bool done = wait_for([&] { return site.answers >= answers_before + 2; }, 15000);
			check(done, QString("the window reads further by itself (%1 more answers)")
			              .arg(site.answers - answers_before));
		}
		QSignalSpy asked(&w, &feed_window::open_in_tab);
		stories->setCurrentRow(0);
		for (QPushButton *b : w.findChildren<QPushButton *>())
			if (b->text().contains("Tab"))
				b->click();
		check(asked.count() == 1 &&
		          asked.at(0).at(0).toUrl() == QUrl("https://www.facebook.com/p/favorites-0"),
		      "Open in a Tab asks for that story's own page");

		// **A story whole** (#site-app-feed-whole): its pictures fetched by
		// Qt and drawn in the card, and a click on each part doing what it
		// shows. Put straight into the store, newest, so it is the top card.
		{
			const QString img = QStringLiteral("http://127.0.0.1:%1/img/").arg(site.serverPort());
			w.images()->allow_test_host("127.0.0.1");
			site_line whole;
			whole.id = "whole-1";
			whole.sender = "Ed";
			whole.text = "two pictures";
			whole.link = "https://www.facebook.com/p/whole-1";
			whole.when.when = QDateTime::currentDateTime().addSecs(60);
			whole.when.how = site_time::precision::minute;
			whole.first_seen = QDateTime::currentDateTime();
			auto picture = [&img](const char *name) {
				return QJsonObject{ { "t", img + name }, { "b", img + name }, { "w", 320 }, { "h", 200 } };
			};
			QJsonObject link{ { "url", "https://example.org/news" }, { "title", "A headline" },
			                  { "domain", "example.org" }, { "image", "http://evil.example/track.png" } };
			whole.extra = QJsonObject{ { "to", "Allotments" }, { "reactions", 12 }, { "comments", 4 } };
			whole.extra.insert("pics", QJsonArray{ picture("red.png"), picture("blue.png") });
			whole.extra.insert("link", link);
			site_line clip = whole;
			clip.id = "whole-2";
			clip.text = "a video";
			clip.when.when = QDateTime::currentDateTime().addSecs(30);
			const QJsonObject video{ { "thumb", img + "blue.png" },
			                         { "play", "https://video.xx.fbcdn.net/hd.mp4" },
			                         { "page", "https://www.facebook.com/v/1" } };
			clip.extra = QJsonObject{ { "video", video } };
			store.take_lines("feed", "favorites", { clip, whole });
			spin(300);
			const bool got = wait_for([&] { return w.images()->fetched() >= 2; }, 10000);
			check(got && site.pictures == 2,
			      QString("the two pictures fetched by Qt, once each (%1 fetched, %2 asked)")
			        .arg(w.images()->fetched()).arg(site.pictures));
			check(w.images()->refused() >= 1,
			      "a picture from a server that is not Facebook's is not asked for");
			spin(300);
			auto *cards = qobject_cast<feed_cards::delegate *>(stories->itemDelegate());
			const QModelIndex top = stories->model()->index(0, 0);
			const feed_cards::layout l = cards->lay_out(stories->visualRect(top), stories->font(), top);
			const QImage drawn = stories->viewport()->grab().toImage();
			const bool red = l.pictures.size() == 2 &&
			                 QColor(drawn.pixel(l.pictures.at(0).center())) == QColor(Qt::red) &&
			                 QColor(drawn.pixel(l.pictures.at(1).center())) == QColor(Qt::blue);
			check(red, QString("the card draws them, side by side (%1 pictures laid out)").arg(l.pictures.size()));
			if (!qEnvironmentVariableIsEmpty("HYDRA_SHOTS"))
				w.grab().save(QString::fromLocal8Bit(qgetenv("HYDRA_SHOTS")) + "/feed-cards.png");
			check(!l.link.isEmpty() && !l.footer.isEmpty() && top.data(feed_cards::author_role) == "Ed",
			      "with the link's headline under the words and the counts under all");
			auto click = [&](const QPoint &at) {
				QMouseEvent press(QEvent::MouseButtonPress, at, stories->viewport()->mapToGlobal(at),
				                  Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
				QMouseEvent release(QEvent::MouseButtonRelease, at, stories->viewport()->mapToGlobal(at),
				                    Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
				QApplication::sendEvent(stories->viewport(), &press);
				QApplication::sendEvent(stories->viewport(), &release);
				spin(200);
			};
			click(l.pictures.at(1).center());
			const QList<feed_cards::picture_viewer *> viewers = w.findChildren<feed_cards::picture_viewer *>();
			check(viewers.size() == 1 && viewers.first()->current() == 1,
			      "a click on the second picture opens it, large");
			if (!viewers.isEmpty()) {
				QKeyEvent right(QEvent::KeyPress, Qt::Key_Right, Qt::NoModifier);
				QApplication::sendEvent(viewers.first(), &right);
				check(viewers.first()->current() == 0, "and Right steps on, round to the first");
				viewers.first()->close();
				spin(100);
			}
			QSignalSpy tabs(&w, &feed_window::open_in_tab);
			click(l.link.center());
			check(tabs.count() == 1 && tabs.at(0).at(0).toUrl() == QUrl("https://example.org/news"),
			      "a click on the link opens where it goes, in a tab");
			QSignalSpy plays(&w, &feed_window::play_video);
			const QModelIndex second = stories->model()->index(1, 0);
			const feed_cards::layout lv = cards->lay_out(stories->visualRect(second), stories->font(), second);
			click(lv.video.center());
			check(plays.count() == 1 && plays.at(0).at(0).toUrl() == QUrl("https://video.xx.fbcdn.net/hd.mp4"),
			      "a click on a video's still hands its file to the player");
		}

		// **The filters, through the window** (#feed-filter): a mute sends
		// Ed's two stories to Filtered with the reason under each, an echo
		// folds a second post of the same link into the first and names
		// who, and Show More brings one back. Kept sealed with the store.
		section("filtered, and saying why");
		{
			auto count_of = [&](QListWidget *l, const QString &prefix) {
				int n = 0;
				for (int i = 0; l && i < l->count(); ++i)
					n += l->item(i)->text().startsWith(prefix);
				return n;
			};
			const int before = stories->count();
			const int last = sources->count() - 1;
			check(count_of(stories, "Ed ·") == 2 && sources->count() == 6 &&
			        sources->item(last)->text() == "Filtered",
			      QString("Ed's two stories shown, and a Filtered list, empty (%1)")
			        .arg(sources->item(last)->text()));
			feed_rules r = w.filter().rules;
			r.people = QStringList{ "ed" };
			w.set_rules(r);
			check(count_of(stories, "Ed ·") == 0 && stories->count() == before - 2 &&
			        sources->item(last)->text() == "Filtered (2)",
			      QString("muted, both leave the list for Filtered (%1)").arg(sources->item(last)->text()));
			check(feed_rules::from_json(store.aux("feed", "filter")).people == QStringList{ "ed" },
			      "and the rule is kept with the store");
			sources->setCurrentRow(last);
			spin(200);
			const QString why = stories->count() ? stories->item(0)->data(feed_cards::why_role).toString()
			                                      : QString();
			check(stories->count() == 2 && why.contains("whom you muted"),
			      QString("Filtered lists them, each saying why (%1)").arg(why));
			w.teach("whole-1", false);
			check(stories->count() == 1, "Show More Like This brings one back");
			r = w.filter().rules;
			r.people.clear();
			r.shown_ids.clear();
			w.set_rules(r);
			// A list's leaving out teaches Show Less, once a story
			// (#feed-ties): Ed named on a list, Ed's stories left out.
			{
				QDir().mkpath(feed_lists::default_dirs().first());
				QFile lf(QDir(feed_lists::default_dirs().first()).filePath("ed-list.json"));
				lf.open(QIODevice::WriteOnly);
				lf.write(R"({"name": "Ed's list", "people": ["Ed"]})");
				lf.close();
				const int before = w.filter().learner.examples(true);
				feed_rules lr = w.filter().rules;
				lr.lists.insert("ed-list", "hide");
				w.set_rules(lr);
				w.lists()->want({ "ed-list" });
				wait_for([&] { return w.filter().rules.taught_ids.size() >= 2; }, 10000);
				const int taught = w.filter().learner.examples(true) - before;
				check(taught >= 2 && w.filter().rules.taught_ids.size() == taught,
				      QString("each story the list leaves out taught Show Less once (%1)").arg(taught));
				w.set_rules(w.filter().rules);
				spin(300);
				check(w.filter().learner.examples(true) - before == taught, "and not again when drawn again");
				lr = w.filter().rules;
				lr.lists.clear();
				w.set_rules(lr);
				QFile::remove(lf.fileName());
			}
			sources->setCurrentRow(0);
			spin(200);
			site_line echo;
			echo.id = "echo-1";
			echo.sender = "Gu";
			echo.text = "same news";
			echo.when.when = QDateTime::currentDateTime().addSecs(90);
			echo.when.how = site_time::precision::minute;
			echo.extra = QJsonObject{ { "link", QJsonObject{ { "url", "https://www.example.org/news?utm_source=fb" } } } };
			store.take_lines("feed", "favorites", { echo });
			spin(200);
			QString also;
			for (int i = 0; i < stories->count(); ++i)
				if (stories->item(i)->data(feed_cards::author_role) == "Ed" &&
				    stories->item(i)->data(feed_cards::text_role) == "two pictures")
					also = stories->item(i)->data(feed_cards::why_role).toString();
			check(count_of(stories, "Gu ·") == 0 && also == "Also posted by Gu.",
			      QString("the same link again is folded into the first, which names who (%1)").arg(also));
		}

		// The Filters dialog reads back what it was given, and an edit.
		{
			feed_rules given;
			given.people = { "Ann" };
			given.words = { "crypto*" };
			given.hide_bait = true;
			given.per_day = 3;
			given.criteria = "politics";
			given.hidden_ids = { "kept-id" };
			feed_filter_dialog d(given, feed_learner(), QString(), nullptr, &w);
			const feed_rules same = d.rules();
			check(same.people == given.people && same.words == given.words && same.hide_bait &&
			        same.per_day == 3 && same.criteria == "politics" && same.hidden_ids == given.hidden_ids,
			      "the Filters dialog shows the rules and gives them back unchanged");
			for (QPlainTextEdit *e : d.findChildren<QPlainTextEdit *>())
				if (e->accessibleName() == "Muted people")
					e->setPlainText("Ann\n  Bo  \n\nAnn");
			check(d.rules().people == QStringList({ "Ann", "Bo" }),
			      "a list edited there: one per line, trimmed, blanks and repeats dropped");
		}
		// Lists (#feed-ties): one in a folder of its own, shown as its
		// author describes it, off; turned on there, it comes back on.
		{
			QTemporaryDir own, grown;
			QFile f(QDir(own.path()).filePath("holdings.json"));
			f.open(QIODevice::WriteOnly);
			f.write(R"({"name": "Fund holdings", "description": "What the fund holds.", "author": "Someone",
			            "roots": ["Q1"], "follow": {"depth": 2}})");
			f.close();
			feed_lists lists({ own.path() }, grown.path());
			feed_filter_dialog d(feed_rules(), feed_learner(), QString(), &lists, &w);
			QCheckBox *on = nullptr;
			for (QCheckBox *c : d.findChildren<QCheckBox *>())
				if (c->text() == "Fund holdings")
					on = c;
			bool described = false;
			for (QLabel *l : d.findChildren<QLabel *>())
				described = described || (l->text().contains("What the fund holds. By Someone.") &&
				                           l->text().contains("2 steps out"));
			check(on && !on->isChecked() && described, "a list is shown as its author describes it, and off");
			check(d.rules().lists.isEmpty(), "untouched, nothing is turned on");
			if (on)
				on->setChecked(true);
			check(d.rules().lists.value("holdings") == "hide", "turned on there, it leaves out what it ties");
			const QString shot = QString::fromLocal8Bit(qgetenv("HYDRA_SHOTS"));
			if (!shot.isEmpty()) {
				d.resize(700, 760);
				d.grab().save(shot + "/feed-filters.png");
			}
		}

		// **A story's comments**, behind the click the holder allowed:
		// asked for, read from the page's answer, more on request, and the
		// page back on the feed when the pane closes.
		section("a story's comments, read in a pane of their own");
		{
			const QString story = QStringLiteral("http://127.0.0.1:%1/p/talk-1").arg(site.serverPort());
			QDialog *pane = w.open_comments("talk-1", story, "Ed");
			QListWidget *list = pane ? pane->findChild<QListWidget *>("comments") : nullptr;
			const bool first = wait_for([&] { return list && list->count() == 2; }, 30000);
			check(first && site.comment_pages == 1 && list->item(0)->text().startsWith("Commenter 1-0"),
			      QString("the page goes to the story, shows its comments, and the pane lists them (%1)")
			        .arg(list ? list->count() : -1));
			for (QPushButton *b : pane->findChildren<QPushButton *>())
				if (b->text().contains("More"))
					b->click();
			const bool more = wait_for([&] { return list->count() == 4; }, 20000);
			check(more && site.comment_pages == 2, QString("Load More presses View more comments once (%1, %2 asked)")
			                                         .arg(list->count()).arg(site.comment_pages));
			check(store.lines("feed", "favorites").size() > 0 &&
			        store.lines("feed", feed_app::comments_of("talk-1")).size() == 4,
			      "kept as the story's own, the sources untouched");
			pane->close();
			const bool back = wait_for([&] { return moved.last().at(0).toString() == "favorites" &&
			                                         host.page_url().path() == "/"; }, 20000);
			check(back, "closed, the page goes back to the feed");
		}
		// **The sort menu's "All comments"** (holder, 2026-12-04): a post
		// showing none until its menu is set so, then more on request.
		section("comments behind the sort menu's All comments");
		{
			const QString story = QStringLiteral("http://127.0.0.1:%1/p/sorted-1").arg(site.serverPort());
			QDialog *pane = w.open_comments("sorted-1", story, "Ed");
			QListWidget *list = pane ? pane->findChild<QListWidget *>("comments") : nullptr;
			const bool first = wait_for([&] { return list && list->count() == 2; }, 30000);
			check(first && site.sorted_pages == 1,
			      QString("the sort menu set to All comments, and its answer read (%1, %2 asked)")
			        .arg(list ? list->count() : -1).arg(site.sorted_pages));
			for (QPushButton *b : pane->findChildren<QPushButton *>())
				if (b->text().contains("More"))
					b->click();
			const bool more = wait_for([&] { return list->count() == 6; }, 20000);
			check(more && site.sorted_pages == 2,
			      QString("then more by scrolling their box, the menu not opened again (%1, %2 asked)")
			        .arg(list->count()).arg(site.sorted_pages));
			// The two comments first read had a reply each: pressed with the
			// same Load More, and each drawn under its own comment.
			QStringList rows;
			for (int i = 0; i < list->count(); ++i)
				rows << list->item(i)->text().section(QStringLiteral(" \u00b7"), 0, 0).trimmed();
			check(site.reply_pages == 2 && rows.indexOf("Replier 1-0") == rows.indexOf("Commenter 1-0") + 1 &&
			        rows.indexOf("Replier 1-1") == rows.indexOf("Commenter 1-1") + 1 &&
			        list->item(rows.indexOf("Replier 1-0"))->text().startsWith("    "),
			      QString("replies pressed and drawn under their comments (%1 asked: %2)")
			        .arg(site.reply_pages).arg(rows.join(" / ")));
			const int read_one = rows.indexOf("Commenter 1-0"), unread_one = rows.indexOf("Commenter 2-0");
			check(read_one >= 0 && unread_one >= 0 &&
			        !list->item(read_one)->text().contains("on Facebook") &&
			        list->item(unread_one)->text().contains("(1 reply on Facebook)"),
			      "a comment whose reply was read no longer says it is on Facebook; one whose was not still does");
			QString menus;
			host.view()->run_probe(QStringLiteral("String(document.querySelectorAll('[role=menu]').length)"),
			                       [&menus](const QString &r) { menus = r; });
			wait_for([&] { return !menus.isEmpty(); }, 3000);
			check(menus == "0", QString("no menu left open (%1)").arg(menus));
			pane->close();
			wait_for([&] { return host.page_url().path() == "/"; }, 20000);
		}

		// **A like and a comment, against the stand-in only** (holder,
		// 2026-12-03: built, not sent yet). Nothing here reaches Facebook.
		section("liking and commenting, against the stand-in, only when turned on");
		{
			const QString story = QStringLiteral("http://127.0.0.1:%1/p/act-1").arg(site.serverPort());
			check(!w.act(story, "like"), "off, as it is by default: nothing is asked of the page");
			w.set_acting(true);
			const bool refused = w.act(QStringLiteral("https://www.facebook.com/p/x"), "like") &&
			                     wait_for([&] { return w.act_status().startsWith("Not done"); }, 10000);
			check(refused, QString("a story on another site is refused by the page (%1)").arg(w.act_status()));
			const bool moved_said = w.act(QStringLiteral("http://127.0.0.1:%1/p/moved").arg(site.serverPort()), "like") &&
			                        wait_for([&] { return w.act_status().startsWith("Not done"); }, 30000);
			check(moved_said && site.mutations.value("react") == 0,
			      QString("a story whose page went elsewhere is said, nothing pressed (%1)").arg(w.act_status()));
			wait_for([&] { return host.page_url().path() == "/"; }, 20000);
			// Asked with the closing slash the page then drops.
			check(w.act(story + "/", "like") && !w.act(story, "like"),
			      "one at a time: a second while the first is on its way is not asked");
			const bool liked = wait_for([&] { return w.act_status() == "Liked."; }, 40000);
			check(liked && site.mutations.value("react") == 1 && site.mutations.value("picker") == 0,
			      QString("Liked once the page's own request went (%1, %2 sent)")
			        .arg(w.act_status()).arg(site.mutations.value("react")));
			check(site.mutations.value("behind") == 0,
			      "the post the page hides behind the dialog is never pressed, though it is drawn first");
			wait_for([&] { return host.page_url().path() == "/"; }, 20000);
			const bool liked_before = w.act(QStringLiteral("http://127.0.0.1:%1/p/liked-1").arg(site.serverPort()), "like") &&
			                          wait_for([&] { return w.act_status() == "Already liked."; }, 40000);
			check(liked_before && site.mutations.value("react") == 1,
			      QString("a story liked already is said to be, and nothing pressed (%1)").arg(w.act_status()));
			wait_for([&] { return host.page_url().path() == "/"; }, 20000);
			const bool loved = w.act(QStringLiteral("http://127.0.0.1:%1/p/loved-1").arg(site.serverPort()), "like") &&
			                   wait_for([&] { return w.act_status().startsWith("Not done"); }, 40000);
			check(loved && w.act_status().contains("Love") && site.mutations.value("react") == 1,
			      QString("a story with another reaction is left as it is, and that said (%1)").arg(w.act_status()));
			wait_for([&] { return host.page_url().path() == "/"; }, 20000);
			const bool back = wait_for([&] { return moved.last().at(0).toString() == "favorites" &&
			                                         host.page_url().path() == "/"; }, 20000);
			check(back, "and the page goes back to the feed it was on");
			const bool said = w.act(story, "comment", "Nice one") &&
			                  wait_for([&] { return w.act_status() == "Commented."; }, 40000);
			check(said && site.mutations.value("comment") == 1,
			      QString("a comment typed into the page's own box and sent by it (%1)").arg(w.act_status()));
			w.set_acting(false);
		}

		sources->setCurrentRow(1);
		check(wait_for([&] { return moved.last().at(0).toString() == "friends"; }, 15000),
		      "choosing Friends moves the page there");
		const QString shot = QString::fromLocal8Bit(qgetenv("HYDRA_SHOTS"));
		if (!shot.isEmpty())
			w.grab().save(shot + "/feed-window.png");
	}
	check(!store.thread("feed", "favorites").read_up_to.isEmpty(),
	      "what was shown of Favorites is marked seen");

	section("the diet: nothing nobody sees is fetched");
	int pages = 0, images = 0;
	for (const QString &p : site.asked) {
		pages += p.startsWith("/?") || p == "/";
		images += p.startsWith("/avatar/");
	}
	check(pages >= 10 && images == 0,
	      QString("%1 page loads, no image requested by the hidden page (%2)").arg(pages).arg(images));

	host.stop();

	section("idle, the page is let go; asked, it comes back");
	{
		message_store kept;
		quick_feed quick(&kept, base);
		site_app_host h(&factory, &quick);
		int loads = 0;
		h.start();
		QObject::connect(h.view(), &web_view_backend::load_finished, [&loads, &h](bool ok) {
			++loads;
			std::printf("  --    load finished %s on %s\n", ok ? "ok" : "failed",
			            qPrintable(h.view()->url().toString()));
		});
		QObject::connect(&h, &site_app_host::state_changed, [](site_app_host::state st) {
			std::printf("  --    state %d\n", int(st));
		});
		check(wait_for([&] { return ids(kept, "favorites").contains("favorites-0"); }, 20000),
		      "the page loads and its first screen is read");
		const int loads_before = loads;
		const bool gone = wait_for([&] { return h.view()->discarded(); },
		                           site_app_host::k_idle_ms + 2000 + 5000);
		check(gone, "asleep and idle past the app's delay, the page is discarded");
		spin(2000);
		check(h.view()->discarded() && loads == loads_before &&
		          h.current() == site_app_host::state::reading,
		      QString("and stays so: no reload, no restart (state %1, %2 loads)")
		        .arg(int(h.current())).arg(loads - loads_before));
		const int answers_before = site.answers;
		h.command("more");
		const bool back = wait_for([&] { return ids(kept, "favorites").contains("favorites-1-a"); },
		                           20000);
		check(back && !h.view()->discarded() && loads == loads_before + 1,
		      QString("a command brings it back with one load, and is carried out once it has "
		              "(%1 answers, %2)").arg(site.answers - answers_before)
		        .arg(ids(kept, "favorites").join(',')));
		h.stop();
	}

	section("signed out, the feed's own address is a sign-in form");
	{
		// **The window sat empty and said nothing** (2026-12-11, the walk
		// signed out): no redirect to /login, so the page counted as read.
		message_store kept;
		quick_feed quick(&kept, base);
		site_app_host h(&factory, &quick);
		h.start();
		check(wait_for([&] { return h.current() == site_app_host::state::reading; }, 20000),
		      "the feed is being read");
		h.view()->load(base.resolved(QUrl("/?filter=signedout&sk=h_chr")));
		check(wait_for([&] { return h.current() == site_app_host::state::needs_you; }, 10000),
		      "a sign-in form at its address wants the person");
		h.stop();
	}

	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
