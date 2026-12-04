// Facebook's feed, read-only, on a COPY of a logged-in profile: which address
// gives the fullest, newest-first feed, and what the page's own feed data
// looks like (project.md, *Site apps*, the feed research). The holder lent
// their profile for this read-only on 2026-12-03.
//
//   HYDRA_LIVE_OK=1 ./try_feed_live
//
// **What it does to the account: loads pages and scrolls them.** No like, no
// click, no post, no message; nothing is typed anywhere.
//
// **What it keeps: structure, never content.** The page's own GraphQL
// responses are caught by a main-world hook (the Media Source tap's shape) and
// reduced, here, to key paths, value types, the page's own enum-like markers
// (an upper-case word such as a story's category), __typename counts and the
// order of creation times. A copy of each response's skeleton -- every string
// replaced by its shape, every number zeroed except times -- goes under
// evidence/feed/, which git ignores, as the fixture corpus the classifier will
// be written against. No name, no text, no id is printed or kept.
//
// Refuses without HYDRA_LIVE_OK=1, and needs the profile copy at
//   ~/.qttest/share/try_feed_live/QtWebEngine/hydra
#include "feed_app.h"
#include "policy_engine.h"
#include "qtwebengine_factory.h"
#include "request_filter.h"
#include "web_view_backend.h"

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimer>
#include <QUrlQuery>
#include <QWidget>
#include <algorithm>
#include <cstdio>
#include <functional>
#include <memory>
#include <unistd.h>

#ifndef HYDRA_SRC_DIR
#define HYDRA_SRC_DIR "../src"
#endif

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
	qint64 kib = 0;
	for (auto it = parent.cbegin(); it != parent.cend(); ++it) {
		int p = it.value(), hops = 0;
		while (p > 1 && p != me && hops++ < 16)
			p = parent.value(p, 0);
		if (p == me)
			kib += rss.value(it.key());
	}
	return kib / 1024.0;
}

static QString probe(web_view_backend *v, const QString &js) {
	struct answer { QString text; bool done = false; };
	auto a = std::make_shared<answer>();
	v->run_probe(js, [a](const QString &r) { a->text = r; a->done = true; });
	if (!wait_for([a] { return a->done; }, 30000))
		return QStringLiteral("(no answer in 30 s)");
	return a->text;
}

// The main-world hook: GraphQL responses as the page receives them. It holds
// nothing and grants nothing; it dispatches a DOM event the relay picks up.
static const char k_hook[] = R"JS(
(function () {
  if (window.__hydraFeedTap) return;
  window.__hydraFeedTap = 1;
  var post = function (url, name, text) {
    try {
      document.dispatchEvent(new CustomEvent('hydra-feed', { detail: {
        url: String(url).slice(0, 200), name: String(name || '').slice(0, 120),
        text: String(text).slice(0, 3000000) } }));
    } catch (e) {}
  };
  var name_of = function (body) {
    try {
      if (!body) return '';
      var s = typeof body === 'string' ? body
            : (body instanceof URLSearchParams) ? body.toString()
            : (body instanceof FormData) ? new URLSearchParams(body).toString() : '';
      var m = /(?:^|&)fb_api_req_friendly_name=([^&]*)/.exec(s);
      return m ? decodeURIComponent(m[1]) : '';
    } catch (e) { return ''; }
  };
  var X = XMLHttpRequest.prototype, open = X.open, send = X.send;
  X.open = function (m, u) { this.__hydra_u = u; return open.apply(this, arguments); };
  X.send = function (b) {
    var x = this;
    if (String(x.__hydra_u || '').indexOf('/api/graphql') !== -1) {
      var n = name_of(b);
      x.addEventListener('load', function () {
        try { post(x.__hydra_u, n, x.responseText); } catch (e) {}
      });
    }
    return send.apply(this, arguments);
  };
  var F = window.fetch;
  window.fetch = function (i, init) {
    var u = typeof i === 'string' ? i : (i && i.url) || '';
    var p = F.apply(this, arguments);
    if (String(u).indexOf('/api/graphql') !== -1) {
      var n = name_of(init && init.body);
      p.then(function (r) { r.clone().text().then(function (t) { post(u, n, t); }); })
       .catch(function () {});
    }
    return p;
  };
})();
)JS";

