#include "feed_app.h"
#include "json_count.h"

#include "message_store.h"
#include "site_typing.h"
#include "web_view_backend.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QSet>
#include <QTimeZone>
#include <QUrlQuery>

namespace {

// The hook, in the page's world: GraphQL answers as the page receives them,
// handed over as DOM events. It holds nothing and grants nothing; it is
// try_feed_live's hook, which read the real feed on 2026-12-03, less the
// query name the capture tool wanted.
const char k_hook[] = R"JS(
(function () {
  if (window.__hydraFeedHook) return;
  window.__hydraFeedHook = 1;
  var post = function (text) {
    try {
      document.dispatchEvent(new CustomEvent('hydra-feed', { detail: {
        text: String(text).slice(0, 8000000) } }));
    } catch (e) {}
  };
  var graphql = function (u) { return String(u || '').indexOf('/api/graphql') !== -1; };
  // A reaction or a comment the page sent, by the name it gave the request:
  // what says a like or a comment went (#site-app-feed-act). Its name and
  // whether the answer carried errors -- not the answer.
  var name_of = function (b) {
    try {
      var s = typeof b === 'string' ? b : (b instanceof URLSearchParams) ? b.toString()
            : (b instanceof FormData) ? new URLSearchParams(b).toString() : '';
      var m = /(?:^|&)fb_api_req_friendly_name=([^&]*)/.exec(s);
      return m ? decodeURIComponent(m[1]) : '';
    } catch (e) { return ''; }
  };
  var acted = function (name, text) {
    if (!/(React|CreateComment|CommentCreate)\w*Mutation/.test(name)) return;
    try {
      document.dispatchEvent(new CustomEvent('hydra-feed-acted', { detail: {
        name: String(name).slice(0, 120), ok: !/"errors"\s*:/.test(String(text).slice(0, 20000)) } }));
    } catch (e) {}
  };
  var X = XMLHttpRequest.prototype, open = X.open, send = X.send;
  X.open = function (m, u) { this.__hydra_u = u; return open.apply(this, arguments); };
  X.send = function (b) {
    var x = this;
    if (graphql(x.__hydra_u)) {
      var n = name_of(b);
      x.addEventListener('load', function () {
        try {
          acted(n, x.responseText);
          if (x.responseText.indexOf('"Story"') !== -1 || x.responseText.indexOf('"Comment"') !== -1)
            post(x.responseText);
        } catch (e) {}
      });
    }
    return send.apply(this, arguments);
  };
  var F = window.fetch;
  window.fetch = function (i, init) {
    var u = typeof i === 'string' ? i : (i && i.url) || '';
    var n = graphql(u) ? name_of(init && init.body) : '';
    var p = F.apply(this, arguments);
    if (graphql(u))
      p.then(function (r) {
        r.clone().text().then(function (t) {
          acted(n, t);
          if (t.indexOf('"Story"') !== -1 || t.indexOf('"Comment"') !== -1) post(t);
        });
      }).catch(function () {});
    return p;
  };
})();
)JS";

