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
// no post; nothing typed -- except with HYDRA_FEED_COMMENTS=1 (the click
// that shows a story's comments), HYDRA_FEED_LIKE=1 (one like on one
// Page's story), HYDRA_FEED_REACT=1 (one Love on one Page's post) or
// HYDRA_FEED_COMMENT=1 (one test line under the account's own post;
// HYDRA_FEED_COMMENT_CHECK=1 then only looks), each allowed by the holder
// for its own run.
//
// **What it prints: counts.** No name, no text, no id, no address beyond the
// feed's own. The store is in memory and never written.
//
// Refuses without HYDRA_LIVE_OK=1, and needs the profile copy at
//   ~/.qttest/share/try_feed_app_live/QtWebEngine/hydra
#include "feed_app.h"
#include "feed_filter.h"
#include "message_store.h"
#include "policy_engine.h"
#include "qtwebengine_factory.h"
#include "request_filter.h"
#include "site_app.h"
#include "web_view_backend.h"

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QHash>
#include <QSet>
#include <QUrlQuery>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTimer>
#include <algorithm>
#include <cstdio>
#include <functional>
#include <memory>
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

// The answer in shared ownership: a late answer must not write into a
// finished frame (try_site_live.cpp says how that was learned).
static QString probe(web_view_backend *v, const QString &js) {
	struct answer { QString text; bool done = false; };
	auto a = std::make_shared<answer>();
	v->run_probe(js, [a](const QString &r) { a->text = r; a->done = true; });
	if (!wait_for([a] { return a->done; }, 30000))
		return QStringLiteral("(no answer in 30 s)");
	return a->text;
}