// The isolated relay: the hook's events, and the feed data the page was
// served inline with its HTML, both handed to the bridge.
static const char k_relay[] = R"JS(
(function () {
  var bridge = null, queue = [];
  var flush = function () {
    if (!bridge) return;
    while (queue.length) { var q = queue.shift(); bridge.take(q[0], q[1], q[2]); }
  };
  var take = function (name, url, text) {
    queue.push([name, url, text]);
    if (queue.length > 400) queue.shift();
    flush();
  };
  document.addEventListener('hydra-feed', function (e) {
    var d = e && e.detail;
    if (d) take(d.name, d.url, d.text);
  }, true);
  var inline_sent = false;
  var inline = function () {
    if (inline_sent) return;
    inline_sent = true;
    var s = document.querySelectorAll('script[type="application/json"]');
    for (var i = 0; i < s.length; ++i) {
      var t = s[i].textContent || '';
      if (t.indexOf('creation_time') !== -1) take('(inline)', location.pathname, t.slice(0, 3000000));
    }
  };
  setTimeout(inline, 8000);
  var start = function () {
    if (!window.hydraChannel) return setTimeout(start, 50);
    window.hydraChannel(function (objs) { bridge = objs.hydraFeed; flush(); });
  };
  start();
})();
)JS";

// What one page's responses added up to.
struct tally {
	QMap<QString, int> names;              // GraphQL friendly names
	QMap<QString, int> typenames;
	QMap<QString, QMap<QString, int>> enums;   // key path -> upper-case value -> count
	QMap<QString, int> sponsor_paths;      // paths whose key speaks of ads, set
	QMap<QString, int> sponsor_null;       // the same keys, present and null
	QMap<QString, QList<qint64>> creation; // creation_time by path, in arrival order
	int responses = 0, bytes = 0, unparsed = 0;
};

static bool enum_like(const QString &s) {
	static const QRegularExpression re(QStringLiteral("^[A-Z][A-Z0-9_]{2,40}$"));
	return re.match(s).hasMatch();
}

static QString shape(const QString &s) {
	QString out;
	for (const QChar c : s.left(24))
		out += c.isDigit() ? QLatin1Char('9') : c.isUpper() ? QLatin1Char('A')
		     : c.isLetter() ? QLatin1Char('a') : (c.unicode() < 128 ? c : QLatin1Char('*'));
	return out;
}

// Walks a response: tallies, and returns its skeleton.
static QJsonValue walk(const QJsonValue &v, const QString &path, const QString &key, tally &t) {
	if (v.isObject()) {
		QJsonObject out;
		const QJsonObject o = v.toObject();
		for (auto it = o.begin(); it != o.end(); ++it) {
			const QString k = it.key();
			const QString p = path + QLatin1Char('.') + k;
			if (k.contains(QLatin1String("sponsor"), Qt::CaseInsensitive) ||
			    k == QLatin1String("is_ad") || k == QLatin1String("ad_id") ||
			    k.contains(QLatin1String("_ad_"), Qt::CaseInsensitive)) {
				const QJsonValue x = it.value();
				if (x.isNull() || x.isUndefined() || (x.isBool() && !x.toBool()))
					t.sponsor_null[p.right(120)]++;
				else
					t.sponsor_paths[p.right(120)]++;
			}
			out.insert(k, walk(it.value(), p, k, t));
		}
		return out;
	}
	if (v.isArray()) {
		QJsonArray out;
		const QJsonArray a = v.toArray();
		for (int i = 0; i < a.size(); ++i) {
			const QJsonValue w = walk(a.at(i), path + QStringLiteral("[]"), key, t);
			if (i < 3)
				out.append(w);
		}
		return out;
	}
	if (v.isString()) {
		const QString s = v.toString();
		if (key == QLatin1String("__typename")) {
			t.typenames[s.left(60)]++;
			return s.left(60);
		}
		// Never a name or a person's attribute, whatever its case: page names
		// in capitals and commenters' genders came through on the first run.
		const bool personal = key.contains(QLatin1String("name")) ||
		                      key == QLatin1String("gender") || key.contains(QLatin1String("text"));
		if (!personal && enum_like(s)) {
			t.enums[path.right(120)][s]++;
			return s;
		}
		return shape(s);
	}
	if (v.isDouble()) {
		if (key == QLatin1String("creation_time") && v.toDouble() > 1e9) {
			// Keyed by where it sits, without array positions: a story's own
			// time and a comment's are different series.
			QString p = path;
			p.remove(QStringLiteral("[]"));
			t.creation[p.right(110)] << qint64(v.toDouble());
		}
		return key.endsWith(QLatin1String("time")) ? v : QJsonValue(0);
	}
	return v;   // bool, null
}