// The capture script, isolated: relays the hook's answers and the page's
// inline feed data to the bridge, and does the two things a person does --
// scroll, and go to another of the feed's own addresses -- when asked.
const char k_capture[] = R"JS(
(function () {
  if (window.__hydraSiteApp) return;
  var bridge = null, queue = [];
  var source = function () {
    var q = new URLSearchParams(location.search);
    var f = q.get('filter') || '';
    if (q.get('sk') === 'h_chr' && /^(favorites|friends|groups|pages|all)$/.test(f)) return f;
    return q.get('sk') === 'h_chr' ? 'all' : 'home';
  };
  var flush = function () {
    if (!bridge) return;
    while (queue.length) bridge.post(queue.shift());
  };
  var send = function (rec) {
    queue.push(JSON.stringify(rec));
    if (queue.length > 16) queue.shift();   // bounded while the bridge is away
    flush();
  };
  // **Whether this is the story's page, give or take a closing slash.**
  // Measured 2026-12-05: a video's address in the feed ends in one and its
  // page drops it on arrival, so an exact match never pressed, and four
  // live likes on videos got no answer at all; its comments missed the
  // same way.
  var here = function (at) {
    var u = new URL(at, location.href);
    var path = function (p) { return p.length > 1 ? p.replace(/\/+$/, '') : p; };
    return path(u.pathname) + u.search === path(location.pathname) + location.search;
  };
  // A story whose comments the window asked for, while its page is the one
  // open: its answers are tagged with it (#site-app-feed-comments).
  var comments_key = '__hydra_feed_comments';
  var reading = function () {
    try {
      var c = JSON.parse(sessionStorage.getItem(comments_key) || 'null');
      return c && here(c.at) ? c : null;
    } catch (e) { return null; }
  };
  document.addEventListener('hydra-feed', function (e) {
    var d = e && e.detail;
    if (!d || typeof d.text !== 'string') return;
    var c = reading();
    if (c) send({ kind: 'graphql', source: 'story', story: c.story, text: d.text });
    else send({ kind: 'graphql', source: source(), text: d.text });
  }, true);
  // The first screen comes with the HTML, not from a query.
  var read = [];
  var inline = function () {
    var s = document.querySelectorAll('script[type="application/json"]');
    for (var i = 0; i < s.length; ++i) {
      if (read.indexOf(s[i]) !== -1) continue;
      var t = s[i].textContent || '';
      // On a story's page the window asked about, its first comments come
      // with the HTML too (measured 2026-12-03: twenty in the page, no
      // query, nothing pressed), and are read the same way.
      var c = reading();
      if (c && t.indexOf('"Comment"') !== -1) {
        read.push(s[i]);
        send({ kind: 'graphql', source: 'story', story: c.story, text: t.slice(0, 8000000) });
        continue;
      }
      if (t.indexOf('"Story"') === -1 || t.indexOf('creation_time') === -1) continue;
      read.push(s[i]);
      send({ kind: 'graphql', source: source(), text: t.slice(0, 8000000) });
    }
  };
  document.addEventListener('DOMContentLoaded', inline);
  setTimeout(inline, 4000);
  // **Signed out, the feed's own address shows the sign-in form**: no
  // redirect to /login for owns() to see, so the window sat empty and said
  // nothing (2026-12-11, the walk). A password field on the page says so.
  // After the load has finished, which would otherwise read as "reading".
  var signed_out = function () {
    if (document.querySelector('input[type="password"]')) send({ kind: 'signed_out' });
  };
  setTimeout(signed_out, 1500);
  setTimeout(signed_out, 5000);

  // **A like or a comment, on the story's own page** (#site-app-feed-act),
  // and only when the browser asks -- which it does only with the setting
  // on. The ask survives the move to the story's page in sessionStorage;
  // what says it went is the page's own request for it, caught by the hook,
  // not the press. Then back to where the feed was.
  var pending_key = '__hydra_feed_act';
  var norm = function (t) { return window.__hydraTyping.norm(t); };
  var pending = function () {
    try { return JSON.parse(sessionStorage.getItem(pending_key) || 'null'); } catch (e) { return null; }
  };
  var finish = function (p, ok, why) {
    try { sessionStorage.removeItem(pending_key); } catch (e) {}
    send({ kind: 'acted', nonce: String(p.nonce || '').slice(0, 64), what: p.what, ok: ok, why: why || '' });
    if (p.from) setTimeout(function () { location.assign('/?filter=' + p.from + '&sk=h_chr'); }, 1500);
  };
  document.addEventListener('hydra-feed-acted', function (e) {
    var p = pending();
    var d = e && e.detail;
    if (!p || !p.pressed || !d) return;
    finish(p, !!d.ok, d.ok ? '' : 'the site said no');
  }, true);
  // **Where the story's own controls are.** Measured 2026-12-05 on a
  // Page's story: its page draws the post in a [role=dialog] over an empty
  // [role=main], and the one Like there is the dialog's -- the first live
  // like found none, looking in main alone. So the dialogs are looked in
  // too, and only what is drawn counts; more than one match is refused
  // rather than guessed between, since pressing the wrong one likes
  // something else. A comment's own Like is labelled the same (two drawn
  // in one post's dialog, measured that day), so what sits in a comment or
  // a reply is not the story's. And behind the dialog the page keeps
  // another post drawn in main, with its own Like and comment box, marked
  // aria-hidden (measured on five Pages' posts the same day): drawn before
  // the dialog's own Like is, it was the only one there for a moment, and
  // would have been pressed -- a like on a post nobody asked about. What
  // the page hides from a reader is not the story's either.
  var only_one = function (selector, wanted) {
    var scopes = [].slice.call(document.querySelectorAll('[role="dialog"], [role="main"]'));
    var found = [];
    for (var i = 0; i < scopes.length; ++i) {
      var els = scopes[i].querySelectorAll(selector);
      for (var j = 0; j < els.length; ++j) {
        var r = els[j].getBoundingClientRect();
        if (els[j].closest('[aria-label^="Comment by"], [aria-label^="Reply by"]')) continue;
        if (els[j].closest('[aria-hidden="true"]')) continue;
        if (r.width > 0 && r.height > 0 && (!wanted || wanted(els[j])) && found.indexOf(els[j]) === -1)
          found.push(els[j]);
      }
    }
    return found.length === 1 ? found[0] : found.length ? 'many' : null;
  };
  var press = function (p, tries) {
    if (p.what === 'like') {
      // A post's page labels its Like "React with Like to <who>'s post"
      // (measured 2026-12-05); a video's page, plain "Like". "React to
      // <who>'s post" beside it opens the picker and is never matched.
      // Once reacted to, the same button says "Remove <reaction> <who>'s
      // post" and the picker "Change <reaction> reaction" (measured after
      // a Like and after a Love, 2026-12-05): pressing it would take the
      // reaction away, so a story liked already is said to be, and one
      // with another reaction is left as it is and said so.
      var reacted = /^Remove (Like|Love|Care|Haha|Wow|Sad|Angry)\b/;
      var b = only_one('[role="button"][aria-label]', function (e) {
        var l = e.getAttribute('aria-label');
        return l === 'Like' || reacted.test(l) || /^React with Like to .+['\u2019]s post$/.test(l);
      });
      if (b === 'many') return finish(p, false, 'more than one Like on the page');
      if (!b) return tries > 0 ? setTimeout(function () { press(p, tries - 1); }, 1000) : finish(p, false, 'no Like button');
      var had = reacted.exec(b.getAttribute('aria-label'));
      if (had && had[1] !== 'Like') return finish(p, false, 'already reacted with ' + had[1] + ', left as it is');
      if (had || b.getAttribute('aria-pressed') === 'true')
        return finish(p, true, 'already liked');
      p.pressed = true;
      sessionStorage.setItem(pending_key, JSON.stringify(p));
      b.click();
    } else if (p.what === 'comment') {
      var box = only_one('[role="textbox"][contenteditable="true"]', function (e) {
        return /comment/i.test(e.getAttribute('aria-label') || '');
      });
      if (box === 'many') return finish(p, false, 'more than one comment box on the page');
      if (!box) return tries > 0 ? setTimeout(function () { press(p, tries - 1); }, 1000) : finish(p, false, 'no comment box');
      if (norm(box.textContent)) return finish(p, false, 'the box already holds text');
      // Typed the editor's own way (site_typing.h): Facebook's comment
      // box is a Lexical editor, like Messenger's, which put execCommand's
      // text back out on the first live reply (2026-12-04).
      window.__hydraTyping.type_into(box, p.text, function (took) {
        if (!took) return finish(p, false, 'the text did not take');
        p.pressed = true;
        sessionStorage.setItem(pending_key, JSON.stringify(p));
        var key = { key: 'Enter', code: 'Enter', keyCode: 13, which: 13, bubbles: true, cancelable: true };
        box.dispatchEvent(new KeyboardEvent('keydown', key));
        box.dispatchEvent(new KeyboardEvent('keyup', key));
      });
    }
    // No answer from the page in twenty seconds: said, not assumed.
    setTimeout(function () { var q = pending(); if (q && q.nonce === p.nonce) finish(q, false, 'no answer from the site'); }, 20000);
  };
  // Landing anywhere but the story's page is said, not waited out, and an
  // ask older than a minute is dropped unread.
  var resume = function () {
    var p = pending();
    if (!p || p.pressed) return;
    if (!(Date.now() - (p.since || 0) < 60000)) {
      try { sessionStorage.removeItem(pending_key); } catch (e) {}
      return;
    }
    if (!here(p.at)) return finish(p, false, "the story's page went elsewhere");
    press(p, 15);
  };
  document.addEventListener('DOMContentLoaded', function () { setTimeout(resume, 1500); });

  // **The one click the holder allowed for reading** (2026-12-03): what
  // shows a story's comments -- "N comments", "View more comments", "View
  // all comments" -- matched by its words, each pressed once; nothing else
  // on the page.
  var comment_words = /^(view (more|all|previous|\d+ (more|previous)) (comments?|replies)|\d[\d,.]*\s*(k\s*)?comments?)$/i;
  // **And the sort menu's "All comments"** (holder, 2026-12-04): a post's
  // page shows the comments it judges "Most relevant", and the rest only
  // once its sort menu is set to All comments. Measured that day: the menu
  // holds Most relevant, Newest and All comments as [role=menuitem], and
  // choosing the last asks CommentListComponentsRootQuery for them. Pressed
  // as a pointer presses, down, up and click, once per page; with no menu
  // item to choose the menu is closed again and the plain buttons tried.
  var sort_words = /^(most relevant|newest)$/i;
  var sorted = false;
  var pointer_press = function (el) {
    var r = el.getBoundingClientRect();
    var o = { bubbles: true, cancelable: true, view: window, button: 0,
              clientX: r.left + r.width / 2, clientY: r.top + r.height / 2 };
    el.dispatchEvent(new PointerEvent('pointerdown', o));
    el.dispatchEvent(new MouseEvent('mousedown', o));
    el.dispatchEvent(new PointerEvent('pointerup', o));
    el.dispatchEvent(new MouseEvent('mouseup', o));
    el.dispatchEvent(new MouseEvent('click', o));
  };
  // **With no button, the comments' own box is scrolled** (measured
  // 2026-12-04): a post's page holds its comments in a dialog that scrolls
  // by itself, and scrolling it to its end asks
  // CommentsListComponentsPaginationQuery for ten more, three times in a
  // row; the window's scroll reaches none of it. A scroll, not a press:
  // nothing on the page is chosen by it.
  var scroll_comments = function () {
    var cs = document.querySelectorAll('[aria-label^="Comment by"]');
    for (var n = cs.length - 1; n >= 0; --n)
      for (var e = cs[n].parentElement; e && e !== document.body; e = e.parentElement) {
        if (!/(auto|scroll)/.test(getComputedStyle(e).overflowY)) continue;
        if (e.scrollTop + e.clientHeight >= e.scrollHeight - 4) continue;
        e.scrollTop = e.scrollHeight;
        return true;
      }
    return false;
  };
  var show_comments;
  var sort_all = function (c) {
    if (sorted) return false;
    var els = document.querySelectorAll('[role="button"]');
    var button = null;
    for (var i = 0; i < els.length && !button; ++i)
      if (sort_words.test((els[i].innerText || '').trim())) button = els[i];
    if (!button) return false;
    sorted = true;
    pointer_press(button);
    var pick = function (tries) {
      var items = document.querySelectorAll('[role="menuitem"], [role="menuitemradio"]');
      for (var j = 0; j < items.length; ++j) {
        if (!/^all comments$/i.test((items[j].innerText || '').trim().split(/\n/)[0])) continue;
        pointer_press(items[j]);
        send({ kind: 'comments_asked', story: c.story, pressed: true });
        return;
      }
      if (tries > 0) return setTimeout(function () { pick(tries - 1); }, 500);
      document.dispatchEvent(new KeyboardEvent('keydown', { key: 'Escape', code: 'Escape', keyCode: 27, bubbles: true }));
      show_comments(c, 0);
    };
    setTimeout(function () { pick(8); }, 500);
    return true;
  };
  // **Replies, a few at a time** (measured 2026-12-04): each "View N
  // replies" pressed asks Depth1CommentsListPaginationQuery for them, and
  // each names its comment (comment_direct_parent), so the pane can put it
  // under that one. Pressed in the post's dialog when it has one, since the
  // page draws the post twice and both would ask.
  var reply_words = /^view (all )?\d[\d,.]*\s*(more )?repl(y|ies)$/i;
  var press_replies = function (n) {
    var scope = document;
    var dialogs = document.querySelectorAll('[role="dialog"]');
    for (var d = 0; d < dialogs.length; ++d)
      if (dialogs[d].querySelector('[aria-label^="Comment by"]')) scope = dialogs[d];
    var done = 0;
    var els = scope.querySelectorAll('[role="button"]');
    for (var i = 0; i < els.length && done < n; ++i) {
      if (els[i].__hydraPressed || !reply_words.test((els[i].innerText || '').trim())) continue;
      els[i].__hydraPressed = 1;
      pointer_press(els[i]);
      ++done;
    }
    return done;
  };
  var press_more = function () {
    var els = document.querySelectorAll('[role="button"], [role="link"], span');
    for (var i = 0; i < els.length; ++i) {
      var t = (els[i].innerText || '').trim();
      if (t.length > 40 || !comment_words.test(t)) continue;
      var b = els[i].closest('[role="button"], [role="link"]') || els[i];
      if (b.__hydraPressed) continue;
      b.__hydraPressed = 1;
      b.click();
      return true;
    }
    return false;
  };
  show_comments = function (c, tries) {
    if (sort_all(c)) return;
    var did = press_more() || scroll_comments();
    if (press_replies(3) > 0) did = true;
    if (did) {
      send({ kind: 'comments_asked', story: c.story, pressed: true });
      return;
    }
    if (tries > 0) return setTimeout(function () { show_comments(c, tries - 1); }, 1000);
    send({ kind: 'comments_asked', story: c.story, pressed: false });
  };
  document.addEventListener('DOMContentLoaded', function () {
    setTimeout(function () { var c = reading(); if (c) { inline(); show_comments(c, 10); } }, 1500);
    setTimeout(function () { if (reading()) inline(); }, 8000);
  });

  window.__hydraSiteApp = {
    command: function (call) {
      var a = (call && call.args) || {};
      switch (call && call.name) {
        case 'more':
          window.scrollBy(0, innerHeight * 2);
          return 'scrolled';
        case 'source': {
          var f = String(a.source || '');
          if (!/^(favorites|friends|groups|pages|all)$/.test(f)) return 'no source';
          try { sessionStorage.removeItem(comments_key); } catch (e) {}
          // Already there: said again, for a window that has just opened.
          if (f === source()) { send({ kind: 'source', source: f }); return 'here'; }
          location.assign('/?filter=' + f + '&sk=h_chr');
          return 'navigated';
        }
        case 'scan':
          inline();
          return 'scanned';
        case 'comments': {
          var cu;
          try { cu = new URL(String(a.url || ''), location.href); } catch (e) { return 'not an address'; }
          if (cu.origin !== location.origin) {
            send({ kind: 'comments_asked', story: String(a.story || ''), pressed: false });
            return 'not a story on this site';
          }
          var c = { story: String(a.story || '').slice(0, 300), at: cu.pathname + cu.search,
                    from: source() === 'home' ? '' : source() };
          sessionStorage.setItem(comments_key, JSON.stringify(c));
          if (here(c.at)) {
            inline();
            show_comments(c, 3);
            return 'pressing';
          }
          location.assign(c.at);
          return 'going';
        }
        case 'act': {
          var what = String(a.what || '');
          var no = function (why) {
            send({ kind: 'acted', nonce: String(a.nonce || '').slice(0, 64), what: what, ok: false, why: why });
            return why;
          };
          var u;
          try { u = new URL(String(a.url || ''), location.href); } catch (e) { return no('not an address'); }
          // Only this site's own story pages: the ask names a page to go to.
          if (u.origin !== location.origin) return no('not a story on this site');
          if (what !== 'like' && what !== 'comment') return no('not something it does');
          if (what === 'comment' && !norm(a.text)) return no('nothing to say');
          var p = { what: what, text: String(a.text || '').slice(0, 8000), nonce: String(a.nonce || ''),
                    at: u.pathname + u.search, from: source() === 'home' ? '' : source(), since: Date.now() };
          sessionStorage.setItem(pending_key, JSON.stringify(p));
          if (here(p.at)) { press(p, 15); return 'pressing'; }
          location.assign(p.at);
          return 'going';
        }
      }
      return 'unknown';
    }
  };
  var start = function () {
    if (!window.hydraChannel) return setTimeout(start, 50);
    window.hydraChannel(function (objs) {
      bridge = objs.hydraSiteApp;
      send({ kind: 'source', source: source() });
    });
  };
  start();
})();
)JS";