// **Where a story's page keeps its Like**, read-only: every element that
// says Like by its label or its words, counted by where it sits (main,
// dialog, elsewhere) and its role; labels as shapes except the known
// control words.
static const char *k_like_probe = R"JS(
  (function () {
    var known = /^(like|remove like|react|comment|share|send|leave a comment|write a comment|love|care|haha|wow|sad|angry|see who reacted to this)$/i;
    var shape = function (t) {
      t = String(t || '').trim();
      return known.test(t) ? t : t.replace(/\p{L}+/gu, 'a').replace(/[0-9]+/g, '9').slice(0, 40);
    };
    var out = [];
    out.push('  visibility ' + document.visibilityState + ', main ' + document.querySelectorAll('[role="main"]').length + ', dialog ' +
             document.querySelectorAll('[role="dialog"]').length + ', path shape ' +
             shape(location.pathname.split('/').slice(0, 3).join('/')));
    var tally = {};
    var els = document.querySelectorAll('[aria-label], [role="button"]');
    for (var i = 0; i < els.length; ++i) {
      var e = els[i];
      var lab = (e.getAttribute('aria-label') || '').trim();
      var words = (e.innerText || '').trim().split(/\n/)[0];
      if (!known.test(lab) && !known.test(words) && !/^like:/i.test(lab)) continue;
      var where = e.closest('[role="dialog"]') ? 'dialog' : e.closest('[role="main"]') ? 'main' : 'elsewhere';
      var r = e.getBoundingClientRect();
      var k = where + ' role=' + (e.getAttribute('role') || e.tagName.toLowerCase()) + ' label="' + shape(lab) +
              '" words="' + shape(words) + '" pressed=' + e.getAttribute('aria-pressed') +
              (r.width > 0 ? ' shown' : ' hidden');
      tally[k] = (tally[k] || 0) + 1;
    }
    for (var key in tally) out.push('  ' + tally[key] + 'x ' + key);
    // Any element whose own words are a known control word, whatever its
    // role: is the action bar there at all.
    var words_tally = {};
    var all = document.querySelectorAll('span, div, a, i');
    for (var m = 0; m < all.length; ++m) {
      var own = '';
      for (var c = all[m].firstChild; c; c = c.nextSibling) if (c.nodeType === 3) own += c.nodeValue;
      own = own.trim();
      if (!known.test(own)) continue;
      var host = all[m].closest('[role="button"], a, [tabindex]');
      var wh = all[m].closest('[role="dialog"]') ? 'dialog' : all[m].closest('[role="main"]') ? 'main' : 'elsewhere';
      var rr = all[m].getBoundingClientRect();
      var kk = wh + ' "' + own + '" in ' + (host ? (host.getAttribute('role') || host.tagName.toLowerCase()) +
               ' label="' + shape(host.getAttribute('aria-label')) + '"' : 'nothing pressable') +
               (rr.width > 0 ? ' shown' : ' hidden');
      words_tally[kk] = (words_tally[kk] || 0) + 1;
    }
    for (var k2 in words_tally) out.push('  words: ' + words_tally[k2] + 'x ' + k2);
    var texts = 0;
    for (var t = 0; t < all.length; ++t) if (all[t].childNodes.length === 1 && all[t].firstChild.nodeType === 3) ++texts;
    out.push('  elements holding text: ' + texts + ', page height ' + document.documentElement.scrollHeight +
             ', window ' + innerWidth + 'x' + innerHeight);
    var ds = document.querySelectorAll('[role="dialog"]');
    for (var q = 0; q < ds.length; ++q) {
      var dr = ds[q].getBoundingClientRect();
      out.push('  dialog ' + q + ': ' + Math.round(dr.width) + 'x' + Math.round(dr.height) + ', buttons ' +
               ds[q].querySelectorAll('[role="button"]').length + ', label "' + shape(ds[q].getAttribute('aria-label')) + '"');
    }
    // Labels word by word: a word from the controls' own vocabulary is
    // kept, any other (a name, a page) becomes "a". Nothing is shown whole.
    var vocab = /^(like|liked|remove|react|reacted|reaction|comment|comments|share|send|leave|write|see|who|this|to|a|an|the|post|photo|video|reel|more|close|actions|for|with|love|care|haha|wow|sad|angry|as|answer|reply|replies|change|your|on|of|and|by|view|all|most|relevant|newest|options|save|hide|follow|edit|next|previous)$/i;
    var sh2 = function (t) {
      return String(t || '').trim().replace(/\p{L}+/gu, function (w) { return vocab.test(w) ? w.toLowerCase() : 'a'; })
        .replace(/[0-9]+/g, '9').slice(0, 50);
    };
    var big = null, bigArea = 0, dls = document.querySelectorAll('[role="dialog"]');
    for (var di = 0; di < dls.length; ++di) {
      var dr2 = dls[di].getBoundingClientRect();
      if (dr2.width * dr2.height > bigArea) { bigArea = dr2.width * dr2.height; big = dls[di]; }
    }
    if (big) {
      var bl2 = {}, bs2 = big.querySelectorAll('[role="button"], a[aria-label], [aria-label]');
      for (var b2 = 0; b2 < bs2.length; ++b2) {
        var rb = bs2[b2].getBoundingClientRect();
        var kb2 = '"' + sh2(bs2[b2].getAttribute('aria-label')) + '"/"' + sh2((bs2[b2].innerText || '').split('\n')[0]) + '"' +
                  (rb.width > 0 ? '' : '(undrawn)');
        bl2[kb2] = (bl2[kb2] || 0) + 1;
      }
      out.push('  biggest dialog ' + Math.round(big.getBoundingClientRect().width) + 'x' + Math.round(big.getBoundingClientRect().height) + ': ' +
               Object.keys(bl2).map(function (k) { return bl2[k] + 'x' + k; }).join(' '));
    }
    var arts = document.querySelectorAll('[role="main"] [role="article"]');
    for (var ai = 0; ai < arts.length; ++ai) {
      var bl = {}, bs = arts[ai].querySelectorAll('[role="button"], a[aria-label]');
      for (var bi = 0; bi < bs.length; ++bi) {
        var kb = '"' + sh2(bs[bi].getAttribute('aria-label')) + '"/"' + sh2((bs[bi].innerText || '').split('\n')[0]) + '"';
        bl[kb] = (bl[kb] || 0) + 1;
      }
      var ar = arts[ai].getBoundingClientRect();
      out.push('  article ' + ai + ' ' + Math.round(ar.width) + 'x' + Math.round(ar.height) + ' label "' +
               sh2(arts[ai].getAttribute('aria-label')) + '": ' + Object.keys(bl).map(function (k) { return bl[k] + 'x' + k; }).join(' '));
    }
    var mn = document.querySelector('[role="main"]');
    if (mn) out.push('  main buttons ' + mn.querySelectorAll('[role="button"]').length + ', articles ' +
                     mn.querySelectorAll('[role="article"]').length);
    return out.join('\n');
  })()
)JS";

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