class feed_bridge : public QObject {
	Q_OBJECT
public:
	tally   *current = nullptr;
	QString  page;
	QString  corpus;
	int      kept = 0;
	// HYDRA_FEED_STORY: a story with comments, found in what was read, whose
	// own page is then loaded to see how its comments arrive. Never printed.
	bool     want_story = false;
	QUrl     story;
	QSet<QString> comment_ids;

	Q_INVOKABLE void take(const QString &name, const QString &url, const QString &text) {
		Q_UNUSED(url)
		if (!current)
			return;
		tally &t = *current;
		t.responses++;
		t.bytes += text.size();
		t.names[name.isEmpty() ? QStringLiteral("(unnamed)") : name]++;
		if (want_story && story.isEmpty())
			for (const feed_story &s : feed_app::stories_in(text))
				// A plain post: a video's page keeps its comments behind a click
				// (measured 2026-12-03, the first try).
				if (!s.sponsored && s.comments >= 30 && s.video_play.isEmpty() && s.kind.isEmpty() &&
				    QUrl(s.link).host().endsWith(QLatin1String("facebook.com")) &&
				    (s.link.contains(QLatin1String("/posts/")) || s.link.contains(QLatin1String("permalink")))) {
					story = QUrl(s.link);
					break;
				}
		// On a story's page: how many comments each answer holds, and how
		// many of those no earlier answer did. Counts only; the ids stay here.
		if (page == QLatin1String("story")) {
			const QList<feed_comment> cs = feed_app::comments_in(text);
			int fresh = 0, replies = 0;
			for (const feed_comment &c : cs) {
				fresh += !comment_ids.contains(c.id);
				replies += c.depth > 0;
			}
			for (const feed_comment &c : cs)
				comment_ids.insert(c.id);
			if (!cs.isEmpty())
				std::printf("  answer %s: %d comments (%d replies), %d not seen before\n",
				            qPrintable(name.isEmpty() ? QStringLiteral("(unnamed)") : name.left(50)),
				            int(cs.size()), replies, fresh);
			else if (text.contains(QLatin1String("\"Comment\"")))
				std::printf("  answer %s: holds Comment nodes the parser read none of\n",
				            qPrintable(name.left(50)));
		}
		QJsonArray skeletons;
		// GraphQL answers stream as several JSON documents, one per line.
		for (const QString &line : text.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
			QJsonParseError err;
			const QJsonDocument d = QJsonDocument::fromJson(line.toUtf8(), &err);
			if (err.error != QJsonParseError::NoError) {
				t.unparsed++;
				continue;
			}
			skeletons.append(walk(d.isObject() ? QJsonValue(d.object()) : QJsonValue(d.array()),
			                      QString(), QString(), t));
		}
		if (!corpus.isEmpty() && kept < 40 && !skeletons.isEmpty()) {
			QFile f(QStringLiteral("%1/%2-%3.json").arg(corpus, page).arg(kept++, 2, 10, QChar('0')));
			if (f.open(QIODevice::WriteOnly))
				f.write(QJsonDocument(QJsonObject{ { "name", name }, { "documents", skeletons } })
				            .toJson(QJsonDocument::Indented));
		}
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
	// HYDRA_FEED_CORPUS puts the skeletons somewhere else: a run measuring
	// addresses beyond the corpus's five must not change the corpus the
	// suites count (test_site_app holds its totals).
	const QString corpus = qEnvironmentVariableIsEmpty("HYDRA_FEED_CORPUS")
	                         ? QString::fromUtf8(HYDRA_SRC_DIR "/../evidence/feed")
	                         : QString::fromLocal8Bit(qgetenv("HYDRA_FEED_CORPUS"));
	QDir().mkpath(corpus);

	policy_engine       policy;
	request_filter      filter(&policy);
	qtwebengine_factory factory(&filter);
	feed_bridge         bridge;
	bridge.corpus = corpus;

	const struct { const char *tag, *url; } pages[] = {
		{ "home",      "https://www.facebook.com/" },
		{ "h_chr",     "https://www.facebook.com/?sk=h_chr" },
		{ "all",       "https://www.facebook.com/?filter=all&sk=h_chr" },
		{ "friends",   "https://www.facebook.com/?filter=friends&sk=h_chr" },
		{ "favorites", "https://www.facebook.com/?filter=favorites&sk=h_chr" },
		// Measured 2026-12-03 for the feed app's sources; only when named.
		{ "groups",    "https://www.facebook.com/?filter=groups&sk=h_chr" },
		{ "pages",     "https://www.facebook.com/?filter=pages&sk=h_chr" },
	};

	// **One view for every address.** The first run built and destroyed a view
	// per address and crashed (SIGSEGV) moving to the second.
	QWidget holder;
	holder.setAttribute(Qt::WA_DontShowOnScreen);
	holder.resize(1400, 2400);
	web_view_backend *v = factory.create_view(&holder);
	v->widget()->resize(holder.size());
	v->set_script_bridge(&bridge, QStringLiteral("hydraFeed"));
	v->inject_main_world_script(QStringLiteral("feed-tap"), QString::fromUtf8(k_hook));
	v->inject_script(QStringLiteral("feed-relay"), QString::fromUtf8(k_relay));
	holder.show();
	// HYDRA_FEED_PAGE names one address to read, in a process of its own: a
	// view reused across addresses crashed (SIGSEGV) loading the third.
	const QByteArray only = qgetenv("HYDRA_FEED_PAGE");
	bridge.want_story = qgetenv("HYDRA_FEED_STORY") == "1";
	for (const auto &pg : pages) {
		// HYDRA_FEED_PAGE names one address; unset, the first five, which
		// are the corpus's.
		if (only.isEmpty() ? (qstrcmp(pg.tag, "groups") == 0 || qstrcmp(pg.tag, "pages") == 0)
		                   : only != pg.tag)
			continue;
		tally t;
		bridge.current = &t;
		bridge.page = QString::fromLatin1(pg.tag);
		bridge.kept = 0;
		v->load(QUrl(QString::fromLatin1(pg.url)));
		spin(20000);
		for (int i = 0; i < 6; ++i) {
			probe(v, QStringLiteral("window.scrollBy(0, innerHeight * 2); 'ok'"));
			spin(5000);
		}
		const QUrl landed = v->url();
		QStringList keys;
		for (const auto &q : QUrlQuery(landed).queryItems())
			// A value only where it is a short word, as `sk=h_chr` is; anything
			// else could be an id, and only its key is said.
			keys << q.first + (QRegularExpression(QStringLiteral("^[a-z_]{1,12}$"))
			                     .match(q.second).hasMatch()
			                     ? QLatin1Char('=') + q.second : QStringLiteral("=..."));
		std::printf("\n== %s: landed on %s?%s, engine %.0f MiB ==\n", pg.tag,
		            qPrintable(landed.path()), qPrintable(keys.join('&')), engine_rss_mib());
		std::printf("%s\n", qPrintable(probe(v, QStringLiteral(R"JS(
		  (function () {
		    var q = function (s) { return document.querySelectorAll(s).length; };
		    var sponsored = 0;
		    var w = document.createTreeWalker(document.body, NodeFilter.SHOW_TEXT);
		    var n;
		    while ((n = w.nextNode())) if (n.nodeValue.trim() === 'Sponsored') ++sponsored;
		    return [
		      '  DOM: [role=article] ' + q('[role="article"]') +
		      ', [aria-posinset] ' + q('[aria-posinset]') +
		      ', [data-pagelet^=FeedUnit] ' + q('[data-pagelet^="FeedUnit"]'),
		      '  DOM ad signals: /ads/about links ' + q('a[href*="/ads/about"]') +
		      ', l.php links ' + q('a[href*="l.facebook.com/l.php"]') +
		      ', "Sponsored" text nodes ' + sponsored +
		      ', [aria-labelledby] spans ' + q('span[aria-labelledby]')
		    ].join('\n');
		  })()
		)JS"))));
		std::printf("  responses %d (%d KiB), unparsed lines %d\n", t.responses,
		            t.bytes / 1024, t.unparsed);
		for (auto it = t.names.cbegin(); it != t.names.cend(); ++it)
			std::printf("    query %-50s x%d\n", qPrintable(it.key()), it.value());
		// Newest first? Per series, the share of neighbours in descending order
		// and how far back it reaches.
		const qint64 now = QDateTime::currentSecsSinceEpoch();
		for (auto it = t.creation.cbegin(); it != t.creation.cend(); ++it) {
			const QList<qint64> &c = it.value();
			if (c.size() < 4)
				continue;
			int down = 0;
			qint64 oldest = now;
			for (int i = 1; i < c.size(); ++i)
				down += c.at(i) <= c.at(i - 1);
			for (qint64 x : c)
				oldest = qMin(oldest, x);
			std::printf("  times %s: %d, %d of %d newest-first, oldest %.1f h ago\n",
			            qPrintable(it.key().right(70)), int(c.size()), down, int(c.size()) - 1,
			            (now - oldest) / 3600.0);
		}
		QList<QPair<int, QString>> types;
		for (auto it = t.typenames.cbegin(); it != t.typenames.cend(); ++it)
			types << qMakePair(it.value(), it.key());
		std::sort(types.begin(), types.end(), std::greater<>());
		QStringList top;
		for (int i = 0; i < types.size() && i < 14; ++i)
			top << QStringLiteral("%1 %2").arg(types[i].second).arg(types[i].first);
		std::printf("  __typename: %s\n", qPrintable(top.join(", ")));
		for (auto it = t.enums.cbegin(); it != t.enums.cend(); ++it) {
			const QString p = it.key();
			if (!p.contains(QLatin1String("category"), Qt::CaseInsensitive) &&
			    !p.contains(QLatin1String("sponsor"), Qt::CaseInsensitive) &&
			    !p.contains(QLatin1String("feed"), Qt::CaseInsensitive) &&
			    !p.contains(QLatin1String("story_type"), Qt::CaseInsensitive) &&
			    !p.contains(QLatin1String("ranking"), Qt::CaseInsensitive))
				continue;
			QStringList vals;
			for (auto e = it.value().cbegin(); e != it.value().cend(); ++e)
				vals << QStringLiteral("%1 x%2").arg(e.key()).arg(e.value());
			std::printf("  enum %s: %s\n", qPrintable(p.right(90)), qPrintable(vals.join(", ")));
		}
		for (auto it = t.sponsor_paths.cbegin(); it != t.sponsor_paths.cend(); ++it)
			std::printf("  ad-ish key SET  %s x%d\n", qPrintable(it.key().right(100)), it.value());
		for (auto it = t.sponsor_null.cbegin(); it != t.sponsor_null.cend(); ++it)
			std::printf("  ad-ish key null %s x%d\n", qPrintable(it.key().right(100)), it.value());
		bridge.current = nullptr;
	}
	// **A story's own page, for how its comments arrive.** Loaded and
	// scrolled, nothing clicked -- "View more comments" is a click, so only
	// what the page brings by itself is seen. Its answers are kept as
	// skeletons like the rest; the address is never printed.
	if (bridge.want_story) {
		if (bridge.story.isEmpty()) {
			std::printf("\n== story: none with five comments in what was read ==\n");
		} else {
			tally t;
			bridge.current = &t;
			bridge.page = QStringLiteral("story");
			bridge.kept = 0;
			bridge.want_story = false;
			v->load(bridge.story);
			spin(20000);
			// **The one click allowed** (holder, 2026-12-03): what shows a
			// story's comments -- "View more comments", "N comments", "View
			// all comments" -- and nothing else: no reaction, no reply, no
			// "See more" on a post. At most three, each named by its words'
			// shape only.
			// HYDRA_FEED_NOCLICK=1: nothing pressed, for what comes by itself.
			const int clicks = qgetenv("HYDRA_FEED_NOCLICK") == "1" ? 0 : 3;
			for (int i = 0; i < clicks; ++i) {
				const QString clicked = probe(v, QStringLiteral(R"JS(
				  (function () {
				    var re = /^(view (more|all|previous|\d+ (more|previous)) (comments?|replies)|\d[\d,.]*\s*(k\s*)?comments?|most relevant|all comments)$/i;
				    var els = document.querySelectorAll('[role="button"], [role="link"], span');
				    for (var i = 0; i < els.length; ++i) {
				      var t = (els[i].innerText || '').trim();
				      if (t.length > 40 || !re.test(t)) continue;
				      var b = els[i].closest('[role="button"], [role="link"]') || els[i];
				      if (b.__hydraClicked) continue;
				      b.__hydraClicked = 1;
				      b.click();
				      return t.replace(/[0-9]/g, '9');
				    }
				    return 'nothing to click';
				  })()
				)JS"));
				std::printf("  click %d: %s\n", i + 1, qPrintable(clicked));
				spin(6000);
				probe(v, QStringLiteral("window.scrollBy(0, innerHeight * 2); 'ok'"));
				spin(3000);
				if (clicked == QLatin1String("nothing to click"))
					break;
			}
			// HYDRA_FEED_ALLCOMMENTS=1: the sort menu ("Most relevant"), then
			// its "All comments" -- the two presses that show the rest (holder,
			// 2026-12-04). Pressed as a person's pointer would, since a menu
			// item may answer pointer events rather than a bare click. Each
			// item is printed as a letter for the words it holds, never the
			// words: R relevant, N newest, A all comments, ? anything else.
			if (qgetenv("HYDRA_FEED_ALLCOMMENTS") == "1") {
				const QString press_js = QStringLiteral(R"JS(
				  var press = function (el) {
				    var r = el.getBoundingClientRect();
				    var o = { bubbles: true, cancelable: true, view: window, button: 0,
				              clientX: r.left + r.width / 2, clientY: r.top + r.height / 2 };
				    el.dispatchEvent(new PointerEvent('pointerdown', o));
				    el.dispatchEvent(new MouseEvent('mousedown', o));
				    el.dispatchEvent(new PointerEvent('pointerup', o));
				    el.dispatchEvent(new MouseEvent('mouseup', o));
				    el.dispatchEvent(new MouseEvent('click', o));
				  };
				)JS");
				std::printf("  sort: %s\n", qPrintable(probe(v, press_js + QStringLiteral(R"JS(
				  (function () {
				    var els = document.querySelectorAll('[role="button"]');
				    for (var i = 0; i < els.length; ++i)
				      if (/^most relevant$/i.test((els[i].innerText || '').trim())) { press(els[i]); return 'opened'; }
				    return 'no sort button';
				  })()
				)JS"))));
				spin(3000);
				std::printf("  menu: %s\n", qPrintable(probe(v, press_js + QStringLiteral(R"JS(
				  (function () {
				    var q = function (s) { return document.querySelectorAll(s).length; };
				    var census = 'menu ' + q('[role="menu"]') + ', menuitem ' + q('[role="menuitem"]') +
				      ', menuitemradio ' + q('[role="menuitemradio"]') + ', option ' + q('[role="option"]') +
				      ', dialog ' + q('[role="dialog"]');
				    var items = document.querySelectorAll('[role="menuitem"], [role="menuitemradio"], [role="option"]');
				    var shapes = '';
				    var all = null;
				    for (var i = 0; i < items.length; ++i) {
				      var t = (items[i].innerText || '').trim().split(/\n/)[0];
				      var k = /relevant/i.test(t) ? 'R' : /newest/i.test(t) ? 'N' : /^all comments$/i.test(t) ? 'A' : '?';
				      shapes += k;
				      if (k === 'A' && !all) all = items[i];
				    }
				    if (all) press(all);
				    return census + '; items ' + shapes + (all ? '; pressed A' : '; no A');
				  })()
				)JS"))));
				spin(8000);
				// Where the comments scroll: the nearest box around the last
				// comment that scrolls by itself, else the window. And what
				// could be pressed, printed only where every word is one of
				// the interface's; anything else is a '?'.
				const QString scroll_js = QStringLiteral(R"JS(
				  (function () {
				    var c = document.querySelectorAll('[aria-label^="Comment by"]');
				    var box = null;
				    for (var n = c.length - 1; n >= 0 && !box; --n)
				      for (var e = c[n].parentElement; e && !box; e = e.parentElement) {
				        var st = getComputedStyle(e);
				        if (/(auto|scroll)/.test(st.overflowY) && e.scrollHeight > e.clientHeight + 50) box = e;
				      }
				    var boxes = 0;
				    var ds = document.querySelectorAll('[role="dialog"] *');
				    for (var b = 0; b < ds.length; ++b) {
				      var sb = getComputedStyle(ds[b]);
				      if (/(auto|scroll)/.test(sb.overflowY) && ds[b].scrollHeight > ds[b].clientHeight + 50) ++boxes;
				    }
				    if (box) box.scrollTop = box.scrollHeight; else window.scrollBy(0, innerHeight * 2);
				    var ui = /^(view|see|show|hide|more|all|previous|earlier|comments?|repl(y|ies)|most|relevant|newest|of|9|write|a)$/i;
				    var words = {};
				    var els = document.querySelectorAll('[role="button"]');
				    for (var i = 0; i < els.length; ++i) {
				      var t = (els[i].innerText || '').trim().replace(/[0-9][0-9,.]*/g, '9');
				      if (!t || t.length > 40 || !/(comment|repl|more|previous)/i.test(t)) continue;
				      var ok = t.split(/\s+/).every(function (w) { return ui.test(w); });
				      words[ok ? t : '?'] = (words[ok ? t : '?'] || 0) + 1;
				    }
				    var list = Object.keys(words).map(function (k) { return k + ' x' + words[k]; }).join(' | ');
				    var labels = {};
				    for (var j = 0; j < c.length; ++j) labels[c[j].getAttribute('aria-label')] = 1;
				    // Anything at all reading "more comments" or "previous comments",
				    // pressable or not: its tag and role.
				    var any = [];
				    var all = document.querySelectorAll('div, span, a');
				    for (var k = 0; k < all.length && any.length < 6; ++k) {
				      var x = all[k];
				      if (x.children.length > 2) continue;
				      var u = (x.innerText || '').trim();
				      if (u.length < 40 && /(more|previous|earlier|all) comments/i.test(u))
				        any.push(x.tagName + '/' + (x.getAttribute('role') || '-') + (x.closest('[role="button"]') ? '/in-button' : ''));
				    }
				    var dl = document.querySelectorAll('[role="dialog"]');
				    var inside = 0;
				    for (var m = 0; m < c.length; ++m) inside += c[m].closest('[role="dialog"]') ? 1 : 0;
				    return (box ? 'box' + (box.closest('[role="dialog"]') ? ' in dialog' : '') : 'window') +
				      ', ' + boxes + ' scrolling in dialogs, comments ' + c.length + ' (' + Object.keys(labels).length +
				      ' distinct, ' + inside + ' in a dialog); ' + list + '; text: ' + (any.join(' ') || 'none');
				  })()
				)JS");
				for (int i = 0; i < 3; ++i) {
					std::printf("  scroll %d: %s\n", i + 1, qPrintable(probe(v, scroll_js)));
					spin(4000);
				}
				// Replies: three "View N replies" pressed, one at a time.
				for (int i = 0; i < 3; ++i) {
					std::printf("  replies %d: %s\n", i + 1, qPrintable(probe(v, press_js + QStringLiteral(R"JS(
					  (function () {
					    var els = document.querySelectorAll('[role="button"]');
					    for (var i = 0; i < els.length; ++i) {
					      var t = (els[i].innerText || '').trim();
					      if (!/^view (all )?[0-9]+ repl(y|ies)$/i.test(t) || els[i].__hydraClicked) continue;
					      els[i].__hydraClicked = 1;
					      press(els[i]);
					      return 'pressed ' + t.replace(/[0-9]+/g, '9');
					    }
					    return 'none';
					  })()
					)JS"))));
					spin(5000);
				}
			}
			for (int i = 0; i < 8 && clicks == 0; ++i) {
				probe(v, QStringLiteral("window.scrollBy(0, innerHeight * 2); 'ok'"));
				spin(4000);
			}
			std::printf("%s\n", qPrintable(probe(v, QStringLiteral(R"JS(
			  (function () {
			    var q = function (s) { return document.querySelectorAll(s).length; };
			    // The words of what could be pressed for comments, as shapes.
			    var words = {};
			    var els = document.querySelectorAll('[role="button"], [role="link"]');
			    for (var i = 0; i < els.length; ++i) {
			      var t = (els[i].innerText || '').trim();
			      if (t.length < 40 && /comment|repl|relevant/i.test(t))
			        words[t.replace(/[0-9]+/g, '9').replace(/\b[A-Z][a-z]+\b/g, 'Name')] = 1;
			    }
			    var lab = document.querySelector('[role="article"][aria-label^="Comment by"]');
			    return '  buttons: ' + Object.keys(words).join(' | ') +
			      '\n  a label: ' + (lab ? lab.getAttribute('aria-label').replace(/[^\s]/g, 'a').slice(0, 60) : '-') +
			      '\n  DOM: [role=article] ' + q('[role="article"]') +
			      ', [aria-label^="Comment by"] ' + q('[aria-label^="Comment by"]') +
			      ', [role=article][aria-label*="omment"] ' + q('[role="article"][aria-label*="omment"]');
			  })()
			)JS"))));
			std::printf("\n== story: landed on a %s page, %d responses (%lld KiB) ==\n",
			            v->url().path().contains(QLatin1String("/posts/")) ? "posts"
			            : v->url().path().contains(QLatin1String("permalink")) ? "permalink" : "other",
			            t.responses, (long long)(t.bytes / 1024));
			std::printf("  Comment nodes in the answers: %d\n", t.typenames.value(QStringLiteral("Comment")));
			for (auto it = t.names.cbegin(); it != t.names.cend(); ++it)
				std::printf("    query %-50s x%d\n", qPrintable(it.key()), it.value());
			bridge.current = nullptr;
		}
	}
	v->set_script_bridge(nullptr, QStringLiteral("hydraFeed"));
	return 0;
}

#include "try_feed_live.moc"