QJsonValue at(const QJsonValue &from, const char *path) {
	QJsonValue v = from;
	for (const QByteArray &k : QByteArray(path).split('.')) {
		if (v.isArray())
			v = v.toArray().at(0);   // Undefined when empty
		if (!v.isObject())
			return QJsonValue();
		v = v.toObject().value(QLatin1String(k));
	}
	return v;
}

QString text_at(const QJsonValue &node, std::initializer_list<const char *> paths) {
	for (const char *p : paths) {
		const QJsonValue v = at(node, p);
		if (v.isString() && !v.toString().isEmpty())
			return v.toString();
	}
	return QString();
}

bool sponsored(const QJsonValue &v, int depth = 0) {
	if (depth > 64)
		return false;
	if (v.isObject()) {
		const QJsonObject o = v.toObject();
		for (auto it = o.begin(); it != o.end(); ++it) {
			if (it.key() == QLatin1String("sponsored_data") && !it.value().isNull() &&
			    !it.value().isUndefined())
				return true;
			if (sponsored(it.value(), depth + 1))
				return true;
		}
	} else if (v.isArray()) {
		for (const QJsonValue &x : v.toArray())
			if (sponsored(x, depth + 1))
				return true;
	}
	return false;
}

// A link the page wraps in its click tracker comes out unwrapped, and only
// a web address is a link at all.
QString web_link(const QString &raw) {
	QUrl u(raw);
	if (u.host().startsWith(QLatin1String("l.facebook.com")) || u.path() == QLatin1String("/l.php")) {
		const QString inner = QUrlQuery(u).queryItemValue(QStringLiteral("u"), QUrl::FullyDecoded);
		if (!inner.isEmpty())
			u = QUrl(inner);
	}
	if (u.scheme() != QLatin1String("https") && u.scheme() != QLatin1String("http"))
		return QString();
	return u.toString().left(2000);
}

