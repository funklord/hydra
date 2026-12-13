// Messenger's capture against the real page, read-only, on a COPY of a
// logged-in profile (project.md, *Site apps*: the measurement the fixture
// cannot make). The holder lent their profile for this on 2026-12-02,
// read-only.
//
//   HYDRA_LIVE_OK=1 ./try_site_live
//
// **What it does to the account: nothing it writes.** It loads Messenger's
// page, as opening Messenger in a browser does, reads what the page shows and
// scrolls the open conversation back. It never sends, never clicks anything on
// the page, never opens a conversation the page did not open itself.
//
// **What it prints: shapes and counts, never content.** No name, no message
// text, no conversation id reaches the output: a label is printed as its
// shape (letters as `a`/`A`, digits as `9`) and cut at the first colon, which
// is where Messenger's labels start quoting the message.
//
// It refuses to run without HYDRA_LIVE_OK=1, so nobody runs it against an
// account by accident, and it needs the profile copy laid down first -- where
// live_paths.cpp's test mode looks for this driver's profile:
//   ~/.qttest/share/try_site_live/QtWebEngine/hydra
#include "message_store.h"
#include "messenger_app.h"
#include "messenger_watch.h"
#include "policy_engine.h"
#include "qtwebengine_factory.h"
#include "request_filter.h"
#include "site_app.h"
#include "web_view_backend.h"

#include <QApplication>
#include <QImage>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QHash>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimer>
#include <QWidget>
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

// Resident memory of this process's descendants -- the engine's processes --
// in MiB, read from /proc.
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

// A label as its shape: no letter or digit of it survives, and nothing after
// the first colon, where Messenger quotes the message.
static QString shape(QString s) {
	const int colon = s.indexOf(QLatin1Char(':'), s.indexOf(QLatin1String("by ")));
	if (colon > 0)
		s = s.left(colon + 1) + QStringLiteral(" ...");
	QString out;
	for (const QChar c : std::as_const(s))
		out += c.isDigit() ? QLatin1Char('9') : c.isUpper() ? QLatin1Char('A')
		     : c.isLetter() ? QLatin1Char('a') : c;
	return out.left(120);
}

// **The answer is held in shared ownership, not on this frame.** A sleeping
// page answers slowly; the first version waited 8 s, returned, and the late
// answer then wrote into the finished frame -- the run aborted with "malloc():
// unaligned tcache chunk" and the probes' outputs came out one place late.