// HYDRA_FEED_NO_HOOK=1: the feed app without its page-world hook, to see
// whether the hook is what keeps a post's page from filling in.
struct unhooked_feed : feed_app {
	using feed_app::feed_app;
	QString page_hook_source() const override {
		return qgetenv("HYDRA_FEED_NO_HOOK") == "1" ? QString() : feed_app::page_hook_source();
	}
};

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
	unhooked_feed       feed(&store);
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
	// HYDRA_FEED_NO_DIET=1: the page loads everything, as a tab would.
	if (qgetenv("HYDRA_FEED_NO_DIET") == "1")
		host.view()->set_resource_diet(0);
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
	// **How much a push would fold, on the real feed** (#feed-filter),
	// read-only. HYDRA_FEED_PUSH=1: Groups and Pages read as well, every
	// source judged with the others as context, at three settings. Counts
	// only: no words, no names.
	if (qgetenv("HYDRA_FEED_PUSH") == "1") {
		for (const char *src : { "groups", "pages" }) {
			const int before = int(moved.count());
			host.command("source", { { "source", src } });
			wait_for([&] { return moved.count() > before && moved.last().at(0).toString() == src; }, 40000);
			spin(8000);
			for (int i = 0; i < 4; ++i) {
				host.command("more");
				spin(5000);
			}
		}
		auto items_of = [&](const QString &source) {
			QList<feed_item> out;
			for (const site_line &l : store.lines("feed", source)) {
				feed_item it;
				it.id = l.id;
				it.source = source;
				it.author = l.sender;
				it.text = l.text;
				it.link = l.link;
				it.extra = l.extra;
				it.when = l.when.when;
				out << it;
			}
			return out;
		};
		// Pressure to act, the same stories: how many it would leave out,
		// and what it named, counted -- not the stories.
		{
			int stories = 0, pressed = 0;
			QHash<QString, int> named;
			for (const QString &source : feed_app::sources())
				for (const feed_item &it : items_of(source)) {
					++stories;
					const bait_report p = feed_filter::pressure(it.text);
					pressed += p.bait;
					for (const QString &t : p.triggers)
						++named[t];
				}
			std::printf("\n== pressure to act on the real feed: %d of %d stories ==\n", pressed, stories);
			for (auto n = named.cbegin(); n != named.cend(); ++n)
				std::printf("  %3d x %s\n", n.value(), qPrintable(n.key()));
		}
		std::printf("\n== pushes on the real feed ==\n");
		for (const int posters : { 3, 4, 6 }) {
			feed_filter fl;
			fl.rules.fold_echoes = false;
			fl.rules.push_posters = posters;
			for (const QString &source : feed_app::sources()) {
				QList<feed_item> context;
				for (const QString &o : feed_app::sources())
					if (o != source)
						context << items_of(o);
				const QList<feed_item> mine = items_of(source);
				const QHash<QString, feed_verdict> v = fl.judge(mine, context);
				int folded = 0, pushes = 0, biggest = 0;
				QStringList sizes;
				for (const feed_item &it : mine) {
					const feed_verdict &x = v.value(it.id);
					folded += x.hidden && x.reason.startsWith(QLatin1String("Repeats"));
					if (x.push_folded > 0) {
						++pushes;
						biggest = qMax(biggest, x.push_folded);
						// The point's shape: its words' lengths only.
						QStringList lens;
						for (const QString &w : x.push.split(' '))
							lens << QString::number(w.size());
						sizes << QStringLiteral("%1 folded, words %2").arg(x.push_folded).arg(lens.join('-'));
					}
				}
				std::printf("  %d posters, %-9s %3d stories, %2d folded in %d pushes%s%s\n", posters, qPrintable(source),
				            int(mine.size()), folded, pushes, sizes.isEmpty() ? "" : ": ",
				            qPrintable(sizes.join(QStringLiteral("; "))));
			}
		}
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
	// **One like, through the app's own path** (holder, 2026-12-05: "yes,
	// try the feed like live"). HYDRA_FEED_LIKE=1: the Pages feed is read,
	// and one Page's story -- a Page's, so that no person is told of it --
	// with the most reactions is liked by the `act` command the window
	// sends (feed_window::act). Prints whether the page's own reaction
	// request said it went, and whether the page came back to the feed.
	if (qgetenv("HYDRA_FEED_LIKE") == "1") {
		const int before = int(moved.count());
		host.command("source", { { "source", "pages" } });
		wait_for([&] { return moved.count() > before && moved.last().at(0).toString() == "pages"; }, 40000);
		spin(8000);
		for (int i = 0; i < 6; ++i) {
			host.command("more");
			spin(5000);
		}
		QString link;
		int most = -1;
		for (const site_line &l : store.lines("feed", "pages"))
			if (QUrl(l.link).host().endsWith(QLatin1String("facebook.com")) && !l.extra.contains("video") &&
			    l.extra.value("reactions").toInt() > most) {
				link = l.link;
				most = l.extra.value("reactions").toInt();
			}
		int videos = 0;
		for (const site_line &l : store.lines("feed", "pages"))
			videos += l.extra.contains("video");
		std::printf("\n== like: %d Pages stories read, %d of them videos ==\n",
		            int(store.lines("feed", "pages").size()), videos);
		const bool only_look = qgetenv("HYDRA_FEED_LIKE_PROBE") == "1";
		// Each Pages story in turn, until one answers that it went (or was
		// liked already): which of a story's pages draw a Like varies
		// (measured 2026-12-05), and a story whose page has none is refused
		// with nothing pressed.
		// Videos first: their pages drew a Like every time (2026-12-05),
		// where a post's page often stayed at its loading placeholders.
		int tried = 0;
		QList<site_line> order = store.lines("feed", "pages");
		std::stable_partition(order.begin(), order.end(),
		                      [](const site_line &l) { return l.extra.contains("video"); });
		for (const site_line &l : order) {
			// HYDRA_FEED_LIKE_POSTS=1: posts only, no videos.
			if (qgetenv("HYDRA_FEED_LIKE_POSTS") == "1" && l.extra.contains("video"))
				continue;
			if (only_look || qgetenv("HYDRA_FEED_REDIRECT") == "1" || tried >= 4 || !QUrl(l.link).host().endsWith(QLatin1String("facebook.com")))
				continue;
			++tried;
			QSignalSpy acted(&feed, &feed_app::acted);
			const int back_before = int(moved.count());
			QElapsedTimer t;
			t.start();
			// As feed_window::act does.
			host.command("act", { { "url", l.link }, { "what", "like" }, { "nonce", "live1" } });
			host.stay_awake(45000);
			wait_for([&] { return !acted.isEmpty(); }, 45000);
			bool went = false;
			if (acted.isEmpty()) {
				std::printf("  story %d (%s): no answer in 45 s\n", tried,
				            l.extra.contains("video") ? "video" : l.extra.contains("photos") ? "photos" : "other");
			} else {
				const QList<QVariant> a = acted.first();
				went = a.at(2).toBool();
				std::printf("  story %d (%s): answer after %.1f s: ok %d, why \"%s\"\n", tried,
				            l.extra.contains("video") ? "video" : l.extra.contains("photos") ? "photos" : "other",
				            t.elapsed() / 1000.0, int(went), qPrintable(a.at(3).toString()));
			}
			const bool back = wait_for([&] {
				return moved.count() > back_before && moved.last().at(0).toString() == "pages";
			}, 30000);
			std::printf("    back on the Pages feed: %s, state %d\n", back ? "yes" : "no", int(host.current()));
			if (went)
				break;
		}
		// HYDRA_FEED_REDIRECT=1, in place of the like: where a video's
		// address lands, as shapes, and whether its longest number
		// survives the move.
		if (qgetenv("HYDRA_FEED_REDIRECT") == "1") {
			const QRegularExpression digits(QStringLiteral("[0-9]{6,}"));
			auto shape = [](QString t) {
				return t.replace(QRegularExpression(QStringLiteral("\\p{L}+")), QStringLiteral("a"))
				        .replace(QRegularExpression(QStringLiteral("[0-9]+")), QStringLiteral("9")).left(80);
			};
			int n = 0;
			for (const site_line &l : store.lines("feed", "pages")) {
				if (!l.extra.contains("video") || n >= 3)
					continue;
				++n;
				const QUrl from(l.link);
				host.stay_awake(20000);
				host.view()->load(from);
				spin(12000);
				const QUrl to = host.page_url();
				QString longest;
				for (auto m = digits.globalMatch(from.toString()); m.hasNext();) {
					const QString d = m.next().captured();
					if (d.size() > longest.size())
						longest = d;
				}
				std::printf("  video %d: from %s?%s to %s?%s; its longest number %s\n", n,
				            qPrintable(shape(from.path())), qPrintable(shape(QUrlQuery(from).query().section('=', 0, 0))),
				            qPrintable(shape(to.path())), qPrintable(shape(QUrlQuery(to).query().section('=', 0, 0))),
				            longest.isEmpty() ? "absent" : to.toString().contains(longest) ? "kept" : "lost");
			}
		}
		// HYDRA_FEED_LIKE_PROBE=1, in place of the like: the story's page
		// loaded and its Like looked for, nothing pressed.
		if (!link.isEmpty() && only_look) {
			int n = 0;
			for (const site_line &l : store.lines("feed", "pages")) {
				// Three posts, not videos, whose pages are the question.
				if (n >= 3 || l.extra.contains("video") || !QUrl(l.link).host().endsWith(QLatin1String("facebook.com")))
					continue;
				// HYDRA_FEED_LIKE_ASLEEP=1: as the page was before
				// stay_awake, for the control.
				if (qgetenv("HYDRA_FEED_LIKE_ASLEEP") != "1")
					host.stay_awake(60000);
				host.view()->load(QUrl(l.link));
				spin(15000);
				std::printf("\n-- at 15 s --\n%s\n", qPrintable(probe(host.view(), QString::fromUtf8(k_like_probe))));
				spin(25000);
				std::printf("== like probe at 40 s, story %d (%s, %d reactions), nothing pressed, awake %d ==\n%s\n", ++n,
				            l.extra.contains("video") ? "video" : l.extra.contains("photos") ? "photos" : "other",
				            l.extra.value("reactions").toInt(), int(host.awake()),
				            qPrintable(probe(host.view(), QString::fromUtf8(k_like_probe))));
				// Then every box that scrolls, scrolled a screen further
				// (a scroll, not a press), and looked at again.
				for (int step = 1; step <= 2 && qgetenv("HYDRA_FEED_SCROLL") == "1"; ++step) {
					const QString moved_boxes = probe(host.view(), QStringLiteral(R"JS(
					  (function () {
					    var n = 0, els = document.querySelectorAll('[role="dialog"] *, [role="main"] *');
					    for (var i = 0; i < els.length; ++i) {
					      var e = els[i];
					      if (e.scrollHeight <= e.clientHeight + 4 || !/(auto|scroll)/.test(getComputedStyle(e).overflowY)) continue;
					      e.scrollTop += e.clientHeight; ++n;
					    }
					    window.scrollBy(0, innerHeight);
					    return String(n);
					  })()
					)JS"));
					spin(5000);
					std::printf("  -- after scroll %d (%s boxes) --\n%s\n", step, qPrintable(moved_boxes),
					            qPrintable(probe(host.view(), QString::fromUtf8(k_like_probe))));
				}
			}
		}
	}
	// **The Like's label after another reaction** (holder, 2026-12-05:
	// "yes, measure the label after another reaction").
	// HYDRA_FEED_REACT=1: on one Page's post not yet reacted to -- a Page's,
	// so no person is told -- the picker beside the Like is opened and Love
	// pressed, the way a person would; then the reaction controls' labels
	// are printed as word shapes, the page loaded again, the app's own like
	// asked for, and the page looked at once more: does Hydra leave the
	// Love alone. The Love is left in place for the holder.
	if (qgetenv("HYDRA_FEED_REACT") == "1") {
		static const char *k_react = R"JS(
		  (function (what) {
		    var vocab = /^(like|liked|remove|react|reacted|reaction|reactions|change|your|to|with|a|the|post|photo|video|love|care|haha|wow|sad|angry|see|who|this|and|others|other|people|person|you|unlike|undo|s)$/i;
		    var sh = function (t) {
		      return String(t || '').trim().replace(/\p{L}+/gu, function (w) { return vocab.test(w) ? w.toLowerCase() : 'a'; })
		        .replace(/[0-9]+/g, '9').slice(0, 60);
		    };
		    var drawn = function (e) { var r = e.getBoundingClientRect(); return r.width > 0 && r.height > 0; };
		    var mine = function (sel, test, anywhere) {
		      var scopes = anywhere ? [document] : [].slice.call(document.querySelectorAll('[role="dialog"], [role="main"]'));
		      var out = [];
		      for (var i = 0; i < scopes.length; ++i) {
		        var els = scopes[i].querySelectorAll(sel);
		        for (var j = 0; j < els.length; ++j) {
		          var e = els[j];
		          if (e.closest('[aria-label^="Comment by"], [aria-label^="Reply by"]')) continue;
		          if (what !== 'look' && e.closest('[aria-hidden="true"]')) continue;
		          if (drawn(e) && test(e) && out.indexOf(e) === -1) out.push(e);
		        }
		      }
		      return out;
		    };
		    var lab = function (e) { return e.getAttribute('aria-label') || ''; };
		    if (what === 'look') {
		      var t = {};
		      mine('[role="button"][aria-label]', function (e) {
		        return /\b(like|liked|react|reacted|reaction|love|care|haha|wow|sad|angry|unlike)\b/i.test(lab(e));
		      }).forEach(function (e) {
		        var d = e.closest('[role="dialog"]'), ds = [].slice.call(document.querySelectorAll('[role="dialog"]'));
		        var r = e.getBoundingClientRect(), dr = d && d.getBoundingClientRect();
		        var art = e.closest('[role="article"]');
		        var k = 'label "' + sh(lab(e)) + '" pressed=' + e.getAttribute('aria-pressed') + ' words "' +
		                sh((e.innerText || '').split('\n')[0]) + '" in ' +
		                (d ? 'dialog ' + ds.indexOf(d) + ' (' + Math.round(dr.width) + 'x' + Math.round(dr.height) + ')' : 'main') +
		                ' at y ' + Math.round(r.top) + (art ? ' in article "' + sh(art.getAttribute('aria-label')) + '"' : '') +
		                ' aria-hidden-above ' + !!e.closest('[aria-hidden="true"]') + ' inert ' + !!e.closest('[inert]');
		        t[k] = (t[k] || 0) + 1;
		      });
		      var o = ['    dialogs ' + document.querySelectorAll('[role="dialog"]').length];
		      for (var k in t) o.push('    ' + t[k] + 'x ' + k);
		      return o.join('\n');
		    }
		    // The story's own reaction state, the hidden post behind skipped.
		    if (what === 'state') {
		      var ls = mine('[role="button"][aria-label]', function (e) { return /^(React with Like to|React to|Remove|Change) /.test(lab(e)); });
		      var fresh = ls.filter(function (e) { return /^React with Like to /.test(lab(e)); }).length;
		      return ls.length === 2 && fresh === 1 ? 'unreacted' : 'reacted or unclear (' + ls.length + ', ' + fresh + ')';
		    }
		    if (what === 'picker') {
		      var p = mine('[role="button"][aria-label]', function (e) { return /^React to .+['’]s post$/.test(lab(e)); });
		      if (p.length !== 1) return 'picker buttons ' + p.length + ', none pressed';
		      p[0].click();
		      return 'picker pressed';
		    }
		    if (what.indexOf('love') === 0) {
		      var l = mine('[aria-label="Love"]', function () { return true; }, true);
		      if (l.length !== 1) return 'Love buttons ' + l.length + ', none pressed';
		      var el = l[0];
		      if (!window.__hydra_react_hooked) {
		        window.__hydra_react_hooked = true;
		        document.addEventListener('hydra-feed-acted', function (e) { window.__hydra_react_seen = e.detail; }, true);
		      }
		      if (what === 'love-shape') {
		        var deep = el, depth = 0;
		        while (deep.firstElementChild) { deep = deep.firstElementChild; ++depth; }
		        return 'Love: ' + el.tagName.toLowerCase() + ' role=' + el.getAttribute('role') + ' tabindex=' +
		               el.getAttribute('tabindex') + ', ' + el.querySelectorAll('*').length + ' inside, deepest ' +
		               deep.tagName.toLowerCase() + ' at depth ' + depth;
		      }
		      var r = el.getBoundingClientRect(), at = { bubbles: true, cancelable: true, view: window,
		        clientX: r.left + r.width / 2, clientY: r.top + r.height / 2, button: 0, buttons: 1, pointerId: 1,
		        pointerType: 'mouse', isPrimary: true };
		      var fire = function (t, n) { t.dispatchEvent(n.indexOf('pointer') === 0 ? new PointerEvent(n, at) : new MouseEvent(n, at)); };
		      if (what === 'love-click') el.click();
		      if (what === 'love-inner') {
		        var d2 = el; while (d2.firstElementChild) d2 = d2.firstElementChild;
		        ['pointerover', 'mouseover', 'pointerdown', 'mousedown', 'pointerup', 'mouseup', 'click'].forEach(function (n) { fire(d2, n); });
		      }
		      if (what === 'love-pointer')
		        ['pointerover', 'pointerenter', 'mouseover', 'pointerdown', 'mousedown', 'pointerup', 'mouseup', 'click'].forEach(function (n) { fire(el, n); });
		      if (what === 'love-keys') {
		        el.focus();
		        var k = { key: 'Enter', code: 'Enter', keyCode: 13, which: 13, bubbles: true, cancelable: true };
		        el.dispatchEvent(new KeyboardEvent('keydown', k));
		        el.dispatchEvent(new KeyboardEvent('keypress', k));
		        el.dispatchEvent(new KeyboardEvent('keyup', k));
		      }
		      return 'Love pressed';
		    }
		    if (what === 'seen') {
		      var s = window.__hydra_react_seen;
		      return s ? 'request ' + sh(s.name) + ' ok ' + s.ok : 'no reaction request seen';
		    }
		    return '?';
		  })('%1')
		)JS";
		auto react = [&](const char *what) {
			return probe(host.view(), QString::fromUtf8(k_react).arg(QLatin1String(what)));
		};
		const int before = int(moved.count());
		host.command("source", { { "source", "pages" } });
		wait_for([&] { return moved.count() > before && moved.last().at(0).toString() == "pages"; }, 40000);
		spin(8000);
		for (int i = 0; i < 6; ++i) {
			host.command("more");
			spin(5000);
		}
		std::printf("\n== react: %d Pages stories read ==\n", int(store.lines("feed", "pages").size()));
		int tried = 0;
		for (const site_line &l : store.lines("feed", "pages")) {
			if (tried >= 8 || l.extra.contains("video") || !QUrl(l.link).host().endsWith(QLatin1String("facebook.com")))
				continue;
			++tried;
			host.stay_awake(120000);
			host.view()->load(QUrl(l.link));
			spin(15000);
			const QString first = react("look");
			std::printf("  story %d, as loaded:\n%s\n", tried, qPrintable(first));
			// Reacted already (by an earlier run, or by the holder): not
			// this one.
			// HYDRA_FEED_REACT_LOOK=1: only looked at, nothing pressed.
			if (qgetenv("HYDRA_FEED_REACT_LOOK") == "1")
				continue;
			const QString state = react("state");
			// HYDRA_FEED_REACT_ASK=1: on the first story reacted to
			// already, only the app's own like is asked for -- which,
			// reacted to, it must answer without pressing -- and the page
			// looked at again.
			if (qgetenv("HYDRA_FEED_REACT_ASK") == "1") {
				if (!state.startsWith(QLatin1String("reacted or unclear (2, 0)")))
					continue;
				QSignalSpy asked(&feed, &feed_app::acted);
				host.command("act", { { "url", l.link }, { "what", "like" }, { "nonce", "react2" } });
				host.stay_awake(60000);
				wait_for([&] { return !asked.isEmpty(); }, 45000);
				std::printf("  Hydra's like on it: %s\n", asked.isEmpty() ? "no answer in 45 s" :
				            qPrintable(QStringLiteral("ok %1, why \"%2\"").arg(int(asked.first().at(2).toBool()))
				                         .arg(asked.first().at(3).toString())));
				spin(5000);
				host.stay_awake(60000);
				host.view()->load(QUrl(l.link));
				spin(15000);
				std::printf("  then, page loaded again:\n%s\n", qPrintable(react("look")));
				break;
			}
			if (state != QLatin1String("unreacted")) {
				std::printf("    %s; next\n", qPrintable(state));
				continue;
			}
			// Each way of pressing in turn, until the page's own reaction
			// request is seen; the picker opened again where it closed.
			bool loved = false;
			for (const char *way : { "love-click", "love-inner", "love-pointer", "love-keys" }) {
				if (react("love-shape").startsWith(QLatin1String("Love buttons"))) {
					std::printf("    %s\n", qPrintable(react("picker")));
					spin(3000);
				}
				std::printf("    %s\n    %s: %s\n", qPrintable(react("love-shape")), way, qPrintable(react(way)));
				spin(5000);
				const QString seen = react("seen");
				std::printf("      %s\n", qPrintable(seen));
				if (seen.startsWith(QLatin1String("request"))) {
					loved = true;
					break;
				}
			}
			std::printf("  after Love, same page:\n%s\n", qPrintable(react("look")));
			// No Love, no like either: this run measures the label after
			// another reaction, and a like alone was measured already.
			if (!loved) {
				std::printf("  no way of pressing took; stopping\n");
				break;
			}
			host.view()->load(QUrl(l.link));
			spin(15000);
			std::printf("  after Love, page loaded again:\n%s\n", qPrintable(react("look")));
			// The app's own like, as feed_window::act asks for it.
			QSignalSpy acted(&feed, &feed_app::acted);
			host.command("act", { { "url", l.link }, { "what", "like" }, { "nonce", "react1" } });
			host.stay_awake(60000);
			wait_for([&] { return !acted.isEmpty(); }, 45000);
			if (acted.isEmpty())
				std::printf("  Hydra's like: no answer in 45 s\n");
			else
				std::printf("  Hydra's like: ok %d, why \"%s\"\n", int(acted.first().at(2).toBool()),
				            qPrintable(acted.first().at(3).toString()));
			spin(5000);
			host.stay_awake(60000);
			host.view()->load(QUrl(l.link));
			spin(15000);
			std::printf("  after Hydra's like, page loaded again:\n%s\n", qPrintable(react("look")));
			break;
		}
	}
	// **One comment, through the app's own path, on the account's own post**
	// (holder, 2026-12-05: "yes, try the feed comment live").
	// HYDRA_FEED_COMMENT=1: the account's own profile is loaded -- its id is
	// the c_user cookie the page can read -- and the first post address in
	// its data that is the account's own gets the test line, typed by the
	// `act` command the window sends. A comment shows its writer typing and is seen under the
	// account's name, so it goes only where the account owns the post.
	if (qgetenv("HYDRA_FEED_COMMENT") == "1") {
		const QString self = probe(host.view(), QStringLiteral(
		  "(function () { var m = /(?:^|; )c_user=(\\d+)/.exec(document.cookie); return m ? m[1] : ''; })()"));
		if (self.isEmpty() || self.startsWith('(')) {
			std::printf("\n== comment: the account's own id is not readable: stopping ==\n");
		} else {
			host.stay_awake(40000);
			host.view()->load(QUrl(QStringLiteral("https://www.facebook.com/profile.php?id=%1").arg(self)));
			spin(20000);
			// The profile's own address, after any move to its name, and
			// every post address in the page's data that is under it or
			// carries the account's id: the account's own posts, newest
			// first as the timeline orders them. Kept here, never printed.
			const QString at = host.page_url().path();
			const QString found = probe(host.view(), QStringLiteral(R"JS(
			  (function () {
			    var self = '%1', at = '%2'.replace(/\/+$/, '');
			    var html = document.documentElement.innerHTML.replace(/\\\//g, '/');
			    var re = /https:\/\/www\.facebook\.com(\/[^"\s\\]*?(\/posts\/[A-Za-z0-9]+|permalink\.php\?story_fbid=[A-Za-z0-9]+&(amp;)?id=\d+))/g;
			    var m, seen = [];
			    while ((m = re.exec(html))) {
			      var path = m[1].replace(/&amp;/g, '&');
			      var own = (at.length > 1 && path.indexOf(at + '/posts/') === 0) || path.indexOf('id=' + self) !== -1;
			      if (own && seen.indexOf(path) === -1) seen.push(path);
			    }
			    return seen.length + ' ' + (seen[0] || '');
			  })()
			)JS").arg(self, at));
			const int count = found.section(' ', 0, 0).toInt();
			const QString path = found.section(' ', 1);
			std::printf("\n== comment: %d post addresses of the account's own on its profile ==\n", count);
			if (count < 1 || !path.startsWith('/')) {
				std::printf("  no post that is surely the account's own: nothing typed\n");
			} else {
				const QString link = QStringLiteral("https://www.facebook.com") + path;
				// HYDRA_FEED_COMMENT_CHECK=1, in place of the comment: the
				// post's page loaded and its test lines counted, nothing typed.
				if (qgetenv("HYDRA_FEED_COMMENT_CHECK") == "1") {
					host.stay_awake(30000);
					host.view()->load(QUrl(link));
					spin(20000);
					std::printf("  test lines under the post: %s\n", qPrintable(probe(host.view(), QStringLiteral(
					  "(function () { var n = 0, els = document.querySelectorAll('div, span');"
					  " for (var i = 0; i < els.length; ++i) if (els[i].children.length === 0 &&"
					  " (els[i].textContent || '').trim() === 'Hydra test comment') ++n;"
					  " var b = document.querySelector('[role=\"textbox\"][contenteditable=\"true\"][aria-label*=\"omment\"]');"
					  " var where = {};"
					  " for (var j = 0; j < els.length; ++j) { var e = els[j];"
					  "  if (e.children.length !== 0 || (e.textContent || '').trim() !== 'Hydra test comment') continue;"
					  "  var c = e.closest('[aria-label^=\"Comment by\"]'); var r = e.getBoundingClientRect();"
					  "  var k = (e.closest('[role=dialog]') ? 'dialog' : e.closest('[role=main]') ? 'main' : 'elsewhere') +"
					  "   (c ? ' in a comment' : ' outside a comment') + (r.width > 0 ? ' drawn' : ' undrawn');"
					  "  where[k] = (where[k] || 0) + 1; }"
					  " return n + ' (' + JSON.stringify(where) + '), comments on the page ' +"
					  "  document.querySelectorAll('[aria-label^=\"Comment by\"]').length +"
					  "  ', comment box ' + (b ? (b.textContent.trim() ? 'holds text' : 'empty') : 'absent'); })()"))));
				} else {
					QSignalSpy acted(&feed, &feed_app::acted);
					QElapsedTimer t;
					t.start();
					// As feed_window::act does.
					host.command("act", { { "url", link }, { "what", "comment" },
					                      { "text", "Hydra test comment" }, { "nonce", "live2" } });
					host.stay_awake(45000);
					wait_for([&] { return !acted.isEmpty(); }, 45000);
					if (acted.isEmpty())
						std::printf("  no answer in 45 s\n");
					else
						std::printf("  answer after %.1f s: ok %d, why \"%s\"\n", t.elapsed() / 1000.0,
						            int(acted.first().at(2).toBool()), qPrintable(acted.first().at(3).toString()));
				}
			}
		}
	}
	host.stop();
	std::printf("\nstopped cleanly\n");
	return 0;
}