// A picture's address: web only, as a link is.
QString image_link(const QString &raw) {
	const QUrl u(raw);
	if (u.scheme() != QLatin1String("https") && u.scheme() != QLatin1String("http"))
		return QString();
	return u.toString().left(2000);
}

int count_at(const QJsonValue &from, const char *path) {
	const QJsonValue v = at(from, path);
	return v.isDouble() ? qMax(0, v.toInt()) : -1;
}

void add_picture(feed_story &s, const QJsonValue &thumb, const QJsonValue &big) {
	if (s.pictures.size() >= feed_app::k_pictures_max)
		return;
	feed_story::picture p;
	p.thumb  = image_link(text_at(thumb, { "uri" }));
	p.big    = image_link(text_at(big, { "uri" }));
	p.width  = at(big.isObject() ? big : thumb, "width").toInt();
	p.height = at(big.isObject() ? big : thumb, "height").toInt();
	if (p.width <= 0 || p.height <= 0) {
		p.width  = at(thumb, "width").toInt();
		p.height = at(thumb, "height").toInt();
	}
	if (p.thumb.isEmpty())
		p.thumb = p.big;
	if (p.big.isEmpty())
		p.big = p.thumb;
	if (!p.thumb.isEmpty())
		s.pictures << p;
}

// A video: a still to show, the file to play -- the best of the qualities
// the page was given, HD before SD -- and its own page.
void read_video(feed_story &s, const QJsonValue &media, const QJsonValue &att) {
	if (!s.video_thumb.isEmpty() || !s.video_play.isEmpty())
		return;
	s.video_thumb = image_link(text_at(media, { "preferred_thumbnail.image.uri",
	                                            "thumbnailImage.uri", "image.uri" }));
	const QJsonArray files = at(media, "videoDeliveryResponseFragment.videoDeliveryResponseResult."
	                                   "progressive_urls").toArray();
	for (const QJsonValue &f : files) {
		const QString url = image_link(text_at(f, { "progressive_url" }));
		if (url.isEmpty())
			continue;
		if (s.video_play.isEmpty() || text_at(f, { "metadata.quality" }) == QLatin1String("HD"))
			s.video_play = url;
	}
	s.video_page = web_link(text_at(media, { "url" }));
	if (s.video_page.isEmpty())
		s.video_page = web_link(text_at(att, { "url" }));
}