// **The art around the words** (holder, 2026-12-12: avatars, who is online,
// stickers, the squirrel, a conversation's background). Shapes, kinds of
// address, sizes and counts only: what the window would need to draw them.
static const char *k_art_probe = R"JS(
  (function () {
    var shape = function (t) { return String(t || '').replace(/\p{L}+/gu, 'a').replace(/[0-9]+/g, '9')
                                  .replace(/[^\x00-\x7f]+/g, '*').slice(0, 40); };
    var kind = function (src) { src = String(src || ''); return src.split(':')[0] +
      (src.indexOf('fbcdn') !== -1 ? ' fbcdn' : '') + (/\/t39\.1997|sticker/i.test(src) ? ' sticker-ish' : '') +
      (/stp=|_s\d+x\d+|\/[ps]\d+x\d+\//.test(src) ? ' sized' : ''); };
    var count = function (o, k) { o[k] = (o[k] || 0) + 1; };
    var size = function (e) { var r = e.getBoundingClientRect(); return Math.round(r.width) + 'x' + Math.round(r.height); };
    var green = function (e) { var c = getComputedStyle(e).backgroundColor; var m = /rgba?\((\d+), (\d+), (\d+)/.exec(c);
      return m && +m[2] > 150 && +m[1] < 120 && +m[3] < 120; };
    var out = {};
    // The conversation list's rows.
    var rows = document.querySelectorAll('a[href*="/t/"]');
    var row_pics = {}, row_dots = 0, row_labels = {}, row_svgimg = 0, row_imgs = 0;
    for (var i = 0; i < rows.length; ++i) {
      var r = rows[i];
      var imgs = r.querySelectorAll('img');
      var svgi = r.querySelectorAll('image');
      row_imgs += imgs.length; row_svgimg += svgi.length;
      for (var j = 0; j < imgs.length; ++j) count(row_pics, 'img ' + kind(imgs[j].currentSrc || imgs[j].src) + ' ' + size(imgs[j]));
      for (var j = 0; j < svgi.length; ++j) count(row_pics, 'svg-image ' + kind(svgi[j].getAttribute('xlink:href') || svgi[j].getAttribute('href')) + ' ' + size(svgi[j]));
      var all = r.querySelectorAll('*');
      for (var j = 0; j < all.length; ++j) {
        if (green(all[j])) { ++row_dots; count(row_labels, 'green ' + size(all[j]) + ' label:' + shape(all[j].getAttribute('aria-label'))); }
        var l = all[j].getAttribute('aria-label');
        if (l && /active|online|now/i.test(l)) count(row_labels, 'label ' + shape(l));
      }
    }
    out.list = { rows: rows.length, imgs: row_imgs, svg_images: row_svgimg, pictures: row_pics, dots: row_dots, marks: row_labels };
    // The open conversation: its header, its background, its messages' art.
    var m = document.querySelector('[role="main"]');
    if (m) {
      var bg = {};
      var all = m.querySelectorAll('*');
      for (var i = 0; i < all.length; ++i) {
        var cs = getComputedStyle(all[i]);
        if (cs.backgroundImage && cs.backgroundImage !== 'none')
          count(bg, (cs.backgroundImage.indexOf('url(') === 0 ? 'url ' + kind(cs.backgroundImage.slice(5)) :
                     cs.backgroundImage.split('(')[0]) + ' ' + size(all[i]));
      }
      out.backgrounds = bg;
      var vars = {};
      var st = getComputedStyle(m);
      ['--messenger-card-background', '--chat-outgoing-message-bubble-background-color',
       '--chat-incoming-message-bubble-background-color', '--chat-composer-button-color',
       '--chat-outgoing-message-text-color', '--chat-theme-gradient', '--wash'].forEach(function (k) {
        var v = st.getPropertyValue(k); if (v) vars[k] = v.trim().slice(0, 60); });
      out.theme_vars = vars;
      var head = {};
      var hi = m.querySelectorAll('img, image');
      for (var i = 0; i < hi.length; ++i) {
        var rr = hi[i].getBoundingClientRect();
        if (rr.top < m.getBoundingClientRect().top + 90)
          count(head, hi[i].tagName + ' ' + kind(hi[i].currentSrc || hi[i].src || hi[i].getAttribute('xlink:href')) + ' ' + size(hi[i]));
      }
      out.header_pictures = head;
      var hl = {};
      var hls = m.querySelectorAll('[aria-label], span');
      for (var i = 0; i < hls.length && i < 4000; ++i) {
        var t = hls[i].getAttribute('aria-label') || (hls[i].children.length ? '' : hls[i].textContent);
        if (t && /^(active|online)|active now|\bago$/i.test(t.trim())) count(hl, shape(t));
      }
      out.header_status = hl;
      var art = {}, labels = {};
      var mi = document.querySelectorAll('[data-message-id] img, [role="row"] img, [data-message-id] image, [role="row"] image');
      for (var i = 0; i < mi.length; ++i) {
        var e = mi[i];
        var src = e.currentSrc || e.src || e.getAttribute('xlink:href') || '';
        var rr = e.getBoundingClientRect();
        if (rr.width < 40 && rr.height < 40) continue;   // emoji and small avatars
        count(art, e.tagName + ' ' + kind(src) + ' ' + size(e) + ' alt:' + shape(e.getAttribute('alt')) +
                   ' label:' + shape(e.getAttribute('aria-label') || (e.closest('[aria-label]') || {getAttribute: function(){return ''}}).getAttribute('aria-label')));
      }
      out.message_art = art;
      var lb = m.querySelectorAll('[aria-label]');
      for (var i = 0; i < lb.length; ++i) {
        var l = lb[i].getAttribute('aria-label');
        if (/sticker|gif|react|theme|avatar|profile|seen by|active/i.test(l.split(':')[0]))
          count(labels, shape(l.split(':')[0]));
      }
      out.labels = labels;
      // Small avatars beside the messages (the app draws one at a run's end).
      var small = {};
      var si = document.querySelectorAll('[role="row"] img, [role="row"] image, [data-message-id] img');
      for (var i = 0; i < si.length; ++i) {
        var rr = si[i].getBoundingClientRect();
        if (rr.width >= 14 && rr.width <= 40) count(small, si[i].tagName + ' ' + kind(si[i].currentSrc || si[i].src || si[i].getAttribute('xlink:href')) + ' ' + size(si[i]) + ' alt:' + shape(si[i].getAttribute('alt')));
      }
      out.small_pictures = small;
    }
    return JSON.stringify(out, null, 1);
  })()
)JS";

// The second look (2026-12-12), from what the first found: which hosts the
// pictures are on (host names only), where a reaction and a sender's small
// picture sit relative to the message element, and the data: sticker.
static const char *k_art_probe2 = R"JS(
  (function () {
    var shape = function (t) { return String(t || '').replace(/\p{L}+/gu, 'a').replace(/[0-9]+/g, '9')
                                  .replace(/[^\x00-\x7f]+/g, '*').slice(0, 40); };
    var ui = /^(seen|seen by|sent|delivered|edited|replied|reply|react|more|forward|you|active|now|ago|reacted|to|this|see|who|with|reaction|reactions|message|actions|sticker|gif|photo|video|link|unsent|a|an|the|and|on|in)$/i;
    var said = function (t) { t = String(t || '').trim(); var w = t.split(/\s+/);
      return w.every(function (x) { return ui.test(x.replace(/[^\p{L}]/gu, '')) || /^[0-9]+$/.test(x) || !/\p{L}/u.test(x); }) ? t.slice(0, 60) : shape(t); };
    var count = function (o, k) { o[k] = (o[k] || 0) + 1; };
    var out = { hosts: {}, reaction_where: {}, small_where: {}, data_where: {}, short_labels: {}, header_leaves: {} };
    var pics = document.querySelectorAll('img');
    for (var i = 0; i < pics.length; ++i) {
      var src = pics[i].currentSrc || pics[i].src || '';
      var m = /^https:\/\/([^\/]+)/.exec(src);
      var r = pics[i].getBoundingClientRect();
      if (m) count(out.hosts, m[1].replace(/^[a-z0-9\-]+\.(xx\.)?fbcdn/, '*.fbcdn').replace(/-[a-z0-9]+-[0-9]\./, '-*.') + ' ' + Math.round(r.width));
    }
    var depth_to = function (e, sel) { var d = 0; for (var u = e; u; u = u.parentElement, ++d) if (u.matches && u.matches(sel)) return d; return -1; };
    var msg_rel = function (e) {
      var inside = e.closest('[data-message-id]');
      if (inside) return 'inside message, depth ' + depth_to(e, '[data-message-id]');
      // The nearest ancestor holding exactly one message.
      for (var u = e.parentElement, d = 1; u && d < 12; u = u.parentElement, ++d) {
        var n = u.querySelectorAll('[data-message-id]').length;
        if (n === 1) return 'beside one message, common ancestor up ' + d;
        if (n > 1) return 'among ' + n + ' messages, up ' + d;
      }
      return 'no message near';
    };
    var lb = document.querySelectorAll('[aria-label]');
    for (var i = 0; i < lb.length; ++i) {
      var l = lb[i].getAttribute('aria-label');
      if (/reaction/i.test(l)) {
        count(out.reaction_where, msg_rel(lb[i]) + ' | ' + l.replace(/[0-9]+/g, '9').replace(/\p{L}+/gu, function (w) { return ui.test(w) ? w : 'a'; }).slice(0, 60) +
              ' | imgs ' + lb[i].querySelectorAll('img').length + ' text ' + shape(lb[i].textContent));
      } else if (l.split(/\s+/).length <= 4 && !lb[i].closest('nav, [role="navigation"]')) {
        count(out.short_labels, said(l));
      }
    }
    for (var i = 0; i < pics.length; ++i) {
      var r = pics[i].getBoundingClientRect();
      var src = pics[i].currentSrc || pics[i].src || '';
      if (r.width >= 24 && r.width <= 32) count(out.small_where, msg_rel(pics[i]) + ' alt ' + shape(pics[i].getAttribute('alt')));
      if (src.indexOf('data:') === 0) count(out.data_where, msg_rel(pics[i]) + ' ' + src.slice(0, 20) + ' len ' + src.length +
            ' ' + Math.round(r.width) + 'x' + Math.round(r.height) + ' alt ' + shape(pics[i].getAttribute('alt')));
    }
    var m = document.querySelector('[role="main"]');
    if (m) {
      var top = m.getBoundingClientRect().top;
      var leaves = m.querySelectorAll('span, div');
      for (var i = 0; i < leaves.length; ++i) {
        if (leaves[i].children.length) continue;
        var rr = leaves[i].getBoundingClientRect();
        if (rr.top - top > 80 || rr.height === 0) continue;
        var t = (leaves[i].textContent || '').trim();
        if (t) count(out.header_leaves, said(t));
      }
    }
    return JSON.stringify(out, null, 1);
  })()
)JS";

static QString probe(web_view_backend *v, const char *js) {
	struct answer { QString text; bool done = false; };
	auto a = std::make_shared<answer>();
	v->run_probe(QString::fromUtf8(js), [a](const QString &r) { a->text = r; a->done = true; });
	if (!wait_for([a] { return a->done; }, 30000))
		return QStringLiteral("(no answer in 30 s)");
	return a->text;
}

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
	messenger_app       messenger(&store);
	// Pictures the page fetched with its own session (#messenger-pictures).
	int page_pictures = 0, page_largest = 0;
	QObject::connect(&messenger, &messenger_app::picture, [&](const QUrl &, const QImage &i) {
		++page_pictures;
		page_largest = qMax(page_largest, qMax(i.width(), i.height()));
	});
	const double base_mib = engine_rss_mib();
	std::printf("engine processes before any page: %.0f MiB\n", base_mib);

	// --- Read with no window (#site-app-background), HYDRA_SITE_WATCH=1 ---
	// The cycle main_window runs when the window is closed, with minutes made
	// seconds: to the list, let go, looked at, read again. Counts only.
	if (qgetenv("HYDRA_SITE_WATCH") == "1") {
		site_app_host host(&factory, &messenger);
		messenger_watch watch(&host, &messenger, &store);
		watch.set_notify(true);
		int announced = 0;
		// Why each announcement was made, as counts: the conversation's state
		// before this read (kept by the slot below, which runs after the
		// watch's own) against now. Phase 0 is the first load, 1 after a look.
		struct was { bool unread = false; QString snippet; bool known = false; };
		QHash<QString, was> prev;
		int phase = 0;
		QHash<QString, int> why;
		QObject::connect(&watch, &messenger_watch::arrived, [&](const QString &id, const QString &) {
			++announced;
			const was w = prev.value(id);
			const site_thread t = store.thread("messenger", id);
			const QString k = QString("phase %1: %2").arg(phase)
			  .arg(!w.known ? "not in the list before"
			       : !w.unread && w.snippet == t.snippet ? "turned unread, same line"
			       : !w.unread ? "turned unread, new line"
			       : "line changed while unread");
			why[k] += 1;
		});
		QObject::connect(&store, &message_store::threads_changed, [&](const QString &) {
			for (const site_thread &t : store.threads("messenger"))
				prev[t.id] = was{ t.unread, t.snippet, true };
		});
		int loads = 0;
		host.start();
		QObject::connect(host.view(), &web_view_backend::load_finished, [&loads](bool) { ++loads; });
		const bool read = wait_for([&] {
			return host.current() == site_app_host::state::reading && !store.threads("messenger").isEmpty();
		}, 60000);
		const auto unread = [&] {
			int n = 0;
			for (const site_thread &t : store.threads("messenger"))
				n += t.unread;
			return n;
		};
		std::printf("first read: %s, %d conversations, %d unread, on %s\n", read ? "yes" : "no",
		            int(store.threads("messenger").size()), unread(),
		            messenger_app::thread_of(host.page_url()).isEmpty() ? "the list" : "a conversation");
		if (!read) {
			host.stop();
			return 1;
		}
		spin(20000);   // the list as it settles, still in the first load
		int timeless = 0, row = 0;
		QStringList where;
		for (const site_thread &t : store.threads("messenger")) {
			++row;
			if (t.last.valid())
				continue;
			++timeless;
			// Which rows, and the shape of the line's last field -- where an
			// unread time would be -- with letters and digits shapes only.
			const QString tail = t.snippet.section(QStringLiteral(" · "), -1).right(14);
			where << QString("#%1%2 %3").arg(row).arg(t.unread ? "u" : "").arg(shape(tail));
		}
		std::printf("rows with no time: %s\n", qPrintable(where.join(", ")));
		std::printf("settled: %d conversations, %d unread, %d with no time read; announced so far %d\n",
		            int(store.threads("messenger").size()), unread(), timeless, announced);
		host.command(QStringLiteral("list"));
		host.set_away({ 20000, 60000, 15000 });
		const bool gone = wait_for([&] { return host.view()->discarded(); }, 60000);
		std::printf("let go: %s, engine %.0f MiB\n", gone ? "yes" : "no", engine_rss_mib());
		int lists = 0;
		QObject::connect(&store, &message_store::threads_changed, [&lists](const QString &) { ++lists; });
		phase = 1;
		const int before = loads;
		const bool looked = wait_for([&] { return loads > before && lists > 0; }, 120000);
		std::printf("a look: %s, %d load(s), %d conversations, %d unread, on %s\n",
		            looked ? "read the list again" : "read nothing", loads - before,
		            int(store.threads("messenger").size()), unread(),
		            messenger_app::thread_of(host.page_url()).isEmpty() ? "the list" : "a conversation");
		const bool again = wait_for([&] { return host.view()->discarded() && !host.checking(); }, 60000);
		std::printf("let go after the look: %s, engine %.0f MiB; announced: %d\n",
		            again ? "yes" : "no", engine_rss_mib(), announced);
		for (auto it = why.cbegin(); it != why.cend(); ++it)
			std::printf("  %s: %d\n", qPrintable(it.key()), it.value());
		host.stop();
		return looked && gone && again ? 0 : 1;
	}

	// --- A plain view of the same page, shown off screen: the comparison ---
	{
		QWidget holder;
		holder.setAttribute(Qt::WA_DontShowOnScreen);
		holder.resize(1400, 2400);
		web_view_backend *plain = factory.create_view(&holder);
		plain->widget()->resize(holder.size());
		holder.show();
		plain->load(messenger.start_url());
		spin(45000);
		std::printf("plain view, 45 s after loading:     %.0f MiB\n", engine_rss_mib());
	}
	spin(8000);
	std::printf("after the plain view is gone:        %.0f MiB\n", engine_rss_mib());

	// --- The site app: diet, and asleep between tasks ---
	site_app_host host(&factory, &messenger);
	host.start();
	const bool on_site = wait_for([&] {
		return host.current() == site_app_host::state::reading ||
		       host.current() == site_app_host::state::needs_you;
	}, 60000);
	std::printf("\nsite app state: %s (%s)\n",
	            !on_site ? "did not settle"
	            : host.current() == site_app_host::state::reading ? "reading" : "needs you",
	            messenger_app::thread_of(host.page_url()).isEmpty()
	              ? "no conversation open" : "a conversation open");
	if (host.current() != site_app_host::state::reading) {
		host.stop();
		return 1;
	}
	spin(30000);
	std::printf("site app, awake then asleep:         %.0f MiB (awake now: %s)\n",
	            engine_rss_mib(), host.awake() ? "yes" : "no");

	// --- What the page looks like, as counts ---
	// Woken first: asleep, a probe waits on a throttled page.
	host.command("scan");
	spin(2000);
	web_view_backend *v = host.view();
	std::printf("\nthe page's shape:\n%s\n", qPrintable(probe(v, R"JS(
	  (function () {
	    var q = function (s) { return document.querySelectorAll(s).length; };
	    var labels = Array.prototype.slice.call(document.querySelectorAll('[aria-label]'))
	                   .map(function (e) { return e.getAttribute('aria-label'); });
	    return [
	      '  [role=log]               ' + q('[role="log"]'),
	      '  [data-message-id]        ' + q('[data-message-id]'),
	      '  a[href*="/t/"]           ' + q('a[href*="/t/"]'),
	      '  [role=row]               ' + q('[role="row"]'),
	      '  [role=grid]              ' + q('[role="grid"]'),
	      '  labels saying "sent"     ' + labels.filter(function (l) { return /sent/i.test(l); }).length,
	      '  labels "Message sent"    ' + labels.filter(function (l) { return /message sent/i.test(l); }).length,
	      '  dialogs                  ' + q('[role="dialog"]')
	    ].join('\n');
	  })()
	)JS")));
	// The dialog and the main region, as shapes: what is in front of the
	// conversation, and whether the conversation is there at all.
	std::printf("dialog and main, as shapes:\n%s\n", qPrintable(probe(v, R"JS(
	  (function () {
	    var shape = function (t) {
	      return (t || '').replace(/\s+/g, ' ').trim().slice(0, 80)
	        .replace(/[A-Z]/g, 'A').replace(/[a-z]/g, 'a').replace(/[0-9]/g, '9')
	        .replace(/[^\x00-\x7f]/g, '*');
	    };
	    var out = [];
	    var ds = document.querySelectorAll('[role="dialog"]');
	    for (var i = 0; i < ds.length; ++i) {
	      var d = ds[i];
	      out.push('  dialog: label "' + shape(d.getAttribute('aria-label')) + '", ' +
	               d.querySelectorAll('input').length + ' inputs (' +
	               Array.prototype.map.call(d.querySelectorAll('input'), function (x) {
	                 return x.type + '/' + (x.inputMode || '-'); }).join(',') + '), ' +
	               d.querySelectorAll('[role="button"], button').length + ' buttons, ' +
	               'visible ' + (d.getBoundingClientRect().width > 0) +
	               ', text "' + shape(d.textContent).slice(0, 60) + '"');
	    }
	    var m = document.querySelector('[role="main"]');
	    out.push('  [role=main]: ' + (m ? m.getBoundingClientRect().width + 'px wide, ' +
	             m.querySelectorAll('*').length + ' elements, ' +
	             m.querySelectorAll('[role="row"]').length + ' rows, ' +
	             m.querySelectorAll('[role="gridcell"]').length + ' gridcells, ' +
	             m.querySelectorAll('[aria-label]').length + ' labelled, ' +
	             m.querySelectorAll('[dir="auto"]').length + ' dir=auto'
	             : 'none'));
	    out.push('  window ' + innerWidth + 'x' + innerHeight);
	    return out.join('\n');
	  })()
	)JS")));
	const QString labels = probe(v, R"JS(
	  (function () {
	    var out = [], seen = {};
	    var all = document.querySelectorAll('[aria-label]');
	    for (var i = 0; i < all.length && out.length < 6; ++i) {
	      var l = all[i].getAttribute('aria-label');
	      if (!/sent|message/i.test(l)) continue;
	      var key = l.replace(/[^:]*$/, '').slice(0, 40);
	      if (seen[key]) continue;
	      seen[key] = 1;
	      out.push(l);
	    }
	    return JSON.stringify(out);
	  })()
	)JS");
	std::printf("label shapes (content removed):\n");
	for (const QString &l : QString(labels).remove(QRegularExpression("^\\[|\\]$"))
	                          .split(QStringLiteral("\",\""), Qt::SkipEmptyParts))
		std::printf("  %s\n", qPrintable(shape(QString(l).remove(QLatin1Char('"')))));

	// --- What the capture made of it ---
	const QList<site_thread> threads = store.threads("messenger");
	int timed = 0, titled = 0, unread = 0;
	for (const site_thread &t : threads) {
		timed  += t.last.valid();
		titled += !t.title.isEmpty();
		unread += t.unread;
	}
	std::printf("\nconversations read: %d (%d with a name, %d with a time, %d unread)\n",
	            int(threads.size()), titled, timed, unread);

	// **One conversation, opened only because the holder said so** (2026-12-03),
	// and only one with nothing unread, so the other side sees no new Seen.
	// Messenger opened none by itself.
	// **What marks a conversation unread in the list**, read from the list
	// alone (2026-12-03): the shapes of each row's labels and how its name is
	// drawn, letters as a and digits as 9. HYDRA_SITE_LIST_ONLY=1 stops here,
	// having opened nothing.
	std::printf("list rows:\n%s\n", qPrintable(probe(v, R"JS(
	  (function () {
	    var shape = function (t) { return String(t || '').replace(/[A-Za-z]+/g, 'a').replace(/[0-9]+/g, '9').replace(/[^\x00-\x7f]/g, '*').slice(0, 50); };
	    var rows = document.querySelectorAll('a[href*="/t/"]');
	    var labels = {}, weights = {}, dots = 0;
	    for (var i = 0; i < rows.length; ++i) {
	      var a = rows[i];
	      var ls = a.querySelectorAll('[aria-label]');
	      var own = a.getAttribute('aria-label');
	      if (own) labels['own: ' + shape(own)] = (labels['own: ' + shape(own)] || 0) + 1;
	      for (var j = 0; j < ls.length; ++j) {
	        var k = shape(ls[j].getAttribute('aria-label'));
	        labels[k] = (labels[k] || 0) + 1;
	      }
	      var spans = a.querySelectorAll('span');
	      var w = {};
	      for (var j = 0; j < spans.length; ++j) {
	        var fw = getComputedStyle(spans[j]).fontWeight;
	        if ((spans[j].innerText || '').trim()) w[fw] = 1;
	      }
	      var key = Object.keys(w).sort().join('+');
	      weights[key] = (weights[key] || 0) + 1;
	    }
	    // Yes or no only: does a row carry "Mark as read", and is its
	    // text drawn heavier -- the same rows?
	    var mark = 0, heavy = 0, both = 0;
	    for (var i = 0; i < rows.length; ++i) {
	      var m = !!rows[i].querySelector('[aria-label="Mark as read"]');
	      var h = Array.prototype.some.call(rows[i].querySelectorAll('span'), function (s) {
	        return (s.innerText || '').trim() && parseInt(getComputedStyle(s).fontWeight, 10) >= 600; });
	      mark += m; heavy += h; both += m && h;
	    }
	    labels['(Mark as read: ' + mark + ', heavier: ' + heavy + ', both: ' + both + ')'] = 1;
	    // The three-word label: on the heavier rows? and is it one of these?
	    var three = 0, three_heavy = 0, phrases = {};
	    var guesses = ['unread message', 'new message', 'new messages', 'mark as unread', 'active now', 'unread messages'];
	    for (var i = 0; i < rows.length; ++i) {
	      var ls = rows[i].querySelectorAll('[aria-label]');
	      var h = Array.prototype.some.call(rows[i].querySelectorAll('span'), function (s) {
	        return (s.innerText || '').trim() && parseInt(getComputedStyle(s).fontWeight, 10) >= 600; });
	      for (var j = 0; j < ls.length; ++j) {
	        var l = ls[j].getAttribute('aria-label') || '';
	        if (!/^[A-Za-z]+ [A-Za-z]+ [A-Za-z]+$/.test(l)) continue;
	        ++three; three_heavy += h;
	        var low = l.toLowerCase();
	        phrases[guesses.indexOf(low) >= 0 ? low : 'none of the guesses'] = 1;
	      }
	    }
	    labels['(three-word labels: ' + three + ', on heavier rows: ' + three_heavy + ', ' + Object.keys(phrases).join('/') + ')'] = 1;
	    return '  ' + rows.length + ' rows\n  label shapes: ' + JSON.stringify(labels) +
	           '\n  text weights per row: ' + JSON.stringify(weights);
	  })()
	)JS")));
	std::printf("art in the list:\n%s\n", qPrintable(probe(v, k_art_probe)));
	{
		int pictured = 0, active = 0;
		for (const site_thread &t : store.threads("messenger")) {
			pictured += !t.picture.isEmpty();
			active += t.active;
		}
		spin(4000);
		std::printf("conversations read with a picture: %d, active: %d, of %d; "
		            "pictures the page fetched: %d, largest side %d\n", pictured, active,
		            int(store.threads("messenger").size()), page_pictures, page_largest);
		// **Can Hydra fetch them without the person's cookies?** Three, by
		// host only, and what came: a picture's size, or nothing.
		// As site_pictures asks: a manager with no cookie jar of the
		// person's, so nothing of the account goes with it.
		QNetworkAccessManager net;
		int n = 0;
		for (const site_thread &t : store.threads("messenger")) {
			if (t.picture.isEmpty() || n++ >= 3)
				continue;
			QNetworkReply *r = net.get(QNetworkRequest(QUrl(t.picture)));
			wait_for([&] { return r->isFinished(); }, 20000);
			const QImage i = QImage::fromData(r->readAll());
			std::printf("  picture on %s: HTTP %d, %s\n", qPrintable(QUrl(t.picture).host()),
			            r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(),
			            i.isNull() ? "no picture" : qPrintable(QString("%1x%2").arg(i.width()).arg(i.height())));
			delete r;
		}
	}
	// How a list picture on the site's own host can be fetched by the page:
	// each mode's outcome, never the picture or its address.
	{
		const QString start = probe(v, R"JS(
		  (function () {
		    var a = document.querySelector('a[href*="/t/"] img');
		    var url = a && (a.currentSrc || a.src);
		    if (!url) return 'no picture';
		    window.__hydra_pic_probe = {};
		    ['include', 'same-origin', 'omit'].forEach(function (mode) {
		      fetch(url, { credentials: mode }).then(function (r) {
		        var host = ''; try { host = new URL(r.url).host.replace(/^[a-z0-9\-]+\.(xx\.)?fbcdn/, '*.fbcdn'); } catch (e) {}
		        return r.blob().then(function (b) {
		          window.__hydra_pic_probe[mode] = r.status + ' ' + r.type + ' redirected ' + r.redirected + ' to ' + host + ' ' + b.type + ' ' + b.size;
		        });
		      }).catch(function (e) { window.__hydra_pic_probe[mode] = 'failed: ' + String(e && e.message).slice(0, 80); });
		    });
		    return 'asked';
		  })()
		)JS");
		spin(6000);
		std::printf("a list picture fetched by the page (%s):\n%s\n", qPrintable(start),
		            qPrintable(probe(v, "JSON.stringify(window.__hydra_pic_probe || {}, null, 1)")));
	}
	if (qgetenv("HYDRA_SITE_LIST_ONLY") == "1") {
		host.stop();
		return 0;
	}
	QString open = messenger_app::thread_of(host.page_url());
	// **Only where unread can be told from read.** The first run read the
	// marker as unset on all 31 conversations because it looked for a label
	// the page does not carry (it draws unread in a heavier weight), and so
	// "the newest with nothing unread" may have been unread. Opened now only
	// when some conversation reads as unread, which shows the marker works.
	if (unread == 0) {
		std::printf("\nno conversation reads as unread: not opening any, unread cannot be told apart\n");
		host.stop();
		return 0;
	}
	if (open.isEmpty()) {
		// HYDRA_SITE_PICK=n: the n-th conversation with nothing unread
		// (from 0), for one long enough to read back (2026-12-13).
		int skip = qEnvironmentVariableIntValue("HYDRA_SITE_PICK");
		for (const site_thread &t : threads)
			if (!t.unread && skip-- <= 0) {
				open = t.id;
				break;
			}
		if (!open.isEmpty()) {
			host.command("open", { { "thread", open } });
			wait_for([&] { return !store.lines("messenger", open).isEmpty(); }, 30000);
			spin(5000);
			std::printf("\nopened the newest conversation with nothing unread; now %s\n",
			            messenger_app::thread_of(host.page_url()) == open
			              ? "on its address" : "NOT on its address");
			host.command("scan");
			spin(2000);
			std::printf("its shape:\n%s\n", qPrintable(probe(v, R"JS(
			  (function () {
			    var q = function (s) { return document.querySelectorAll(s).length; };
			    var m = document.querySelector('[role="main"]');
			    return [
			      '  [role=log]            ' + q('[role="log"]'),
			      '  [data-message-id]     ' + q('[data-message-id]'),
			      '  [role=row] in main    ' + (m ? m.querySelectorAll('[role="row"]').length : -1),
			      '  [role=gridcell] main  ' + (m ? m.querySelectorAll('[role="gridcell"]').length : -1),
			      '  elements in main      ' + (m ? m.querySelectorAll('*').length : -1),
			      '  labels in main        ' + (m ? m.querySelectorAll('[aria-label]').length : -1),
			      '  dir=auto in main      ' + (m ? m.querySelectorAll('[dir="auto"]').length : -1),
			      '  h2/h3/h4 in main      ' + (m ? m.querySelectorAll('h2,h3,h4').length : -1),
			      '  [role=heading] main   ' + (m ? m.querySelectorAll('[role="heading"]').length : -1),
			      '  scrollers in main     ' + (m ? Array.prototype.filter.call(m.querySelectorAll('*'),
			          function (e) { return e.scrollHeight > e.clientHeight + 20; }).length : -1)
			    ].join('\n');
			  })()
			)JS")));
			const QString shapes = probe(v, R"JS(
			  (function () {
			    var m = document.querySelector('[role="main"]') || document;
			    var out = [], seen = {};
			    var all = m.querySelectorAll('[aria-label]');
			    for (var i = 0; i < all.length && out.length < 12; ++i) {
			      var l = all[i].getAttribute('aria-label').slice(0, 60);
			      var k = l.replace(/[A-Za-z]/g, 'a').replace(/[0-9]/g, '9').replace(/[^\x00-\x7f]/g, '*');
			      if (seen[k]) continue;
			      seen[k] = 1;
			      out.push(k);
			    }
			    return out.join('\n  ');
			  })()
			)JS");
			std::printf("label shapes in main (letters as a, digits as 9):\n  %s\n",
			            qPrintable(shapes));
			// **How a photo sits in a message** (2026-12-03): pictures under
			// the message elements, by the kind of address only -- an
			// encrypted chat's are decrypted by the page itself -- their
			// drawn sizes, and whether the diet left them unloaded.
			for (int back = 0; back < 3; ++back) {
				host.command("older");
				spin(4000);
			}
			spin(3000);
			{
				int with = 0, count = 0, largest = 0;
				for (const site_line &l : store.lines("messenger", open)) {
					const QList<QImage> p = messenger.photos(open, l.id);
					with += !p.isEmpty();
					for (const QImage &i : p) {
						count += !i.isNull();
						largest = qMax(largest, qMax(i.width(), i.height()));
					}
				}
				std::printf("photos copied out: %d, in %d messages, largest side %d px\n", count, with, largest);
			}
			std::printf("art in the conversation:\n%s\n", qPrintable(probe(v, k_art_probe)));
			std::printf("the second look:\n%s\n", qPrintable(probe(v, k_art_probe2)));
			std::printf("pictures in messages:\n%s\n", qPrintable(probe(v, R"JS(
			  (function () {
			    var kinds = {}, loaded = 0, big = 0, n = 0, alts = {};
			    var imgs = document.querySelectorAll('[data-message-id] img, [role="row"] img');
			    for (var i = 0; i < imgs.length; ++i) {
			      var src = imgs[i].currentSrc || imgs[i].src || '';
			      var kind = src.split(':')[0] + (src.indexOf('fbcdn') !== -1 ? ' fbcdn' : '');
			      kinds[kind] = (kinds[kind] || 0) + 1;
			      ++n;
			      if (imgs[i].naturalWidth > 0) ++loaded;
			      if (imgs[i].getBoundingClientRect().width >= 100) ++big;
			      // Every letter, any script, and every emoji masked: shapes only.
			      var alt = (imgs[i].getAttribute('alt') || '').replace(/\p{L}+/gu, 'a').replace(/[0-9]/g, '9')
			                  .replace(/[^\x00-\x7f]+/g, '*').slice(0, 20);
			      alts[alt] = (alts[alt] || 0) + 1;
			    }
			    return '  ' + n + ' pictures, ' + big + ' drawn 100 px or wider, ' + loaded + ' loaded\n  by address: ' +
			      JSON.stringify(kinds) + '\n  alt shapes: ' + JSON.stringify(alts);
			  })()
			)JS")));
		}
	}
	auto summarise = [&](const char *when) {
		const QList<site_line> lines = store.lines("messenger", open);
		int minute = 0, day = 0, rough = 0, none = 0, out = 0, named = 0;
		for (const site_line &l : lines) {
			switch (l.when.how) {
				case site_time::precision::minute: ++minute; break;
				case site_time::precision::day:    ++day; break;
				case site_time::precision::rough:  ++rough; break;
				default:                           ++none; break;
			}
			out   += l.outgoing;
			named += !l.sender.isEmpty();
		}
		std::printf("lines %s: %d (times: %d minute, %d day, %d rough, %d none; "
		            "%d outgoing; %d with a sender)\n", when, int(lines.size()),
		            minute, day, rough, none, out, named);
	};
	if (open.isEmpty()) {
		std::printf("no conversation open, so no lines\n");
	} else {
		summarise("in the open conversation");
		for (int i = 0; i < 3; ++i) {
			host.command("older");
			spin(6000);
		}
		summarise("after three scrolls back");
		// **How far back the page goes** (holder, 2026-12-13: "cannot scroll
		// back all the way"): asked for older lines forty times, each ask
		// given 3 or 8 seconds, the count and the page's scroll after each.
		std::printf("the log's tall elements:\n%s\n", qPrintable(probe(v, R"JS(
		  (function () {
		    var log = document.querySelector('[role="log"]');
		    if (!log) return 'no log';
		    var all = [log].concat(Array.prototype.slice.call(log.querySelectorAll('*'))), out = [];
		    for (var i = 0; i < all.length && out.length < 12; ++i) {
		      var e = all[i];
		      if (e.scrollHeight > e.clientHeight + 20)
		        out.push('  depth ' + (function(){var d=0;for(var u=e;u&&u!==log;u=u.parentElement)++d;return d;})() + ' ' + e.tagName +
		                 ' overflow-y ' + getComputedStyle(e).overflowY + ' top ' + Math.round(e.scrollTop) +
		                 ' height ' + e.scrollHeight + '/' + e.clientHeight);
		    }
		    // Upward too: the log itself may sit inside the scroller.
		    for (var u = log.parentElement, d = 1; u && d < 8; u = u.parentElement, ++d)
		      if (u.scrollHeight > u.clientHeight + 20)
		        out.push('  above ' + d + ' ' + u.tagName + ' overflow-y ' + getComputedStyle(u).overflowY +
		                 ' top ' + Math.round(u.scrollTop) + ' height ' + u.scrollHeight + '/' + u.clientHeight);
		    return out.join('\n');
		  })()
		)JS")));
		if (qgetenv("HYDRA_SITE_DEEP") == "1") {
			for (int i = 0; i < 8; ++i) {
				const int before = int(store.lines("messenger", open).size());
				host.command("older");
				spin(i % 2 ? 8000 : 3000);
				const QString where = probe(v, R"JS(
				  (function () {
				    var log = document.querySelector('[role="log"]');
				    var best = null;
				    if (log) { var all = log.querySelectorAll('*');
				      for (var i = 0; i < all.length; ++i) if (all[i].scrollHeight > all[i].clientHeight + 20) { best = all[i]; break; } }
				    return best ? 'top ' + Math.round(best.scrollTop) + ' of ' + best.scrollHeight + ', ' +
				      document.querySelectorAll('[data-message-id]').length + ' in the DOM, visible ' + document.visibilityState : 'no scroller';
				  })()
				)JS");
				if (i == 7)
					std::printf("  at the top:\n%s\n", qPrintable(probe(v, R"JS(
					  (function () {
					    var log = document.querySelector('[role="log"]'), s = null;
					    var all = log ? log.querySelectorAll('*') : [];
					    for (var i = 0; i < all.length; ++i) if (all[i].scrollHeight > all[i].clientHeight + 20) { s = all[i]; break; }
					    if (!s) return 'no scroller';
					    var top = s.getBoundingClientRect().top, out = [];
					    var shape = function (t) { return String(t).replace(/\p{L}+/gu, 'a').replace(/[0-9]+/g, '9').slice(0, 50); };
					    out.push('    busy marks: ' + log.querySelectorAll('[role="progressbar"], [aria-busy="true"]').length);
					    var pics = s.querySelectorAll('img, svg');
					    for (var i = 0; i < pics.length; ++i) {
					      var r = pics[i].getBoundingClientRect();
					      if (r.top - top < 500 && r.width >= 60) out.push('    big ' + pics[i].tagName + ' ' + Math.round(r.width) + ' at ' + Math.round(r.top - top));
					    }
					    var leaves = s.querySelectorAll('span, div, h1, h2, h3, h4');
					    for (var i = 0, n = 0; i < leaves.length && n < 8; ++i) {
					      if (leaves[i].children.length) continue;
					      var r = leaves[i].getBoundingClientRect(), t = (leaves[i].textContent || '').trim();
					      if (t && r.top - top < 500 && !leaves[i].closest('[data-message-id]')) { out.push('    text at ' + Math.round(r.top - top) + ': ' + shape(t)); ++n; }
					    }
					    return out.join('\n');
					  })()
					)JS")));
				std::printf("  ask %2d (%ds): %d -> %d lines; %s\n", i + 1, i % 2 ? 8 : 3, before,
				            int(store.lines("messenger", open).size()), qPrintable(where));
			}
		}
		{
			int reacted = 0, faced = 0, art = 0;
			for (const site_line &l : store.lines("messenger", open)) {
				reacted += l.extra.contains("reactions");
				faced += l.extra.contains("face");
				art += l.extra.contains("art");
			}
			const messenger_app::looks look = messenger.looks_of(open);
			std::printf("lines with reactions: %d, with the sender's picture: %d, with art: %d\n"
			            "the conversation's header presence: %s; theme colour %s; background %s\n",
			            reacted, faced, art,
			            look.presence.isEmpty() ? "none" : qPrintable(QString(look.presence).replace(QRegularExpression("\\d+"), "9")),
			            look.colour.isValid() ? qPrintable(look.colour.name()) : "none",
			            look.background.isEmpty() ? "none" : qPrintable(look.background.host()));
		}
	}
	std::printf("records the bridge dropped: see the counts above; app state %d\n",
	            int(host.current()));
	host.stop();
	return 0;
}