feed_story story_of(const QJsonValue &node) {
	feed_story s;
	s.id = node.toObject().value(QLatin1String("post_id")).toString();
	if (s.id.isEmpty())
		s.id = node.toObject().value(QLatin1String("id")).toString();
	s.author = text_at(node, { "actors.name",
		                         "comet_sections.context_layout.story.actors.name" });
	s.author_url = text_at(node, { "actors.url",
		                             "comet_sections.context_layout.story.actors.url" });
	if (!s.author_url.startsWith(QLatin1String("https://")))
		s.author_url.clear();
	s.text = text_at(node, { "comet_sections.content.story.message.text",
		                       "comet_sections.content.story.comet_sections.message.story.message.text",
		                       "message.text" });
	const QJsonValue shared = node.toObject().value(QLatin1String("attached_story"));
	if (shared.isObject()) {
		const QString who = text_at(shared, { "actors.name" });
		const QString what = text_at(shared, {
			"message.text", "comet_sections.content.story.message.text",
			"comet_sections.content.story.comet_sections.message.story.message.text" });
		if (!who.isEmpty() || !what.isEmpty())
			s.shared = who.isEmpty() ? what : what.isEmpty() ? who : who + QStringLiteral(": ") + what;
	}
	s.link = web_link(node.toObject().value(QLatin1String("permalink_url")).toString());
	s.created = json_count(node.toObject().value(QLatin1String("creation_time")));
	if (s.created <= 0)
		s.created = json_count(at(node, "comet_sections.context_layout.story.comet_sections.metadata."
		                                "story.creation_time"));
	for (const QJsonValue &a : node.toObject().value(QLatin1String("attachments")).toArray()) {
		const QJsonValue att = at(a, "styles.attachment");
		const QJsonArray subs = at(att, "all_subattachments.nodes").toArray();
		// The media sits on the attachment's style, or on the attachment
		// itself -- both measured, for videos most of all.
		QJsonValue media = at(att, "media");
		if (!media.isObject())
			media = at(a, "media");
		const QString type = text_at(media, { "__typename" });
		if (!subs.isEmpty()) {
			for (const QJsonValue &n : subs) {
				const bool video = at(n, "media.__typename").toString() == QLatin1String("Video");
				(video ? s.videos : s.photos)++;
				add_picture(s, at(n, "media.image"), at(n, "media.viewer_image"));
			}
		} else if (type == QLatin1String("Video")) {
			++s.videos;
			read_video(s, media, att);
		} else if (type == QLatin1String("Photo")) {
			++s.photos;
			add_picture(s, at(media, "photo_image"), at(media, "viewer_image"));
		}
		// A link: where it goes, what it is called, whose it is, its picture.
		const QJsonValue lr = at(att, "story_attachment_link_renderer.attachment");
		const QString web = web_link(at(lr, "web_link.url").toString());
		// The attachment's own address is the photo's or video's page on
		// Facebook when it is the story's media (the holder, 2026-12-14:
		// "many bugs with the posts that have images" -- every photo post
		// drew an empty link box over its picture): a link only otherwise.
		const bool own_media = !subs.isEmpty() || type == QLatin1String("Photo") ||
		                       type == QLatin1String("Video");
		const QString address = web_link(at(att, "url").toString());
		const QString host = QUrl(address).host().toLower();
		const bool on_facebook = host == QLatin1String("facebook.com") ||
		                         host.endsWith(QLatin1String(".facebook.com"));
		if (s.outside.isEmpty())
			s.outside = !web.isEmpty() ? web : own_media && on_facebook ? QString() : address;
		if (!web.isEmpty() && s.link_title.isEmpty()) {
			s.link_title  = text_at(att, { "title_with_entities.text" }).left(300);
			s.link_domain = text_at(a, { "source.text" }).left(100);
			s.link_image  = image_link(text_at(media, { "large_share_image.uri",
			                                            "flexible_height_share_image.uri" }));
		}
		for (const QJsonValue &info : at(att, "style_infos").toArray()) {
			if (text_at(info, { "__typename" }) == QLatin1String("FBShortsShareAttachmentStyleInfo"))
				s.kind = QStringLiteral("reel");
		}
		if (text_at(att, { "target.__typename" }) == QLatin1String("Event"))
			s.kind = QStringLiteral("event");
	}
	// Where it was posted: a group's or a page's name over the author's.
	const QJsonValue to = at(node, "comet_sections.context_layout.story.comet_sections.title.story.to");
	s.to      = text_at(to, { "name" }).left(300);
	s.to_kind = text_at(to, { "__typename" }).left(40);
	// The counts the page prints under a story.
	const QJsonValue fb = at(node, "comet_sections.feedback.story.story_ufi_container.story."
	                               "feedback_context.feedback_target_with_context");
	const QJsonValue counts = at(fb, "comet_ufi_summary_and_actions_renderer.feedback."
	                                 "adaptive_ufi_action_renderers.feedback");
	s.reactions = count_at(counts, "reaction_count.count");
	s.shares    = count_at(counts, "share_count.count");
	s.comments  = count_at(fb, "comment_rendering_instance.comments.total_count");
	const QJsonValue top = at(node, "comet_sections.feedback.story.story_ufi_container.story."
	                                "feedback_context.interesting_top_level_comments.comment");
	const QString said = text_at(top, { "body.text" });
	if (!said.isEmpty())
		s.top_comment = (text_at(top, { "author.name" }) + QStringLiteral(": ") + said).left(600);
	s.sponsored = sponsored(node);
	return s;
}

void comment_edges(const QJsonValue &v, QList<feed_comment> &out, int depth = 0) {
	if (depth > 96 || out.size() >= 1000)
		return;
	if (v.isObject()) {
		const QJsonObject o = v.toObject();
		const QJsonValue node = o.value(QLatin1String("node"));
		if (node.isObject() &&
		    node.toObject().value(QLatin1String("__typename")).toString() == QLatin1String("Comment")) {
			feed_comment c;
			c.id = text_at(node, { "id" }).left(300);
			c.author = text_at(node, { "author.name" }).left(300);
			c.text = text_at(node, { "body.text" }).left(message_store::k_text_max);
			c.created = json_count(at(node, "created_time"));
			c.depth = qBound(0, at(node, "depth").toInt(), 8);
			c.replies = qMax(0, at(node, "feedback.replies_fields.total_count").toInt());
			c.parent = text_at(node, { "comment_direct_parent.id" }).left(300);
			if (!c.id.isEmpty() && c.created > 0)
				out << c;
			// A reply may sit inside its comment's own answer.
			comment_edges(node, out, depth + 1);
			return;
		}
		for (auto it = o.begin(); it != o.end(); ++it)
			comment_edges(it.value(), out, depth + 1);
	} else if (v.isArray()) {
		for (const QJsonValue &x : v.toArray())
			comment_edges(x, out, depth + 1);
	}
}

void edges(const QJsonValue &v, QList<feed_story> &out, int depth = 0) {
	if (depth > 96 || out.size() >= 500)
		return;
	if (v.isObject()) {
		const QJsonObject o = v.toObject();
		const QJsonValue node = o.value(QLatin1String("node"));
		if (o.contains(QLatin1String("cursor")) && node.isObject() &&
		    node.toObject().value(QLatin1String("__typename")).toString() == QLatin1String("Story")) {
			out << story_of(node);
			return;
		}
		for (auto it = o.begin(); it != o.end(); ++it)
			edges(it.value(), out, depth + 1);
	} else if (v.isArray()) {
		for (const QJsonValue &x : v.toArray())
			edges(x, out, depth + 1);
	}
}

}  // namespace

feed_app::feed_app(message_store *store, const QUrl &base, QObject *parent)
  : site_app(store, parent), m_base(base) {}

QStringList feed_app::sources() {
	// Groups and Pages measured read-only 2026-12-03 (#site-app-feed-live):
	// both newest first, Groups with no ads, Pages with its ads marked as
	// the others' are.
	return { QStringLiteral("favorites"), QStringLiteral("friends"), QStringLiteral("groups"),
	         QStringLiteral("pages"), QStringLiteral("all") };
}

QString feed_app::source_title(const QString &source) {
	if (source == QLatin1String("favorites"))
		return QStringLiteral("Favorites");
	if (source == QLatin1String("friends"))
		return QStringLiteral("Friends");
	if (source == QLatin1String("groups"))
		return QStringLiteral("Groups");
	if (source == QLatin1String("pages"))
		return QStringLiteral("Pages");
	if (source == QLatin1String("all"))
		return QStringLiteral("Everything");
	return source;
}

QUrl feed_app::source_url(const QString &source) const {
	return m_base.resolved(QUrl(QStringLiteral("/?filter=%1&sk=h_chr").arg(source)));
}

bool feed_app::owns(const QUrl &url) const {
	const QString host = url.host().toLower(), base = m_base.host().toLower();
	QString domain = base;
	if (domain.startsWith(QLatin1String("www.")))
		domain = domain.mid(4);
	if (host != base && host != domain && !host.endsWith(QLatin1Char('.') + domain))
		return false;
	const QString path = url.path();
	return !path.startsWith(QLatin1String("/login")) &&
	       !path.startsWith(QLatin1String("/checkpoint"));
}

QString feed_app::capture_source() const {
	return QString::fromUtf8(k_site_typing) + QString::fromUtf8(k_capture);
}
QString feed_app::page_hook_source() const { return QString::fromUtf8(k_hook); }

int feed_app::diet() const {
	// The stories are read from data; photos, video and fonts are what the
	// page fetches most and what nobody here looks at. A photo is said, and
	// Open in a Tab shows it.
	return web_view_backend::diet_images | web_view_backend::diet_fonts |
	       web_view_backend::diet_media;
}

QList<feed_story> feed_app::stories_in(const QString &raw) {
	QList<feed_story> out;
	QString text = raw;
	if (text.startsWith(QLatin1String("for (;;);")))
		text = text.mid(9);
	// Streamed answers are one JSON document per line; inline data is one.
	const QStringList docs = text.contains(QLatin1Char('\n'))
	                           ? text.split(QLatin1Char('\n'), Qt::SkipEmptyParts)
	                           : QStringList{ text };
	for (const QString &d : docs) {
		QJsonParseError err;
		const QJsonDocument doc = QJsonDocument::fromJson(d.toUtf8(), &err);
		if (err.error != QJsonParseError::NoError)
			continue;
		edges(doc.isObject() ? QJsonValue(doc.object()) : QJsonValue(doc.array()), out);
	}
	return out;
}

QList<site_line> feed_app::threaded(const QList<site_line> &lines) {
	QSet<QString> ids;
	for (const site_line &l : lines)
		ids.insert(l.id);
	QHash<QString, QList<int>> replies;
	QList<int> roots;
	for (int i = 0; i < lines.size(); ++i) {
		const QString p = lines.at(i).extra.value(QLatin1String("parent")).toString();
		if (!p.isEmpty() && p != lines.at(i).id && ids.contains(p))
			replies[p] << i;
		else
			roots << i;
	}
	QList<site_line> out;
	QList<bool> placed(lines.size(), false);
	// Depth-first, without recursion: a stack of what is still to place.
	for (int r : roots) {
		QList<int> stack{ r };
		while (!stack.isEmpty()) {
			const int i = stack.takeLast();
			if (placed.at(i))
				continue;
			placed[i] = true;
			out << lines.at(i);
			const QList<int> kids = replies.value(lines.at(i).id);
			for (int k = kids.size() - 1; k >= 0; --k)
				stack << kids.at(k);
		}
	}
	// A ring of replies naming each other has no root: kept, in order.
	for (int i = 0; i < lines.size(); ++i)
		if (!placed.at(i))
			out << lines.at(i);
	return out;
}

QList<feed_comment> feed_app::comments_in(const QString &raw) {
	QList<feed_comment> out;
	QString text = raw;
	if (text.startsWith(QLatin1String("for (;;);")))
		text = text.mid(9);
	const QStringList docs = text.contains(QLatin1Char('\n'))
	                           ? text.split(QLatin1Char('\n'), Qt::SkipEmptyParts)
	                           : QStringList{ text };
	for (const QString &d : docs) {
		QJsonParseError err;
		const QJsonDocument doc = QJsonDocument::fromJson(d.toUtf8(), &err);
		if (err.error == QJsonParseError::NoError)
			comment_edges(doc.isObject() ? QJsonValue(doc.object()) : QJsonValue(doc.array()), out);
	}
	return out;
}

// **The words only**, since the rest went to `extra` (2026-12-03): a store
// from before keeps its "[a photo]" and its address in the text, and is
// drawn as it was.
QString feed_app::line_text(const feed_story &s) {
	QStringList parts;
	if (!s.text.isEmpty())
		parts << s.text;
	if (!s.shared.isEmpty())
		parts << QStringLiteral("Shared — ") + s.shared;
	return parts.join(QStringLiteral("\n"));
}

QJsonObject feed_app::extra_of(const feed_story &s) {
	QJsonObject o;
	auto put = [&o](const char *key, const QString &v) {
		if (!v.isEmpty())
			o.insert(QLatin1String(key), v);
	};
	put("to", s.to);
	put("from_url", s.author_url);
	put("to_kind", s.to_kind);
	put("kind", s.kind);
	put("top", s.top_comment);
	if (s.photos > 0)
		o.insert(QLatin1String("photos"), s.photos);
	if (s.videos > 0)
		o.insert(QLatin1String("videos"), s.videos);
	QJsonArray pics;
	for (const feed_story::picture &p : s.pictures)
		pics.append(QJsonObject{ { QStringLiteral("t"), p.thumb }, { QStringLiteral("b"), p.big },
		                         { QStringLiteral("w"), p.width }, { QStringLiteral("h"), p.height } });
	if (!pics.isEmpty())
		o.insert(QLatin1String("pics"), pics);
	QJsonObject video;
	if (!s.video_thumb.isEmpty())
		video.insert(QLatin1String("thumb"), s.video_thumb);
	if (!s.video_play.isEmpty())
		video.insert(QLatin1String("play"), s.video_play);
	if (!s.video_page.isEmpty())
		video.insert(QLatin1String("page"), s.video_page);
	if (!video.isEmpty())
		o.insert(QLatin1String("video"), video);
	if (!s.outside.isEmpty()) {
		QJsonObject link{ { QStringLiteral("url"), s.outside } };
		if (!s.link_title.isEmpty())
			link.insert(QLatin1String("title"), s.link_title);
		if (!s.link_domain.isEmpty())
			link.insert(QLatin1String("domain"), s.link_domain);
		if (!s.link_image.isEmpty())
			link.insert(QLatin1String("image"), s.link_image);
		o.insert(QLatin1String("link"), link);
	}
	if (s.reactions >= 0)
		o.insert(QLatin1String("reactions"), s.reactions);
	if (s.comments >= 0)
		o.insert(QLatin1String("comments"), s.comments);
	if (s.shares >= 0)
		o.insert(QLatin1String("shares"), s.shares);
	return o;
}

void feed_app::take(const QJsonObject &record, const QDateTime &read_at) {
	const QString kind = record.value(QLatin1String("kind")).toString();
	const QString source = record.value(QLatin1String("source")).toString();
	if (kind == QLatin1String("source")) {
		if (sources().contains(source))
			emit source_changed(source);
		return;
	}
	if (kind == QLatin1String("acted")) {
		emit acted(record.value(QLatin1String("nonce")).toString().left(64),
		           record.value(QLatin1String("what")).toString().left(20),
		           record.value(QLatin1String("ok")).toBool(),
		           record.value(QLatin1String("why")).toString().left(100));
		return;
	}
	if (kind == QLatin1String("comments_asked")) {
		emit comments_asked(record.value(QLatin1String("story")).toString().left(300),
		                    record.value(QLatin1String("pressed")).toBool());
		return;
	}
	// **A story's comments**, from its own page while the window asked for
	// them: kept as a conversation of their own, oldest first.
	const QString story = record.value(QLatin1String("story")).toString().left(300);
	if (kind == QLatin1String("graphql") && !story.isEmpty()) {
		QList<site_line> said;
		for (const feed_comment &c : comments_in(record.value(QLatin1String("text")).toString())) {
			site_line l;
			l.id = c.id;
			l.sender = c.author;
			l.text = c.text;
			l.when.when = QDateTime::fromSecsSinceEpoch(c.created, read_at.timeZone());
			l.when.how = site_time::precision::minute;
			l.first_seen = read_at;
			if (c.depth > 0 || c.replies > 0)
				l.extra = QJsonObject{ { QStringLiteral("depth"), c.depth }, { QStringLiteral("replies"), c.replies } };
			if (!c.parent.isEmpty() && c.parent != c.id)
				l.extra.insert(QLatin1String("parent"), c.parent);
			said << l;
		}
		if (!said.isEmpty()) {
			store()->take_lines(id(), comments_of(story), said);
			store()->keep_newest(id(), comments_of(story), k_comments_keep);
		}
		return;
	}
	// Home is ranked and carries ads in among the rest; it is never kept.
	if (kind != QLatin1String("graphql") || !sources().contains(source))
		return;
	QList<site_line> lines;
	for (const feed_story &s : stories_in(record.value(QLatin1String("text")).toString())) {
		if (s.sponsored) {
			++m_ads;
			continue;
		}
		// No time is the ads' second mark (feed_app.h), and a story nobody
		// can place in a newest-first list has no place in it anyway.
		if (s.id.isEmpty() || s.created <= 0)
			continue;
		site_line l;
		l.id     = s.id;
		l.sender = s.author;
		l.text   = line_text(s);
		l.extra  = extra_of(s);
		l.link   = s.link;
		l.when.when = QDateTime::fromSecsSinceEpoch(s.created, read_at.timeZone());
		l.when.how  = site_time::precision::minute;
		l.first_seen = read_at;
		lines << l;
	}
	if (lines.isEmpty())
		return;
	// Oldest first, as a conversation's lines are kept.
	std::sort(lines.begin(), lines.end(), [](const site_line &a, const site_line &b) {
		return a.when.when < b.when.when;
	});
	store()->take_lines(id(), source, lines);
	store()->keep_newest(id(), source, k_keep);
}
