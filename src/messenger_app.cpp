#include "messenger_app.h"
#include "data_dirs.h"

#include "messenger_cards.h"

#include "message_store.h"
#include "site_typing.h"
#include "web_view_backend.h"

#include <QDir>
#include <QFile>
#include <QImage>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTimeZone>

namespace {

// The capture script. Isolated world: it sees the DOM and not the page's
// scripts, so the page cannot wrap or watch it. It reads and posts; the only
// things it ever does to the page are what a person does -- follow a
// conversation's link, scroll, and, when sending is turned on, write in the
// open conversation -- and only when the browser asks.
const char k_capture[] = R"JS(
(function () {
  if (window.__hydraSiteApp) return;
  var bridge = null, queue = [], last = {}, timer = 0;

  var send = function (rec) {
    var s = JSON.stringify(rec);
    var key = rec.kind + ':' + (rec.thread || '');
    if (last[key] === s) return;          // unchanged: say nothing
    last[key] = s;
    queue.push(s);
    if (queue.length > 32) queue.shift(); // bounded while the bridge is away
    flush();
  };
  var flush = function () {
    if (!bridge) return;
    while (queue.length) bridge.post(queue.shift());
  };

  var thread_of = function (href) {
    var m = /\/(?:messages\/)?t\/([^\/?#]+)/.exec(href || '');
    return m ? decodeURIComponent(m[1]) : '';
  };
  // Text with emoji put back: they are images whose alt is the character.
  // **What the page writes around an outgoing message** (measured
  // 2026-12-04): one that did not go carries "You sent" before it and
  // "Couldn't send" after it, each an element of its own. Taken out of the
  // text, and the second said as the line's failure; matched only as whole
  // elements, so a message that says those words keeps them. And the
  // receipt under the last one sent, "Sent 4h ago" (kept lines, 2026-12-14),
  // only with its age, so a message that says "Sent" keeps it.
  var status_words = /^(you sent|couldn['\u2019]t send|(sent|seen|delivered) (\d+\s?[a-z]{1,7} ago|just now))$/i;
  // "Edited", the page's mark on a changed message, an element of its own
  // (finding 7, 2026-12-14): out of the words, said as the line's own.
  var edited_word = /^edited$/i;
  var edited_of = function (el) {
    var leaves = el.querySelectorAll('div, span');
    for (var i = 0; i < leaves.length; ++i)
      if (!leaves[i].children.length && edited_word.test((leaves[i].textContent || '').trim()))
        return true;
    return false;
  };
  var failed_of = function (el) {
    var leaves = el.querySelectorAll('div, span');
    for (var i = 0; i < leaves.length; ++i)
      if (!leaves[i].children.length && /^couldn['\u2019]t send$/i.test((leaves[i].textContent || '').trim()))
        return true;
    return false;
  };
  // **A reaction is drawn inside the message element** (measured 2026-12-12:
  // "1 reaction with <emoji>; see who reacted to this.", an image of the
  // emoji in it), so its emoji ran into the message's words. Taken out of
  // the text and said as the line's reactions.
  var reaction_label = /^(\d+) reactions? with (.+?);/i;
  var reactions_of = function (el) {
    var out = [];
    var found = el.querySelectorAll('[aria-label]');
    for (var i = 0; i < found.length && out.length < 8; ++i) {
      var m = reaction_label.exec(found[i].getAttribute('aria-label') || '');
      if (m) out.push({ e: m[2].slice(0, 16), n: Math.min(parseInt(m[1], 10) || 1, 9999) });
    }
    return out;
  };
  // A sender's small picture beside their message, its alt their name. Its
  // width is the one the page asked for where it says, since an image the
  // diet kept from loading may be drawn as its alt text instead.
  var face_width = function (img) {
    return parseInt(img.getAttribute('width'), 10) || img.getBoundingClientRect().width;
  };
  // **A message's links, as the page holds them** (holder, 2026-12-15:
  // "facebook messages don't fetch ... videos" -- a shared reel or video is
  // a card with a picture and a title, and the link to the video itself
  // was not kept, so there was nothing to watch). Facebook's redirect,
  // l.facebook.com/l.php?u=, is unwrapped; at most eight.
  var links_of = function (el) {
    var out = [], seen = {};
    var found = el.querySelectorAll('a[href]');
    for (var i = 0; i < found.length && out.length < 8; ++i) {
      var href = found[i].href || '';
      try {
        var u = new URL(href);
        if (/^l\.(facebook|messenger)\.com$/.test(u.hostname) && u.searchParams.get('u'))
          u = new URL(u.searchParams.get('u'));
        if (!/^https?:$/.test(u.protocol)) continue;
        // A person's name links to their profile: not something they sent.
        if (/(^|\.)(facebook|messenger)\.com$/.test(u.hostname) &&
            !/^\/(watch|reel|share|[^\/]+\/videos|video\.php|story\.php|[^\/]+\/posts|photo)/.test(u.pathname))
          continue;
        href = u.href.slice(0, 2000);
      } catch (e) { continue; }
      if (seen[href]) continue;
      seen[href] = 1;
      out.push(href);
    }
    return out;
  };
  var face_of = function (el) {
    var pics = el.querySelectorAll('img');
    for (var i = 0; i < pics.length; ++i) {
      var fw = face_width(pics[i]);
      var alt = pics[i].getAttribute('alt') || '';
      var src = pics[i].currentSrc || pics[i].src || '';
      if (fw >= 20 && fw <= 40 && alt && /\p{L}/u.test(alt) && /^https?:/.test(src)) {
        want_picture(src);
        return { src: src.slice(0, 2000), name: alt.slice(0, 300) };
      }
    }
    return null;
  };
  // **Walked, not textContent** (2026-12-14): textContent runs the page's
  // parts together and the old whitespace squeeze lost every line break --
  // a long post read as one block, a heading run into the words. A <br> and
  // the edge of a block element are a line break; what the copy used to
  // drop is skipped on the way: reaction marks, status words, a sender's
  // face. An image's alt is its text (emoji are images).
  var block_display = /^(block|flex|grid|list-item|table|table-row|flow-root)$/;
  var text_of = function (el) {
    var faces = {};
    var originals = el.querySelectorAll('img[alt]');
    for (var f = 0; f < originals.length; ++f) {
      var fw = face_width(originals[f]);
      if (fw >= 20 && fw <= 40 && /\p{L}/u.test(originals[f].getAttribute('alt')))
        faces[originals[f].getAttribute('src')] = 1;
    }
    var out = [];
    var brk = function () { if (out.length && out[out.length - 1] !== '\n') out.push('\n'); };
    var walk = function (n, depth) {
      if (depth > 60 || out.length > 40000) return;
      if (n.nodeType === 3) { out.push(n.nodeValue); return; }
      if (n.nodeType !== 1) return;
      var tag = n.tagName;
      if (tag === 'BR') { out.push('\n'); return; }
      if (tag === 'IMG') {
        var alt = n.getAttribute('alt');
        if (alt && !faces[n.getAttribute('src')]) out.push(alt);
        return;
      }
      if (tag === 'SCRIPT' || tag === 'STYLE') return;
      if (reaction_label.test(n.getAttribute('aria-label') || '')) return;
      if ((tag === 'DIV' || tag === 'SPAN') && !n.children.length &&
          (status_words.test((n.textContent || '').trim()) ||
           edited_word.test((n.textContent || '').trim()) ||
           /^open (photo|video|attachment|gif|sticker)$/i.test((n.textContent || '').trim()))) return;
      var block = false;
      try { block = block_display.test(getComputedStyle(n).display); } catch (e) {}
      if (block) brk();
      for (var c = n.firstChild; c; c = c.nextSibling) walk(c, depth + 1);
      if (block) brk();
    };
    for (var c = el.firstChild; c; c = c.nextSibling) walk(c, 0);
    return out.join('').replace(/[ \t\f\v\u00a0\u202f]+/g, ' ')
                       .replace(/ *\n */g, '\n').replace(/\n{2,}/g, '\n')
                       .trim().slice(0, 20000);
  };
  var clock = /^(\d{1,2}:\d{2}\s*([ap]m)?|\d+\s*[mhdwy]|(just )?now|yesterday.*|today.*|(mon|tue|wed|thu|fri|sat|sun)[a-z]*\b.*|(jan|feb|mar|apr|may|jun|jul|aug|sep|oct|nov|dec)[a-z]*\s+\d.*)$/i;

  // **A row's picture and its "active now" dot** (holder, 2026-12-12). The
  // picture is the row's largest image -- an <img>, or an SVG <image> as a
  // round avatar often is -- by its address, which the diet leaves
  // unloaded: Hydra fetches it itself, once (#messenger-pictures). Active is
  // a small green dot on it, or a label saying so.
  var picture_of = function (a) {
    var best = '', area = 0;
    var pics = a.querySelectorAll('img, image');
    for (var i = 0; i < pics.length; ++i) {
      var p = pics[i];
      // Resolved against the page: an <img>'s src property, an SVG
      // <image>'s href.
      var src = p.currentSrc || (typeof p.src === 'string' ? p.src : '') ||
                (p.href && p.href.baseVal ? new URL(p.href.baseVal, location.href).href : '');
      if (!/^https?:/.test(src)) continue;
      var r = p.getBoundingClientRect();
      var w = r.width || parseInt(p.getAttribute('width'), 10) || 0;
      var h = r.height || parseInt(p.getAttribute('height'), 10) || 0;
      if (w < 24 || w * h <= area) continue;
      area = w * h;
      best = src;
    }
    return best.slice(0, 2000);
  };
  var active_of = function (a) {
    if (/active now|online/i.test(a.getAttribute('aria-label') || '') ||
        a.querySelector('[aria-label*="ctive now"], [aria-label*="nline"]')) return true;
    // Any element, not only a leaf: measured 2026-12-12, the real dot is
    // 18 pixels square and holds an element of its own.
    var all = a.querySelectorAll('*');
    for (var i = 0; i < all.length; ++i) {
      var e = all[i];
      var r = e.getBoundingClientRect();
      if (r.width < 6 || r.width > 20 || Math.abs(r.width - r.height) > 2) continue;
      var m = /rgba?\((\d+), (\d+), (\d+)/.exec(getComputedStyle(e).backgroundColor);
      if (m && +m[2] > 150 && +m[1] < 120 && +m[3] < 120) return true;
    }
    return false;
  };

  // **A picture on the site's own host is fetched by the page** (measured
  // 2026-12-12: the list's pictures are on www.facebook.com, which answers
  // 403 to an ask without the session's cookies). fetch() is not an image
  // load, so the diet lets it through; it goes with the page's own session
  // to the site, as the image would have, and the bytes come back as a record. A
  // picture elsewhere -- the site's image servers -- Hydra fetches itself.
  // Once each, two at a time, 400 at most, 300 kB at most.
  var pic_sent = {}, pic_kept = {}, pic_queue = [], pic_busy = 0, pic_count = 0;
  // Nothing fetched until the window has said what it keeps ('have'): with
  // no window open nobody would draw them, and what it keeps it does not
  // need again. The page says it has started ('hello') so the window can.
  var pic_ready = false;
  var pic_pump = function () {
    while (pic_ready && pic_busy < 2 && pic_queue.length) {
      var url = pic_queue.shift();
      ++pic_busy;
      // same-origin, not include (measured 2026-12-12): the site's address
      // redirects to its image servers, which allow any origin but not one
      // that sends credentials there -- include failed, same-origin brought
      // the picture, omit a 403.
      fetch(url, { credentials: 'same-origin' })
        .then(function (r) { return r.ok ? r.blob() : null; })
        .then(function (b) {
          if (!b || b.size > 300000 || !/^image\//.test(b.type)) return null;
          return new Promise(function (done) {
            var fr = new FileReader();
            fr.onload = function () { done(fr.result); };
            fr.onerror = function () { done(null); };
            fr.readAsDataURL(b);
          });
        })
        .then((function (u) { return function (data) {
          if (data) send({ kind: 'picture', url: u, data: data });
        }; })(url))
        .catch(function () {})
        .then(function () { --pic_busy; pic_pump(); });
    }
  };
  var want_picture = function (url) {
    if (!url || pic_sent[url] || pic_kept[url] || pic_count >= 400) return;
    var u;
    try { u = new URL(url); } catch (e) { return; }
    if (u.origin !== location.origin) return;
    pic_sent[url] = 1;
    ++pic_count;
    pic_queue.push(url);
    pic_pump();
  };

  var presence_line = /^active (now|\d+\s*\w+ ago)$/i;
  var threads = function () {
    var seen = {}, items = [];
    var links = document.querySelectorAll('a[href*="/t/"]');
    // Unread as a conversation's links draw it, any of them: the list can
    // hold more than one link to the same conversation, the bold one not
    // always first.
    var unread_of = function (a) {
      var spans = a.querySelectorAll('span');
      for (var s = 0; s < spans.length; ++s)
        if ((spans[s].innerText || '').trim() &&
            parseInt(getComputedStyle(spans[s]).fontWeight, 10) >= 600) return true;
      return /unread/i.test(a.getAttribute('aria-label') || '') ||
             !!a.querySelector('[aria-label*="nread"]');
    };
    for (var i = 0; i < links.length && items.length < 500; ++i) {
      var a = links[i], id = thread_of(a.getAttribute('href'));
      if (!id) continue;
      // **Most conversations live at an encrypted address** (measured
      // 2026-12-04: 14 of 16 rows link to /messages/e2ee/t/<id>/). The
      // plain address of such a chat shows an older copy that takes no
      // reply, so where a conversation is opened by its address it is this
      // one.
      var e2ee = /\/e2ee\//.test(a.getAttribute('href') || '');
      if (seen[id] !== undefined) {
        if (unread_of(a)) items[seen[id]].unread = true;
        if (e2ee) items[seen[id]].e2ee = true;
        continue;
      }
      seen[id] = items.length;
      var parts = (a.innerText || a.textContent || '').split('\n')
                    .map(function (s) { return s.trim(); })
                    .filter(function (s) { return s && s !== '·'; });
      // **The row's presence is not its name** (holder, 2026-12-13: "the
      // names are weird"). A row may print "Active now" or "Active 9m ago"
      // before the name, and the first line was taken as the title: two of
      // six conversations were called "Active now". Such a line says the
      // person is active, and is left out of the title and the snippet.
      var said_active = false;
      parts = parts.filter(function (s) {
        if (!presence_line.test(s)) return true;
        if (/now$/i.test(s)) said_active = true;
        return false;
      });
      var title = parts.shift() || '';
      var time = '', snippet = '';
      var rest = parts.join(' · ').split('·')
                   .map(function (s) { return s.trim(); }).filter(Boolean);
      if (rest.length && clock.test(rest[rest.length - 1])) time = rest.pop();
      snippet = rest.join(' · ');
      // **Unread is drawn, not said** (measured 2026-12-03): on the real
      // list no row carries an "unread" label; the unread rows draw their
      // text at weight 600 and every other row at 500 or less. The labels
      // are kept for a page that says it.
      var unread = unread_of(a);
      items.push({ id: id, title: title.slice(0, 300), snippet: snippet.slice(0, 300),
                   time: time.slice(0, 60), unread: unread, e2ee: e2ee,
                   picture: picture_of(a), active: said_active || active_of(a) });
      want_picture(items[items.length - 1].picture);
    }
    if (items.length) send({ kind: 'threads', items: items });
  };

  // The label carrying a line's own time sits a level or two above the
  // message element, in a subtree that holds no other message.
  var sent_label = /message sent|sent (at|on)\b/i;
  // The page's other form, "At Sunday 5:34pm, Anna: ..." or "At December 9,
  // 2026, 4:07 PM, Anna: ...": the only one in the shape recording of
  // 2026-12-14, so it is taken where no "sent" label is found.
  var at_label = /^(?:[^,]*,\s*)?At [^:]*\d{1,2}:\d{2}\s*(?:[ap]m)?, [^:,]+:/i;
  var label_of = function (el) {
    var at = '';
    var up = el;
    for (var depth = 0; depth < 5 && up; ++depth, up = up.parentElement) {
      if (up.querySelectorAll('[data-message-id]').length > 1) break;
      // "sent" before the first colon only: after it is the message,
      // and the first live try's own words said "sent" (2026-12-04).
      var own = up.getAttribute && up.getAttribute('aria-label');
      if (own && sent_label.test(own.split(':')[0])) return own;
      if (own && !at && at_label.test(own)) at = own;
      var found = up.querySelectorAll('[aria-label]');
      for (var i = 0; i < found.length; ++i) {
        var l = found[i].getAttribute('aria-label');
        if (sent_label.test(l.split(':')[0])) return l;
        if (!at && at_label.test(l)) at = l;
      }
    }
    return at;
  };

  // **The address moves before the log does** (#messenger-misfiled). A click
  // on another conversation changes location at once, and the page draws
  // its messages a moment later; read in between, the previous
  // conversation's lines were filed under the new one, and the window then
  // showed one person's messages in another's chat. So what was read for
  // the conversation before is remembered when the address changes, and a
  // log still holding any of it is not read until it has been redrawn.
  var shown = { thread: '', ids: {} }, stale = null;
  // **And the other order** (2026-12-14): a page that draws the chosen
  // conversation before its address moves filed it under the one before
  // -- a kept block of one person's lines sat atop another's conversation,
  // and the stand-in, made to draw first, filed all eight of a never-read
  // conversation's lines so. The guard above cannot see it: nothing of the
  // new one was held. So once Hydra has asked for a conversation, nothing
  // is read until the address names it, for 15 s at most.
  var awaiting = '', awaiting_at = 0;
  // **The conversation's opening card, which Messenger draws above its first
  // message** (holder, 2026-12-14: "It needs to inform us the same way
  // facebook does that that is the start of the history"): the person's
  // picture and name, "You're friends on Facebook", and in an encrypted chat
  // the notice that it is secured end to end. Found by those words, in an
  // element of the log above every message; its lines are sent once a
  // conversation, and its shape goes into the recorded structure, since its
  // markup has not been seen yet.
  var opening_words = /end-to-end encrypt|you(?:'|\u2019)re friends on facebook|you are friends on facebook|say hi to your new|you both (?:follow|like|went|work|live)|you started this chat|messages and calls are secured/i;
  var opening_sent = {};
  var opening = function (thread, log) {
    if (opening_sent[thread]) return;
    var first = log.querySelector('[data-message-id]');
    // Only below this conversation's own lines: just after a switch the page
    // can still hold the last one's card with none of this one's drawn, and
    // that card is the other conversation's (found by try_site_app).
    if (!first || stale) return;
    var leaves = log.querySelectorAll('span, div, h1, h2, h3, h4');
    for (var i = 0; i < leaves.length; ++i) {
      var leaf = leaves[i];
      if (leaf.children.length || leaf.closest('[data-message-id]')) continue;
      if (!opening_words.test(leaf.textContent || '')) continue;
      // Above the first message drawn.
      if (!(first.compareDocumentPosition(leaf) & Node.DOCUMENT_POSITION_PRECEDING)) continue;
      var card = leaf.closest('[role="row"]') || leaf.parentElement || leaf;
      for (var up = 0; up < 4 && card.parentElement && card.parentElement !== log &&
                       !card.parentElement.querySelector('[data-message-id]'); ++up)
        card = card.parentElement;
      var said = [];
      var bits = card.querySelectorAll('span, div, h1, h2, h3, h4');
      for (var j = 0; j < bits.length && said.length < 12; ++j) {
        if (bits[j].children.length) continue;
        var t = (bits[j].textContent || '').replace(/\s+/g, ' ').trim();
        if (t && t.length < 300 && said.indexOf(t) < 0) said.push(t);
      }
      opening_sent[thread] = 1;
      send({ kind: 'opening', thread: thread, lines: said });
      if (structure_on && structure_on === thread)
        send({ kind: 'structure', thread: thread, id: 'opening', row: outline(card, 0) });
      return;
    }
  };
  var lines = function () {
    var thread = thread_of(location.pathname);
    if (!thread) return;
    if (awaiting) {
      if (thread === awaiting || Date.now() - awaiting_at > 15000) awaiting = '';
      else return;
    }
    if (thread !== shown.thread) {
      stale = shown.ids;
      shown = { thread: thread, ids: {} };
    }
    var log = document.querySelector('[role="log"]');
    if (!log) return;
    if (stale) {
      var held = log.querySelectorAll('[data-message-id]');
      for (var s = 0; s < held.length; ++s)
        if (stale[held[s].getAttribute('data-message-id').slice(0, 300)]) return;
      if (held.length) stale = null;
    }
    opening(thread, log);
    var box = log.getBoundingClientRect();
    var middle = box.left + box.width / 2;
    var nodes = log.querySelectorAll('[data-message-id], [role="row"], [role="heading"], h2, h3, h4');
    var brk = '', items = [];
    for (var i = 0; i < nodes.length && items.length < 400; ++i) {
      var n = nodes[i];
      var id = n.getAttribute('data-message-id');
      if (!id) {
        // A day break: short, holds no message, inside no message.
        if (n.querySelector('[data-message-id]') || n.closest('[data-message-id]')) continue;
        var t = (n.textContent || '').trim();
        if (t.length && t.length < 60 && clock.test(t)) brk = t;
        continue;
      }
      if (n.parentElement && n.parentElement.closest('[data-message-id]')) continue;
      var r = n.getBoundingClientRect();
      photos(thread, id.slice(0, 300), n);
      structure(thread, id.slice(0, 300), n);
      items.push({ id: id.slice(0, 300), text: text_of(n), failed: failed_of(n), edited: edited_of(n), art: art_of(n),
                   reactions: reactions_of(n), face: face_of(n), links: links_of(n),
                   side: (r.left + r.width / 2) > middle ? 'right' : 'left',
                   label: label_of(n).slice(0, 600), brk: brk.slice(0, 60) });
    }
    for (var k = 0; k < items.length; ++k) shown.ids[items[k].id] = true;
    if (items.length) send({ kind: 'lines', thread: thread, items: items });
  };

  // **A message's art: a sticker, a GIF, a picture from the site's servers**
  // (holder, 2026-12-12: "the squirrel and stickers"; #messenger-art). Not
  // the page's decrypted photos (blob:, below) and not emoji, which are
  // small and kept as their characters: an https picture drawn 48 pixels or
  // more, by its address and its drawn size, which the diet leaves unloaded
  // and Hydra fetches itself. Two at most.
  var art_of = function (node) {
    var out = [];
    var pics = node.querySelectorAll('img, image');
    for (var i = 0; i < pics.length && out.length < 2; ++i) {
      var p = pics[i];
      var src = p.currentSrc || (typeof p.src === 'string' ? p.src : '') ||
                (p.href && p.href.baseVal ? new URL(p.href.baseVal, location.href).href : '');
      if (!/^https?:/.test(src)) continue;
      var r = p.getBoundingClientRect();
      // The larger of the box drawn and the size the page asked for: an
      // image the diet kept from loading may be drawn as its alt text.
      var w = Math.round(Math.max(r.width, parseInt(p.getAttribute('width'), 10) || 0));
      var h = Math.round(Math.max(r.height, parseInt(p.getAttribute('height'), 10) || 0));
      if (w < 48 || h < 48) continue;
      want_picture(src);
      out.push({ src: src.slice(0, 2000), w: Math.min(w, 2000), h: Math.min(h, 2000),
                 alt: (p.getAttribute('alt') || p.getAttribute('aria-label') || '').slice(0, 300) });
    }
    return out;
  };

  // **A message's photos** (#messenger-photos). In an encrypted chat the page
  // decrypts each into a blob: address and draws it -- measured 2026-12-03,
  // 3 of 78 pictures in a conversation, the rest emoji, avatars and
  // reactions from Facebook's servers. A blob is this page's own, so its
  // pixels can be copied through a canvas without fetching anything; each
  // photo is sent once, scaled to 480 pixels at most, as a JPEG of its own
  // record, so a screenful's lines are never held up by its pictures.
  var sent_photos = {};
  // **Every photo whole, as the page holds it** (reported 2026-12-13: photos
  // were not exported; holder, 2026-12-14: "no arbitrary limits"). Set by
  // the `photos_full` command for one conversation; each photo's own file --
  // the bytes the page decrypted, not a copy redrawn and re-encoded -- is
  // read as a video is (media_full, below).
  var full_photos = '', sent_full = {};
  // **The page's shape, without its words** (#site-app-export): what a
  // message element is made of -- tags, roles, attribute names, and its
  // labels and text with every word masked but Messenger's own -- so how
  // the real page builds a heading, a reaction or a time can be studied
  // from the holder's running Hydra without anybody's message in it. Only
  // while asked (`structure`), and each element once.
  var structure_on = '', structure_sent = {}, structure_count = 0;
  var ui_words = /^(sent|by|you|your|yourself|replied|reply|to|edited|edit|unsent|unsend|original|message|messages|reacted|reaction|reactions|react|see|who|open|photo|photos|video|videos|call|called|missed|again|with|enter|and|at|on|am|pm|today|yesterday|now|just|seen|delivered|forwarded|link|voice|audio|sticker|gif|attachment|more|less|mon|tue|wed|thu|fri|sat|sun|monday|tuesday|wednesday|thursday|friday|saturday|sunday|jan|feb|mar|apr|may|jun|jul|aug|sep|oct|nov|dec|january|february|march|april|june|july|august|september|october|november|december|the|a|of|in|this|is|was|has|ago|min|mins|hr|hrs|h|m|d|w|y)$/i;
  var mask = function (text) {
    return String(text || '').slice(0, 600).replace(/\d{1,2}:\d{2}|[\p{L}\p{N}]+/gu, function (w) {
      if (/^\d{1,2}:\d{2}$/.test(w)) return w;
      if (ui_words.test(w)) return w;
      return w.replace(/\p{Lu}/gu, 'X').replace(/\p{Ll}|\p{Lo}|\p{Lt}|\p{Lm}/gu, 'x').replace(/\p{N}/gu, '9');
    });
  };
  var outline = function (el, depth) {
    if (!el || depth > 14) return null;
    var o = { t: el.tagName ? el.tagName.toLowerCase() : '#' };
    if (el.getAttribute) {
      var role = el.getAttribute('role'); if (role) o.role = role;
      var label = el.getAttribute('aria-label'); if (label) o.label = mask(label);
      var names = [];
      for (var a = 0; a < el.attributes.length && names.length < 12; ++a) {
        var n = el.attributes[a].name;
        if (n !== 'class' && n !== 'style' && n !== 'role' && n !== 'aria-label') names.push(n);
      }
      if (names.length) o.attrs = names;
      if (o.t === 'video') {
        o.src = (el.currentSrc || el.src || '').split(':')[0];
        o.w = Math.round(el.getBoundingClientRect().width);
        o.h = Math.round(el.getBoundingClientRect().height);
        if (el.getAttribute('poster')) o.poster = 1;
      }
      if (o.t === 'img') {
        var src = el.currentSrc || el.src || '';
        o.src = src.split(':')[0];
        o.w = Math.round(el.getBoundingClientRect().width);
        o.h = Math.round(el.getBoundingClientRect().height);
        if (el.getAttribute('alt')) o.alt = mask(el.getAttribute('alt'));
      }
      var cs = window.getComputedStyle ? getComputedStyle(el) : null;
      if (cs && cs.display && cs.display !== 'inline') o.display = cs.display;
    }
    var kids = [];
    for (var c = el.firstChild; c && kids.length < 40; c = c.nextSibling) {
      if (c.nodeType === 3) {
        var t = c.textContent;
        if (t && t.trim()) kids.push(mask(t));
      } else if (c.nodeType === 1) {
        var k = outline(c, depth + 1);
        if (k) kids.push(k);
      }
    }
    if (kids.length) o.c = kids;
    return o;
  };
  var structure = function (thread, id, node) {
    if (!structure_on || structure_on !== thread || structure_sent[id] || structure_count >= 400) return;
    structure_sent[id] = 1;
    ++structure_count;
    // The row the message sits in: its time and name live around it.
    var row = node.closest('[role="row"]') || node.parentElement || node;
    send({ kind: 'structure', thread: thread, id: id, row: outline(row, 0) });
  };
  // **A message's videos, whole, while its photos are written** (holder,
  // 2026-12-14: "download sent videos"). The page holds one it decrypted as
  // a blob: address, or an address on Facebook's servers; either is read by
  // the page itself, in pieces of 2 MB, each a record, in order. One a
  // stream feeds (a MediaSource) cannot be read this way and is left.
  var b64 = function (buf) {
    var bytes = new Uint8Array(buf), out = '';
    for (var i = 0; i < bytes.length; i += 32768)
      out += String.fromCharCode.apply(null, bytes.subarray(i, i + 32768));
    return btoa(out);
  };
  // A message's photo or video, its own bytes, in pieces of 2 MB, each a
  // record, in order; whatever its size.
  var media_full = function (thread, id, what, n, src) {
    var key = id + (what === 'video' ? '#v' : '#') + n;
    if (sent_full[key]) return;
    sent_full[key] = 1;
    // **A data: address is decoded here, not fetched** (the 0.72-022 trial:
    // 155 of 376 photos written; the page's Content-Security-Policy refuses
    // a fetch() of a data: URL, 3336 times in one reading). Its bytes are in
    // the address itself.
    var bytes_of = function (s) {
      if (s.indexOf('data:') !== 0) return fetch(s).then(function (r) { return r.blob(); });
      return new Promise(function (resolve, reject) {
        var comma = s.indexOf(',');
        if (comma < 0) return reject(new Error('no data'));
        var head = s.slice(5, comma), body = s.slice(comma + 1);
        var type = head.split(';')[0] || 'application/octet-stream';
        var raw = /;base64$/i.test(head) ? atob(body) : decodeURIComponent(body);
        var out = new Uint8Array(raw.length);
        for (var i = 0; i < raw.length; ++i) out[i] = raw.charCodeAt(i) & 255;
        resolve(new Blob([out], { type: type }));
      });
    };
    bytes_of(src).then(function (blob) {
      if (!blob.size) return;
      var chunk = 2 * 1024 * 1024;
      var part = function (at) {
        if (at >= blob.size) return;
        blob.slice(at, at + chunk).arrayBuffer().then(function (buf) {
          send({ kind: 'media_part', what: what, thread: thread, id: id, n: n, at: at, total: blob.size,
                 type: String(blob.type || '').slice(0, 40), data: b64(buf) });
          setTimeout(function () { part(at + chunk); }, 50);
        });
      };
      part(0);
    }).catch(function () { delete sent_full[key]; });
  };
  var videos = function (thread, id, node) {
    var vids = node.querySelectorAll('video');
    for (var i = 0; i < vids.length; ++i) {
      var src = vids[i].currentSrc || vids[i].src || '';
      if (!src) {
        var source = vids[i].querySelector('source[src]');
        src = source ? source.src : '';
      }
      if (src.indexOf('blob:') === 0 || /^https:\/\/[^\/]*\.fbcdn\.net\//.test(src))
        media_full(thread, id, 'video', i, src);
    }
  };
  // **The photos Messenger keeps behind its viewer** (holder, 2026-12-15:
  // "the 6 photos she just sent are only 4"): the page draws four tiles
  // and puts the rest behind its own viewer. While the window shows the
  // conversation, a message whose heading says it holds more than its
  // tiles has its last tile clicked; the viewer's picture is taken, its
  // Next pressed, until the count is reached or nothing new comes, and
  // the viewer closed. One message at a time, each once. Facebook's
  // viewer is looked for by its usual shape -- a dialog with a picture, a
  // button labelled Next, one labelled Close -- and given up on safely.
  // **Twice in a row with no picture found, and no more are opened** on
  // this page: the 0.72-038 trial opened it ten times for nothing, and each
  // is a load of Facebook's (#messenger-pace).
  var viewer_done = {}, viewer_busy = false, viewer_queue = [], viewer_empty = 0;
  var viewer_pump = function () {
    if (viewer_busy || !viewer_queue.length) return;
    if (viewer_empty >= 2) { viewer_queue = []; return; }
    var job = viewer_queue.shift();
    if (!full_photos || full_photos !== job.thread || !document.contains(job.tile)) return viewer_pump();
    viewer_busy = true;
    var seen = {}, got = 0, steps = 0, idle = 0, index = job.from;
    var biggest = function (d) {
      var best = null, area = 0, imgs = d.querySelectorAll('img');
      for (var i = 0; i < imgs.length; ++i) {
        var r = imgs[i].getBoundingClientRect(), a = r.width * r.height;
        var s = imgs[i].currentSrc || imgs[i].src || '';
        if (a > area && /^(blob|data):/.test(s)) { best = imgs[i]; area = a; }
      }
      return best;
    };
    var button = function (d, re) {
      var bs = d.querySelectorAll('[role="button"], button, [aria-label]');
      for (var i = 0; i < bs.length; ++i)
        if (re.test(bs[i].getAttribute('aria-label') || '')) return bs[i];
      return null;
    };
    // The dialog with the picture, where several are up: the first need not
    // be the viewer.
    var dialog = function () {
      var ds = document.querySelectorAll('[role="dialog"]');
      for (var i = 0; i < ds.length; ++i) if (biggest(ds[i])) return ds[i];
      return ds[0] || null;
    };
    // What the dialogs hold instead, by kind and size, for the log.
    var instead = function () {
      var ds = document.querySelectorAll('[role="dialog"]'), out = [];
      for (var i = 0; i < ds.length && i < 4; ++i) {
        var els = ds[i].querySelectorAll('img, image, video, canvas'), held = [];
        for (var k = 0; k < els.length && held.length < 5; ++k) {
          var r = els[k].getBoundingClientRect();
          held.push(els[k].tagName.toLowerCase() + ' ' + String(els[k].currentSrc || els[k].src || 'none').split(':')[0] +
                    ' ' + Math.round(r.width) + 'x' + Math.round(r.height));
        }
        out.push('dialog of ' + (held.join(', ') || 'no pictures'));
      }
      return out.join('; ');
    };
    var finish = function (why) {
      var d = dialog();
      var close = d && button(d, /^close/i);
      if (close) close.click();
      else document.dispatchEvent(new KeyboardEvent('keydown', { key: 'Escape', bubbles: true }));
      viewer_done[job.id] = 1;
      viewer_busy = false;
      viewer_empty = got ? 0 : viewer_empty + 1;
      send({ kind: 'viewer', thread: job.thread, id: job.id, want: job.want, got: got, why: why });
      setTimeout(viewer_pump, 500);
    };
    var step = function () {
      if (full_photos !== job.thread) return finish('the reading ended');
      var d = dialog();
      var img = d && biggest(d);
      if (!d || !img) return ++idle > 20 ? finish(d ? 'no picture in the viewer: ' + instead() : 'no viewer opened') : setTimeout(step, 250);
      var src = img.currentSrc || img.src;
      if (seen[src] || !img.complete) return ++idle > 20 ? finish('nothing new came') : setTimeout(step, 250);
      seen[src] = 1;
      idle = 0;
      // The first is the tile clicked, already kept; each after is new.
      if (steps > 0) {
        media_full(job.thread, job.id, 'photo', index, src);
        ++got;
      }
      ++index;
      ++steps;
      if (index >= job.want) return finish('all');
      var next = button(d, /^next/i);
      if (next) next.click();
      else document.dispatchEvent(new KeyboardEvent('keydown', { key: 'ArrowRight', bubbles: true }));
      setTimeout(step, 400);
    };
    job.tile.click();
    setTimeout(step, 600);
  };
  var beyond_tiles = function (thread, id, node, tiles) {
    if (viewer_done[id] || !tiles.length) return;
    var m = /\bsent (\d{1,3}) photos\b/.exec(node.textContent || '');
    var want = m ? parseInt(m[1], 10) : 0;
    if (want <= tiles.length) return;
    viewer_done[id] = 1;   // queued once, whatever comes of it
    var last = tiles[tiles.length - 1];
    var tile = last.closest('[role="button"], a, [tabindex]') || last;
    viewer_queue.push({ thread: thread, id: id, tile: tile, from: tiles.length - 1, want: Math.min(want, 60) });
    viewer_pump();
  };

  var photos = function (thread, id, node) {
    var imgs = node.querySelectorAll('img');
    var n = 0, m = 0;
    var full = full_photos && full_photos === thread;
    if (full) videos(thread, id, node);
    if (full) {
      var tiles = [];
      for (var t = 0; t < imgs.length; ++t)
        if (/^(blob|data):/.test(imgs[t].currentSrc || imgs[t].src || '')) tiles.push(imgs[t]);
      beyond_tiles(thread, id, node, tiles);
    }
    for (var i = 0; i < imgs.length; ++i) {
      var img = imgs[i];
      var src = img.currentSrc || img.src || '';
      // A blob: the page decrypted, or a data: picture it holds itself
      // (measured 2026-12-12: five in one conversation): neither is a fetch.
      if (src.indexOf('blob:') !== 0 && src.indexOf('data:image/') !== 0) continue;
      // Full size: every such picture, counted whether drawn yet or not,
      // and one still decrypting sent when it has loaded -- read while the
      // page steps back, a line is gone before it is scanned again.
      if (full) {
        var at = m++;
        if (img.complete && img.naturalWidth >= 64) media_full(thread, id, 'photo', at, src);
        else if (!img.complete)
          img.addEventListener('load', (function (el, k, s) {
            return function () { if (el.naturalWidth >= 64) media_full(thread, id, 'photo', k, s); };
          })(img, at, src), { once: true });
      }
      if (!img.complete || img.naturalWidth < 64) continue;
      var key = id + '#' + n;
      ++n;
      if (sent_photos[key]) continue;
      try {
        var scale = Math.min(1, 480 / Math.max(img.naturalWidth, img.naturalHeight));
        var c = document.createElement('canvas');
        c.width = Math.max(1, Math.round(img.naturalWidth * scale));
        c.height = Math.max(1, Math.round(img.naturalHeight * scale));
        c.getContext('2d').drawImage(img, 0, 0, c.width, c.height);
        var data = c.toDataURL('image/jpeg', 0.8);
        if (data.length > 600000) continue;
        sent_photos[key] = 1;
        send({ kind: 'photo', thread: thread, id: id, n: n - 1, data: data });
      } catch (e) {}
    }
  };

  // A PIN or restore prompt wants the person; it is reported, never touched.
  var prompt = function () {
    var d = document.querySelector('[role="dialog"]');
    var asks = d && d.querySelector('input[type="password"], input[inputmode="numeric"]');
    send({ kind: 'prompt', open: !!asks,
           text: asks ? (d.textContent || '').trim().slice(0, 300) : '' });
  };

  // The open conversation's message box. Messenger's is a Lexical editor
  // labelled "Write to <name>" (measured 2026-12-04); the stand-in's says
  // "Message".
  var find_box = function () {
    var boxes = document.querySelectorAll('[role="textbox"][contenteditable="true"]');
    var box = null;
    for (var i = 0; i < boxes.length; ++i)
      if (/message|write to/i.test(boxes[i].getAttribute('aria-label') || '') || !box) box = boxes[i];
    return box;
  };

  // **Whether the open conversation takes a reply here** (measured
  // 2026-12-04): the account's conversation with itself drew its lines and
  // no message box at all, only a notice and a Continue button. Said as a
  // record, so the window can say so instead of offering a box that cannot
  // send. A box shows at once; its absence only after three seconds on the
  // conversation, since the log is drawn before the composer.
  var opened = { thread: '', at: 0 }, said_writable = '';
  var composer = function () {
    var thread = thread_of(location.pathname);
    if (!thread || !document.querySelector('[role="log"]')) return;
    if (opened.thread !== thread) opened = { thread: thread, at: Date.now() };
    var w = !!find_box();
    if (!w && Date.now() - opened.at < 3000) return setTimeout(soon, 3100 - (Date.now() - opened.at));
    var key = thread + (w ? '+' : '-');
    if (key === said_writable) return;
    said_writable = key;
    send({ kind: 'composer', thread: thread, writable: w, e2ee: /\/e2ee\//.test(location.pathname) });
  };

  // **How the open conversation looks** (holder, 2026-12-12): whether the
  // person is active -- the header says "Active now" or "Active 9m ago" --
  // its theme's colour for one's own bubbles, a CSS variable on the page,
  // and a background picture where the theme has one: an element in the
  // conversation with a background image covering half of it or more.
  var said_looks = '';
  var backdrop_tries = {}, walked_bg = {}, backdrop_sent = {};
  var looks = function () {
    var thread = thread_of(location.pathname);
    var main = document.querySelector('[role="main"]');
    var log = document.querySelector('[role="log"]');
    if (!thread || !main || !log) return;
    var top = main.getBoundingClientRect().top, presence = '';
    var leaves = main.querySelectorAll('span, div');
    for (var i = 0; i < leaves.length && !presence; ++i) {
      if (leaves[i].children.length) continue;
      var r = leaves[i].getBoundingClientRect();
      if (r.height === 0 || r.top - top > 90) continue;
      var t = (leaves[i].textContent || '').trim();
      if (/^active (now|\d+\s*\w+ ago)$/i.test(t)) presence = t.slice(0, 60);
    }
    var colour = getComputedStyle(main).getPropertyValue('--chat-outgoing-message-bubble-background-color').trim();
    if (!/^#[0-9a-f]{3,8}$|^rgba?\([\d.,\s%]+\)$/i.test(colour)) colour = '';
    // **Whatever is drawn behind the log**, found by asking the page what
    // lies under its middle (the 0.72-018 trial: a conversation's picture
    // was not shown, and only elements inside the conversation with a
    // background of their own were looked at): an element's own
    // background, its ::before or ::after, or an image, covering half the
    // log or more.
    var background = '';
    var lr = log.getBoundingClientRect(), area = lr.width * lr.height;
    var url_of = function (bg) {
      var m = /url\("?([^")]+)"?\)/.exec(bg || '');
      return m && /^https?:/.test(m[1]) ? m[1].slice(0, 2000) : '';
    };
    var kind_of = function (bg) {
      return !bg || bg === 'none' ? 'none' : /url\(/.test(bg) ? (url_of(bg) ? 'url' : 'url-other')
           : /gradient/.test(bg) ? 'gradient' : 'other';
    };
    // **A picture with no address to fetch** -- a `blob:` the page made, or
    // `data:` -- read by the page itself, scaled down, and handed over
    // under an address of the site's own that stands for this
    // conversation's backdrop (the duck and the rabbit, 2026-12-15: still
    // "none found" with the walk; an encrypted chat's theme may well be one).
    var local_of = function (bg) {
      var m = /url\("?([^")]+)"?\)/.exec(bg || '');
      return m && /^(blob|data):/.test(m[1]) ? m[1] : '';
    };
    var from_local = function (local) {
      var at = location.origin + '/hydra-backdrop/' + encodeURIComponent(thread);
      if (!backdrop_sent[at]) {
        backdrop_sent[at] = 1;
        pic_sent[at] = 1;   // not fetched: it is no address of the site's
        var img = new Image();
        img.onload = function () {
          try {
            var scale = Math.min(1, 1024 / Math.max(img.naturalWidth, img.naturalHeight));
            var c = document.createElement('canvas');
            c.width = Math.max(1, Math.round(img.naturalWidth * scale));
            c.height = Math.max(1, Math.round(img.naturalHeight * scale));
            c.getContext('2d').drawImage(img, 0, 0, c.width, c.height);
            var data = c.toDataURL('image/jpeg', 0.8);
            if (data.length > 440000) data = c.toDataURL('image/jpeg', 0.5);
            if (data.length <= 440000) send({ kind: 'picture', url: at, data: data });
          } catch (e) {}
        };
        img.src = local;
      }
      return at;
    };
    var stack = area > 0 && document.elementsFromPoint
      ? document.elementsFromPoint(lr.left + lr.width / 2, lr.top + lr.height / 2) : [];
    var backdrop = [];
    for (var j = 0; j < stack.length && j < 40; ++j) {
      var el = stack[j];
      var br = el.getBoundingClientRect();
      if (br.width * br.height < area / 2) continue;
      var tag = el.tagName.toLowerCase();
      var own = getComputedStyle(el).backgroundImage;
      var before = getComputedStyle(el, '::before').backgroundImage;
      var after = getComputedStyle(el, '::after').backgroundImage;
      var src = tag === 'img' ? (el.currentSrc || el.src || '')
              : tag === 'image' && el.href && el.href.baseVal ? new URL(el.href.baseVal, location.href).href : '';
      backdrop.push({ t: tag, role: el.getAttribute('role') || '', cover: Math.round(100 * br.width * br.height / area),
                      own: kind_of(own), before: kind_of(before), after: kind_of(after),
                      src: src ? src.split(':')[0] : '' });
      if (!background)
        background = url_of(own) || url_of(before) || url_of(after) || (/^https?:/.test(src) ? src.slice(0, 2000) : '');
      if (!background) {
        var lj = local_of(own) || local_of(before) || local_of(after) || (/^(blob|data):/.test(src) ? src : '');
        if (lj) background = from_local(lj);
      }
    }
    // **And what takes no pointer events**, which a hit test never returns
    // (the holder's conversation with a duck and a rabbit, 2026-12-15: five
    // readings found nothing at the log's middle): the page around the log,
    // never inside it, walked at a conversation's first three looks, and only
    // when the hit test found nothing, for an element as large as half the log.
    var tries = (backdrop_tries[thread] || 0) + 1;
    backdrop_tries[thread] = tries;
    if (background) walked_bg[thread] = background;
    else if (walked_bg[thread]) background = walked_bg[thread];
    if (!background && area > 0 && tries <= 3) {
      var tw = document.createTreeWalker(document.body, NodeFilter.SHOW_ELEMENT, {
        acceptNode: function (n) { return n === log ? NodeFilter.FILTER_REJECT : NodeFilter.FILTER_ACCEPT; }
      });
      var looked = 0;
      for (var n = tw.nextNode(); n && looked < 5000 && !background; n = tw.nextNode()) {
        ++looked;
        var nr = n.getBoundingClientRect();
        if (nr.width * nr.height < area / 2) continue;
        var ntag = n.tagName.toLowerCase();
        var ncs = getComputedStyle(n);
        var nown = ncs.backgroundImage;
        var nbefore = getComputedStyle(n, '::before').backgroundImage;
        var nafter = getComputedStyle(n, '::after').backgroundImage;
        var nsrc = ntag === 'img' ? (n.currentSrc || n.src || '')
                 : ntag === 'image' && n.href && n.href.baseVal ? new URL(n.href.baseVal, location.href).href : '';
        var found_here = url_of(nown) || url_of(nbefore) || url_of(nafter) || (/^https?:/.test(nsrc) ? nsrc.slice(0, 2000) : '');
        var nlocal = found_here ? '' : local_of(nown) || local_of(nbefore) || local_of(nafter) ||
                     (/^(blob|data):/.test(nsrc) ? nsrc : '');
        if (nlocal) found_here = from_local(nlocal);
        if (!found_here && ntag !== 'canvas' && kind_of(nown) === 'none' && kind_of(nbefore) === 'none' &&
            kind_of(nafter) === 'none' && !nsrc)
          continue;
        backdrop.push({ t: ntag, role: n.getAttribute('role') || '', cover: Math.round(100 * nr.width * nr.height / area),
                        own: kind_of(nown), before: kind_of(nbefore), after: kind_of(nafter),
                        src: nsrc ? nsrc.split(':')[0] : '', walk: 1, pointer: ncs.pointerEvents });
        background = found_here;
      }
      // Kept for the looks after: the walk is not repeated, and a look
      // that did not walk must not say the picture went.
      if (background) walked_bg[thread] = background;
    }
    // What lay behind, its shape only, in the recording of the shape.
    // Once a conversation, not once a page: one page shows many in turn;
    // and not before its theme is drawn -- the first look can come before
    // the page has put the picture up -- so at the look that finds one, or
    // the third that does not.
    if (structure_on && structure_on === thread && !structure_sent['backdrop:' + thread] &&
        (background || tries >= 3)) {
      structure_sent['backdrop:' + thread] = 1;
      send({ kind: 'structure', thread: thread, id: 'backdrop', row: { stack: backdrop, found: !!background } });
    }
    if (background) want_picture(background);
    // **What lay behind when nothing was found**, said once, at the third
    // look: the kinds of background seen, so the log says why next time.
    var seen = '';
    if (!background && tries === 3) {
      var kinds = {};
      for (var b = 0; b < backdrop.length; ++b) {
        var e = backdrop[b];
        var k = [e.own, e.before, e.after].filter(function (x) { return x !== 'none'; }).join('+') ||
                (e.src ? 'img:' + e.src : e.t === 'canvas' ? 'canvas' : 'nothing');
        kinds[k] = (kinds[k] || 0) + 1;
      }
      seen = Object.keys(kinds).map(function (k) { return k + ' ' + kinds[k]; }).join(', ') || 'nothing';
    }
    var key = thread + '|' + presence + '|' + colour + '|' + background + '|' + seen;
    if (key === said_looks) return;
    said_looks = key;
    send({ kind: 'looks', thread: thread, presence: presence, colour: colour.slice(0, 40),
           background: background, seen: seen.slice(0, 300) });
  };

  var scan = function () {
    timer = 0;
    // Each on its own: one that throws on a page it did not expect must
    // not keep the others from saying what they found.
    [threads, lines, prompt, composer, looks].forEach(function (f) { try { f(); } catch (e) {} });
  };
  var soon = function () { if (!timer) timer = setTimeout(scan, 400); };

  var stepping = false;   // an ask for older lines under way
  var scroller = function () {
    var log = document.querySelector('[role="log"]');
    if (!log) return null;
    var all = [log].concat(Array.prototype.slice.call(log.querySelectorAll('*')));
    for (var i = 0; i < all.length; ++i)
      if (all[i].scrollHeight > all[i].clientHeight + 20) return all[i];
    return null;
  };

  // **Writing, the one thing done to the page that a person did not do in
  // it** (project.md #site-app-send). Only into the conversation that is
  // open, and only what the browser was given; the text is put in through
  // the editor's own input event, beforeinput -- setting the DOM, or
  // execCommand, which raises none, leaves its state empty -- read back
  // once it is drawn, and only then sent, by the page's own send button or,
  // without one, Enter. What happens is reported as a record;
  // whether the message went is decided by its line arriving in the log.
  var norm = function (t) { return window.__hydraTyping.norm(t); };
  var send_text = function (thread, text, nonce) {
    var done = function (ok, why, how) {
      send({ kind: 'sent', thread: thread, nonce: nonce.slice(0, 64), ok: ok,
             why: why || '', how: how || '' });
      return ok ? 'sent' : why;
    };
    if (!thread || !norm(text)) return done(false, 'nothing to send');
    if (thread_of(location.pathname) !== thread) return done(false, 'not open');
    var box = find_box();
    if (!box) return done(false, 'no message box');
    if (norm(box.textContent)) return done(false, 'the box already holds text');
    // Typed the editor's own way (site_typing.h, measured 2026-12-04).
    window.__hydraTyping.type_into(box, text, function (took) {
      if (!took) return done(false, 'the text did not take');
      var button = document.querySelector('[aria-label="Press enter to send"], [aria-label="Send"]');
      if (button) {
        button.click();
        return done(true, '', 'button');
      }
      var key = { key: 'Enter', code: 'Enter', keyCode: 13, which: 13, bubbles: true, cancelable: true };
      box.dispatchEvent(new KeyboardEvent('keydown', key));
      box.dispatchEvent(new KeyboardEvent('keyup', key));
      done(true, '', 'enter');
    });
    return 'typing';
  };

  window.__hydraSiteApp = {
    command: function (call) {
      var a = (call && call.args) || {};
      switch (call && call.name) {
        case 'open': {
          var id = String(a.thread || '');
          if (!id) return 'no thread';
          if (id !== thread_of(location.pathname)) {
            awaiting = id;
            awaiting_at = Date.now();
          }
          var links = document.querySelectorAll('a[href*="/t/"]');
          for (var i = 0; i < links.length; ++i)
            if (thread_of(links[i].getAttribute('href')) === id) {
              links[i].click();
              return 'clicked';
            }
          location.assign((a.e2ee ? '/messages/e2ee/t/' : '/messages/t/') + encodeURIComponent(id) + '/');
          return 'navigated';
        }
        case 'older': {
          var s = scroller();
          if (!s) return 'no scroller';
          // **A screen at a time, read as it goes** (holder, 2026-12-13: "the
          // chat log is very short and cannot scroll back to the beginning").
          // The page draws only the lines near its viewport, and a jump to
          // the top passed over every line between: read in a minute, one
          // conversation went from 2011 to 2026 in 14 lines. So the log is
          // moved up most of a screen, read, and moved again, up to six
          // screens an ask; only at the top is the page made to load more --
          // moved down a little and back, so it hears the top reached even
          // when already there.
          if (stepping) return 'stepping';
          stepping = true;
          var steps = 0;
          var step = function () {
            var at = s.scrollTop;
            if (at < 2) {
              s.scrollTop = Math.min(Math.round(s.clientHeight / 2), Math.max(0, s.scrollHeight - s.clientHeight));
              setTimeout(function () {
                s.scrollTop = 0;
                setTimeout(function () { try { scan(); } catch (e) {} stepping = false; }, 300);
              }, 250);
              return;
            }
            s.scrollTop = Math.max(0, at - Math.round(s.clientHeight * 0.7));
            setTimeout(function () {
              try { scan(); } catch (e) {}
              if (++steps < 6) step();
              else stepping = false;
            }, 300);
          };
          step();
          return 'stepping';
        }
        // The pictures Hydra already keeps (#messenger-pictures): not
        // fetched again by this page.
        case 'have': {
          var urls = a.urls || [];
          for (var i = 0; i < urls.length && i < 4000; ++i) pic_kept[String(urls[i])] = 1;
          pic_queue = pic_queue.filter(function (u) { return !pic_kept[u]; });
          pic_ready = true;
          pic_pump();
          return 'kept ' + Math.min(urls.length, 4000);
        }
        case 'structure': {
          structure_on = String(a.thread || '');
          if (structure_on) scan();
          return structure_on ? 'structure ' + structure_on : 'off';
        }
        case 'photos_full': {
          full_photos = String(a.thread || '');
          // Already on disk: not drawn into a canvas and sent again.
          var kept = a.kept || [];
          for (var k = 0; k < kept.length && k < 20000; ++k) {
            var name = String(kept[k]);
            sent_full[name] = 1;
          }
          if (full_photos) scan();
          return full_photos ? 'full ' + full_photos : 'off';
        }
        case 'newest': {
          var s2 = scroller();
          if (!s2) return 'no scroller';
          s2.scrollTop = s2.scrollHeight;
          return 'scrolled';
        }
        // What is there to see, for the log when nothing is read.
        case 'shows': {
          var l = document.querySelector('[role="log"]');
          send({ kind: 'shows', ready: document.readyState, hidden: document.hidden, log: !!l,
                 rows: l ? l.querySelectorAll('[data-message-id]').length : 0,
                 busy: document.querySelectorAll('[role="progressbar"], [aria-busy="true"]').length });
          return 'said';
        }
        case 'scan':
          last = {};
          said_writable = '';
          scan();
          return 'scanned';
        // Back to the conversation list, closing the open conversation, so
        // nothing arriving in it is marked seen while nobody looks.
        case 'list':
          if (!thread_of(location.pathname)) return 'here';
          location.assign('/messages/t/');
          return 'listing';
        case 'send':
          return send_text(String(a.thread || ''), String(a.text || ''), String(a.nonce || ''));
      }
      return 'unknown';
    }
  };

  // Injected at document creation, before there is a root element: the
  // document itself is the node to watch.
  new MutationObserver(soon).observe(document,
    { subtree: true, childList: true, characterData: true });
  var start = function () {
    if (!window.hydraChannel) return setTimeout(start, 50);
    window.hydraChannel(function (objs) {
      bridge = objs.hydraSiteApp;
      send({ kind: 'hello', at: location.pathname });
      flush();
      soon();
    });
  };
  start();
})();
)JS";

// "Active now", "Active 9m ago": what Messenger prints of a person's
// presence, in the list and over a conversation.
bool is_presence(const QString &text) {
	static const QRegularExpression presence(QStringLiteral("^active (now|\\d+\\s*\\w+ ago)$"),
	                                         QRegularExpression::CaseInsensitiveOption);
	return presence.match(text.trimmed()).hasMatch();
}

QString field(const QJsonObject &o, const char *key, int max = 300) {
	return o.value(QLatin1String(key)).toString().left(max);
}

}  // namespace

messenger_app::messenger_app(message_store *store, const QUrl &base, QObject *parent)
  : site_app(store, parent), m_base(base) {
	// A conversation is in the order its lines were written, so stretches
	// read apart are put in order by their times (message_store).
	if (store) {
		store->set_time_ordered(id(), true);
		store->set_id_times(id(), &messenger_app::time_of);
	}
}

message_store::id_time messenger_app::time_of(const site_line &line) {
	static const QRegularExpression gone(QStringLiteral("\\b(?:deleted|unsent|removed) a message\\b"),
	                                     QRegularExpression::CaseInsensitiveOption);
	if (line.text.size() < 120 && gone.match(line.text).hasMatch())
		return {};
	return sent_at(line.id);
}

message_store::id_time messenger_app::sent_at(const QString &id) {
	qsizetype from = id.size();
	while (from > 0 && id.at(from - 1) >= QLatin1Char('0') && id.at(from - 1) <= QLatin1Char('9'))
		--from;
	const qsizetype digits = id.size() - from;
	if ((digits != 19 && digits != 16) || (from > 0 && id.at(from - 1) != QLatin1Char('.')))
		return {};
	const quint64 number = QStringView(id).mid(from).toULongLong() * (digits == 16 ? 1000 : 1);
	// To the second, as it is kept and told.
	const qint64 seconds = qint64(number >> 22) / 1000;
	// Facebook's chat is from 2008, and nothing has been sent tomorrow.
	if (seconds < 1199145600 || seconds > QDateTime::currentSecsSinceEpoch() + 86400)
		return {};
	return { QDateTime::fromSecsSinceEpoch(seconds), digits == 16 };
}

QString messenger_app::kept_summary(const QString &thread) const {
	const QList<site_line> lines = store()->lines(id(), thread);
	int stretches = 0;
	QString oldest;
	for (int i = 0; i < lines.size(); ++i) {
		const site_line &l = lines.at(i);
		if (i == 0 || l.after.isEmpty() || l.after != lines.at(i - 1).id)
			++stretches;
		if (oldest.isEmpty() && l.when.valid())
			oldest = l.when.when.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm"));
	}
	return QStringLiteral("%1 lines, %2 stretches, oldest %3")
	  .arg(lines.size()).arg(stretches).arg(oldest.isEmpty() ? QStringLiteral("unknown") : oldest);
}

bool messenger_app::picture_allowed(const QUrl &url) const {
	if (!url.isValid() || !url.userInfo().isEmpty())
		return false;
	const QString host = url.host().toLower();
	if (url.scheme() == QLatin1String("https") &&
	    (host == QLatin1String("fbcdn.net") || host.endsWith(QLatin1String(".fbcdn.net"))))
		return true;
	// The site's own address: the stand-in a suite serves.
	return url.scheme() == m_base.scheme() && host == m_base.host().toLower() &&
	       url.port() == m_base.port();
}

QUrl messenger_app::start_url() const {
	return m_base.resolved(QUrl(QStringLiteral("/messages/t/")));
}

bool messenger_app::owns(const QUrl &url) const {
	const QString host = url.host().toLower(), base = m_base.host().toLower();
	QString domain = base;
	if (domain.startsWith(QLatin1String("www.")))
		domain = domain.mid(4);
	const bool ours = host == base || host == domain ||
	                  host.endsWith(QLatin1Char('.') + domain) ||
	                  // messenger.com is the same conversations, where facebook.com is
	                  (domain == QLatin1String("facebook.com") &&
	                   (host == QLatin1String("messenger.com") ||
	                    host.endsWith(QLatin1String(".messenger.com"))));
	if (!ours)
		return false;
	// A login or a checkpoint is the site asking for the person.
	const QString path = url.path();
	return !path.startsWith(QLatin1String("/login")) &&
	       !path.startsWith(QLatin1String("/checkpoint"));
}

bool messenger_app::list_photo(const QString &thread, const QString &line, const QJsonObject &entry) {
	const QString key = entry.value(QLatin1String("video")).toBool() ? QStringLiteral("videos")
	                                                                  : QStringLiteral("photos");
	const QJsonValue have = store()->line_extra(id(), thread, line, key);
	QJsonArray list = have.toArray();
	const int n = entry.value(QLatin1String("n")).toInt();
	bool had = false;
	for (int i = 0; i < list.size(); ++i)
		if (list.at(i).toObject().value(QLatin1String("n")).toInt() == n) {
			list[i] = entry;
			had = true;
		}
	if (!had)
		list.append(entry);
	return store()->set_line_extra(id(), thread, line, key, list);
}

QJsonArray messenger_app::full_photos_kept(const QString &thread) const {
	QJsonArray kept;
	const QDir dir(m_photo_dir.isEmpty() ? photo_dir() : m_photo_dir);
	for (const site_line &l : store()->lines(id(), thread)) {
		for (const char *key : { "photos", "videos" }) {
			for (const QJsonValue &v : l.extra.value(QLatin1String(key)).toArray()) {
				const QJsonObject o = v.toObject();
				const QString file = o.value(QLatin1String("file")).toString();
				if (!file.isEmpty() && QFile::exists(dir.filePath(file)))
					kept.append(l.id + (key[0] == 'v' ? QStringLiteral("#v") : QStringLiteral("#")) +
					            QString::number(o.value(QLatin1String("n")).toInt()));
			}
		}
	}
	return kept;
}

QString messenger_app::photo_dir() {
	return QDir(data_dirs::data())
	    .filePath(QStringLiteral("site-app-photos"));
}

QString messenger_app::capture_source() const {
	return QString::fromUtf8(k_site_typing) + QString::fromUtf8(k_capture);
}

int messenger_app::diet() const {
	// Text is all that is read. Avatars, stickers' artwork, photos and the
	// call sounds are the bulk of what the page fetches; emoji survive as
	// their alt text, which the image is not needed for.
	return web_view_backend::diet_images | web_view_backend::diet_fonts |
	       web_view_backend::diet_media;
}

messenger_app::label_reading messenger_app::read_label(const QString &label) {
	label_reading out;
	QString s = label;
	for (QChar &c : s)
		if (c == QChar(0x202F) || c == QChar(0x00A0))
			c = QLatin1Char(' ');
	static const QRegularExpression re(
	  QStringLiteral("(?:^|[,.]\\s*)Message sent (?:at |on )?(.+?) by (.+?):\\s?"),
	  QRegularExpression::CaseInsensitiveOption);
	// The other form the page writes (measured 2026-12-12): "At 9:41 PM,
	// Anna: hello". Within the week it says "At Sunday 5:34pm, Anna:", and
	// before it "At December 9, 2026, 4:07 PM, Anna:" (the shape recording
	// of 2026-12-14: 326 of 400 lines). The date's own commas are not the
	// sender's, so the time is read up to its clock first: without that the
	// year was the time and "4" the sender.
	static const QRegularExpression at_clock(
	  QStringLiteral("^(?:[^,]*,\\s*)?At (.+?\\d{1,2}:\\d{2}(?:\\s*[ap]m)?), ([^:,]+?):\\s?"),
	  QRegularExpression::CaseInsensitiveOption);
	static const QRegularExpression at(QStringLiteral("^(?:[^,]*,\\s*)?At (.+?), ([^:,]+?):\\s?"),
	                                   QRegularExpression::CaseInsensitiveOption);
	auto m = re.match(s);
	if (!m.hasMatch())
		m = at_clock.match(s);
	if (!m.hasMatch())
		m = at.match(s);
	if (!m.hasMatch())
		return out;
	out.when   = m.captured(1).trimmed();
	out.sender = m.captured(2).trimmed();
	out.said   = s.mid(m.capturedEnd(0)).trimmed();
	return out;
}

QString messenger_app::thread_of(const QUrl &url) {
	static const QRegularExpression re(QStringLiteral("/(?:messages/)?t/([^/?#]+)"));
	const auto m = re.match(url.path());
	return m.hasMatch() ? m.captured(1) : QString();
}

QUrl messenger_app::address(const QString &thread) const {
	const QString path = (encrypted(thread) ? QStringLiteral("/messages/e2ee/t/")
	                                        : QStringLiteral("/messages/t/")) +
	                     QString::fromUtf8(QUrl::toPercentEncoding(thread)) + QLatin1Char('/');
	return start_url().resolved(QUrl(path));
}

void messenger_app::take(const QJsonObject &record, const QDateTime &read_at) {
	const QString kind = record.value(QLatin1String("kind")).toString();
	if (kind == QLatin1String("threads")) {
		QList<site_thread> threads;
		for (const QJsonValue &v : record.value(QLatin1String("items")).toArray()) {
			const QJsonObject o = v.toObject();
			site_thread t;
			t.id      = field(o, "id");
			t.title   = field(o, "title");
			// A presence line is never a name, whatever a page sends; an
			// empty title keeps the one already known (message_store).
			if (is_presence(t.title))
				t.title.clear();
			t.snippet = field(o, "snippet");
			t.last    = site_time::resolve(field(o, "time", 60), read_at);
			t.unread  = o.value(QLatin1String("unread")).toBool();
			t.active  = o.value(QLatin1String("active")).toBool();
			// Only the site's own image server: anything else a page put in
			// the field is not fetched (#messenger-pictures).
			const QUrl pic(field(o, "picture", 2000));
			if (picture_allowed(pic))
				t.picture = pic.toString();
			if (t.id.isEmpty())
				continue;
			if (o.value(QLatin1String("e2ee")).toBool())
				m_encrypted.insert(t.id);
			else
				m_encrypted.remove(t.id);
			threads << t;
		}
		// **Unread is what the list shows now** (holder, 2026-12-13: "the
		// unread messages don't seem to be correctly handled"). A
		// conversation kept its unread mark from the last reading it was
		// listed in, and one further down, which the page no longer draws,
		// never lost it: seven were marked where the page's list showed none,
		// five of them last active weeks or months before. A reading of a
		// drawn list -- five rows or more, so a page half drawn clears
		// nothing -- takes the mark off every conversation it does not show.
		if (threads.size() >= 5) {
			QSet<QString> listed;
			for (const site_thread &t : threads)
				listed.insert(t.id);
			for (const site_thread &known : store()->threads(id()))
				if (known.unread && !listed.contains(known.id)) {
					site_thread cleared;
					cleared.id = known.id;
					cleared.unread = false;
					threads << cleared;
				}
		}
		store()->take_threads(id(), threads);
	} else if (kind == QLatin1String("lines")) {
		// Copies misfiled by builds before the capture knew better are
		// taken out of the conversations they were wrongly put in, once,
		// and before anything is filtered against them.
		if (!m_repaired) {
			m_repaired = true;
			store()->drop_misfiled(id());
		}
		const QString thread = field(record, "thread");
		QList<site_line> lines;
		for (const QJsonValue &v : record.value(QLatin1String("items")).toArray()) {
			const QJsonObject o = v.toObject();
			site_line l;
			l.id   = field(o, "id");
			l.text = field(o, "text", message_store::k_text_max);
			// **How many photos the message holds**, from the page's heading
			// ("Madelene sent 6 photos"), read before the heading goes as a
			// name: Messenger draws four tiles and puts the rest behind its
			// own viewer (holder, 2026-12-15: "the 6 photos she just sent are
			// only 4").
			static const QRegularExpression sent_n(QStringLiteral("\\bsent (\\d{1,3}) (photos|videos|attachments)\\b"));
			if (const QRegularExpressionMatch m = sent_n.match(l.text); m.hasMatch())
				l.extra.insert(QStringLiteral("photo_count"), m.captured(1).toInt());
			const label_reading r = read_label(field(o, "label", 600));
			l.sender   = r.sender;
			// **What the label quotes is the message; what comes before it in
			// the element is heading** (holder, 2026-12-13): the sender's name
			// over a group's run, or "Anna replied to you" and the message it
			// quotes. A name alone goes; a reply's heading is kept apart, to
			// be drawn over the message as the app draws it.
			const QString said = r.said.trimmed();
			// **The words the label quotes, by line**: the capture keeps the
			// page's line breaks now, and a label may flatten them, so the
			// message is the last lines whose letters, whitespace aside,
			// are the label's -- and what is above them the heading.
			QString tail;
			if (!said.isEmpty() && l.text.contains(QLatin1Char('\n'))) {
				static const QRegularExpression space(QStringLiteral("\\s+"));
				const QString want = QString(said).remove(space);
				const QStringList rows = l.text.split(QLatin1Char('\n'));
				for (int k = 1; k < rows.size(); ++k) {
					const QString rest = rows.mid(k).join(QLatin1Char('\n'));
					if (QString(rest).remove(space) == want) {
						tail = rest;
						break;
					}
				}
			} else if (!said.isEmpty() && l.text.size() > said.size() && l.text.endsWith(said)) {
				tail = said;
			}
			if (!tail.isEmpty()) {
				const QString head = l.text.left(l.text.size() - tail.size()).simplified();
				const QString first = r.sender.section(QLatin1Char(' '), 0, 0);
				if (!r.sender.isEmpty() &&
				    (head.startsWith(r.sender) || (!first.isEmpty() && head.startsWith(first)) ||
				     head.startsWith(QLatin1String("You "), Qt::CaseInsensitive))) {
					// A heading of names alone goes -- the first name and the
					// whole one, as the page prints both -- and only one that
					// says what it is is kept: a reply's, a forward's.
					static const QRegularExpression says(QStringLiteral("\\b(?:replied|forwarded)\\b"),
					                                     QRegularExpression::CaseInsensitiveOption);
					if (head != r.sender && head != first && says.match(head).hasMatch()) {
						// The page's parts run together: "replied to youline 31".
						static const QRegularExpression to_you(QStringLiteral("(replied to (?:you|yourself))(?=[^\\s:])"),
						                                       QRegularExpression::CaseInsensitiveOption);
						static const QRegularExpression original(QStringLiteral("\\s*Original message:\\s*"));
						// From the heading's own lines: "replied to you" and the
						// quote under it are a heading and what it is about.
						static const QRegularExpression replied_line(QStringLiteral("(replied to [^\\n]*)\\n+"),
						                                             QRegularExpression::CaseInsensitiveOption);
						QString context = l.text.left(l.text.size() - tail.size()).trimmed();
						context.replace(replied_line, QStringLiteral("\\1: "));
						context = context.simplified();
						context.replace(original, QStringLiteral(": "));
						context.replace(to_you, QStringLiteral("\\1: "));
						l.extra.insert(QStringLiteral("context"), context.left(message_store::k_field_max));
					}
					l.text = tail;
				}
			}
			l.text     = messenger_cards::without_name(l.text, r.sender, r.said);
			l.outgoing = field(o, "side") == QLatin1String("right") ||
			             r.sender.compare(QLatin1String("You"), Qt::CaseInsensitive) == 0;
			// **The line's own clock on the day break's date.** The label
			// says "7:36 AM"; the break above it says which day that was.
			// A line with no label of its own gets the break's day only.
			const site_time::stamp brk = site_time::resolve(field(o, "brk", 60), read_at);
			const site_time::stamp own = site_time::resolve(r.when, read_at);
			static const QRegularExpression bare(QStringLiteral("^\\d{1,2}:\\d{2}"));
			if (own.valid() && own.how == site_time::precision::minute &&
			    bare.match(r.when).hasMatch() && brk.valid()) {
				l.when.when = QDateTime(brk.when.date(), own.when.time(), read_at.timeZone());
				l.when.how  = site_time::precision::minute;
			} else if (own.valid() && bare.match(r.when).hasMatch()) {
				// **A clock with its day break scrolled out of the list.** The
				// virtualised list keeps a dozen lines, so the break above a
				// line is often not in the DOM; "11:30 PM" alone would then be
				// read as today, at minute precision, and never corrected.
				// Kept as rough instead, so a later screenful that shows the
				// break replaces it (site_time::better).
				l.when     = own;
				l.when.how = site_time::precision::rough;
			} else if (own.valid()) {
				l.when = own;
			} else if (brk.valid()) {
				l.when.when = QDateTime(brk.when.date(), QTime(0, 0), read_at.timeZone());
				l.when.how  = site_time::precision::day;
			}
			// Its links, as the page holds them: what a shared video's card
			// points at, kept to be opened (#messenger-links).
			{
				QJsonArray links;
				for (const QJsonValue &lv : o.value(QLatin1String("links")).toArray()) {
					const QUrl u(lv.toString().left(2000));
					if (u.isValid() && (u.scheme() == QLatin1String("https") || u.scheme() == QLatin1String("http")) &&
					    links.size() < 8)
						links.append(u.toString());
				}
				if (!links.isEmpty())
					l.extra.insert(QStringLiteral("links"), links);
			}
			// Messenger said under it that it could not send it.
			if (o.value(QLatin1String("failed")).toBool())
				l.extra.insert(QStringLiteral("failed"), true);
			if (o.value(QLatin1String("edited")).toBool())
				l.extra.insert(QStringLiteral("edited"), true);
			// Its art, by address -- only addresses a picture may be fetched
			// from -- and the size the page drew it (#messenger-art).
			QJsonArray art;
			for (const QJsonValue &av : o.value(QLatin1String("art")).toArray()) {
				const QJsonObject a = av.toObject();
				const QUrl at(field(a, "src", 2000));
				const int w = qBound(0, a.value(QLatin1String("w")).toInt(), 2000);
				const int h = qBound(0, a.value(QLatin1String("h")).toInt(), 2000);
				if (!picture_allowed(at) || w < 48 || h < 48 || art.size() >= 2)
					continue;
				art.append(QJsonObject{ { QStringLiteral("src"), at.toString() },
				                        { QStringLiteral("w"), w }, { QStringLiteral("h"), h },
				                        { QStringLiteral("alt"), field(a, "alt") } });
			}
			if (!art.isEmpty())
				l.extra.insert(QStringLiteral("art"), art);
			// Its reactions, as the emoji and how many (#messenger-art).
			QJsonArray reactions;
			for (const QJsonValue &rv : o.value(QLatin1String("reactions")).toArray()) {
				const QJsonObject rx = rv.toObject();
				const QString e = field(rx, "e", 16);
				const int n = qBound(1, rx.value(QLatin1String("n")).toInt(), 9999);
				if (!e.isEmpty() && reactions.size() < 8)
					reactions.append(QJsonObject{ { QStringLiteral("e"), e }, { QStringLiteral("n"), n } });
			}
			if (!reactions.isEmpty())
				l.extra.insert(QStringLiteral("reactions"), reactions);
			// The sender's small picture beside it (#messenger-pictures).
			const QJsonObject face = o.value(QLatin1String("face")).toObject();
			const QUrl face_at(field(face, "src", 2000));
			if (picture_allowed(face_at))
				l.extra.insert(QStringLiteral("face"), face_at.toString());
			l.first_seen = read_at;
			// **Not a line another conversation already holds**: Messenger's
			// ids are unique across conversations, so one arriving here was
			// read from a page still drawing the conversation before
			// (#messenger-misfiled). The capture refuses such a screenful;
			// this keeps the store right whatever reaches it.
			if (!l.id.isEmpty() && store()->thread_holding(id(), l.id, thread).isEmpty())
				lines << l;
		}
		// A line whose label the reading could not parse has no sender
		// and at best its day break's date: said, so a page that changed
		// its labels again shows in the log rather than in wrong times.
		int unlabelled = 0;
		for (const site_line &l : std::as_const(lines))
			unlabelled += l.sender.isEmpty();
		if (unlabelled)
			qDebug("messenger: %s: %d of %lld lines read with no label giving their sender and time",
			       qPrintable(thread), unlabelled, qint64(lines.size()));
		store()->take_lines(id(), thread, lines);
		QStringList ids;
		for (const site_line &l : std::as_const(lines)) {
			ids << l.id;
			const QList<QJsonObject> waiting = m_waiting_photos.take(thread + QLatin1Char('|') + l.id);
			for (const QJsonObject &entry : waiting)
				list_photo(thread, l.id, entry);
		}
		emit lines_read(thread, ids);
	} else if (kind == QLatin1String("shows")) {
		// Counts and states: never a word of the page's.
		qInfo("messenger: the page is %s%s, with %s; %d things loading",
		      qPrintable(record.value(QLatin1String("ready")).toString().left(20)),
		      record.value(QLatin1String("hidden")).toBool() ? " and hidden" : "",
		      record.value(QLatin1String("log")).toBool()
		        ? qPrintable(QStringLiteral("a message list of %1").arg(record.value(QLatin1String("rows")).toInt()))
		        : "no message list",
		      record.value(QLatin1String("busy")).toInt());
	} else if (kind == QLatin1String("opening")) {
		// The conversation's opening card, drawn above its first message:
		// the page's own word that the history starts here.
		const QString thread = field(record, "thread");
		QStringList said;
		for (const QJsonValue &v : record.value(QLatin1String("lines")).toArray())
			if (said.size() < 12)
				said << v.toString().left(300);
		if (thread.isEmpty())
			return;
		// **Only a card naming this conversation**: the page can draw one
		// conversation while its address still names another, and a card
		// read then is the other's (try_site_app found Ben's kept for Ana).
		// The card's name is the conversation's title, as the list gives it.
		const QString title = store()->thread(id(), thread).title;
		if (!title.isEmpty() && !said.contains(title)) {
			qInfo("messenger: %s: an opening card naming another conversation, not kept", qPrintable(thread));
			return;
		}
		store()->mark_start(id(), thread, QStringLiteral("page"), said);
		qInfo("messenger: %s: the page drew the conversation's opening (%lld lines)",
		      qPrintable(thread), qlonglong(said.size()));
		emit opening_seen(thread);
	} else if (kind == QLatin1String("hello")) {
		// Where the page that began is: the view's own address may still be
		// the one it is leaving (try_site_app, at load 50: a conversation told
		// to open again, and loaded twice, for a page that was already there).
		emit page_started(QStringLiteral("/") + field(record, "at", 2000).section(QLatin1Char('/'), 1));
	} else if (kind == QLatin1String("picture")) {
		// A picture the page fetched with its own session: one on the
		// site's own host, which answers no ask without it.
		const QUrl at(field(record, "url", 2000));
		const QString data = record.value(QLatin1String("data")).toString();
		const qsizetype comma = data.indexOf(QLatin1Char(','));
		if (!picture_allowed(at) || !data.startsWith(QLatin1String("data:image/")) || comma < 0 ||
		    data.size() > 450000)
			return;
		const QImage image = QImage::fromData(QByteArray::fromBase64(data.mid(comma + 1).toLatin1()));
		if (image.isNull() || qint64(image.width()) * image.height() > 4096ll * 4096)
			return;
		emit picture(at, image);
	} else if (kind == QLatin1String("looks")) {
		looks l;
		l.presence = field(record, "presence", 60);
		const QColor colour = QColor::fromString(field(record, "colour", 40));
		if (colour.isValid())
			l.colour = colour;
		const QUrl bg(field(record, "background", 2000));
		if (picture_allowed(bg))
			l.background = bg;
		const QString thread = field(record, "thread");
		const QString seen = field(record, "seen", 300);
		// **Found once is found** (the 0.72-038 trial: forty-one looks at one
		// conversation, "none" and the picture in turn). A look before the
		// theme is drawn, or after the page was loaded anew, does not take
		// back what another one found.
		const looks before = m_looks.value(thread);
		if (bg.isEmpty() && !before.background.isEmpty()) {
			l.background = before.background;
			m_looks.insert(thread, l);
			emit looks_changed(thread);
			return;
		}
		if (!bg.isEmpty() && l.background == before.background && m_looks.contains(thread) &&
		    !l.background.isEmpty()) {
			m_looks.insert(thread, l);
			emit looks_changed(thread);
			return;   // said when it was found
		}
		if (bg.isEmpty() && !seen.isEmpty())
			qInfo("messenger: looks of %s: no background picture; behind the log, by kind: %s",
			      qPrintable(thread), qPrintable(seen));
		qInfo("messenger: looks of %s: background %s", qPrintable(thread),
		      bg.isEmpty() ? "none found"
		      : l.background.isEmpty() ? qPrintable(QStringLiteral("refused, from ") + bg.host())
		                               : qPrintable(QStringLiteral("from ") + bg.host()));
		if (!thread.isEmpty()) {
			m_looks.insert(thread, l);
			emit looks_changed(thread);
		}
	} else if (kind == QLatin1String("photo")) {
		const QString line = field(record, "id");
		const int n = record.value(QLatin1String("n")).toInt();
		const QString data = record.value(QLatin1String("data")).toString();
		static const QString prefix = QStringLiteral("data:image/jpeg;base64,");
		if (line.isEmpty() || n < 0 || !data.startsWith(prefix))
			return;
		QImage image;
		if (!image.loadFromData(QByteArray::fromBase64(data.mid(prefix.size()).toLatin1()), "JPEG") ||
		    image.width() > 480 || image.height() > 480)
			return;
		// In memory only: the store is sealed and saved whole, and photos
		// would make it large; read again, they come again.
		const QString key = field(record, "thread") + QLatin1Char('|') + line;
		if (!m_photos.contains(key) && m_photos.size() >= k_photos_max)
			m_photos.erase(m_photos.begin());
		QList<QImage> &list = m_photos[key];
		while (list.size() <= n)
			list << QImage();
		list[n] = image;
		emit photo(field(record, "thread"), line);
	} else if (kind == QLatin1String("media_part")) {
		// **A photo or video, its own bytes, whatever its size** (holder,
		// 2026-12-14: "no arbitrary limits"). Written as it comes, piece
		// after piece, to a ".part" beside the conversation's other files,
		// and named for its line only when whole. A piece out of order, or
		// one from a reading started over, throws the part away. The line's
		// id and the conversation's become file names, so only as names.
		static const QRegularExpression unsafe(QStringLiteral("[^A-Za-z0-9._-]"));
		const QString thread = field(record, "thread");
		const QString line = field(record, "id");
		const bool video = field(record, "what") == QLatin1String("video");
		const int n = record.value(QLatin1String("n")).toInt(-1);
		const qint64 at = qint64(record.value(QLatin1String("at")).toDouble(-1));
		const qint64 total = qint64(record.value(QLatin1String("total")).toDouble(-1));
		const QString type = field(record, "type", 40);
		const QString thread_name = QString(thread).replace(unsafe, QStringLiteral("_"));
		const QString line_name = QString(line).replace(unsafe, QStringLiteral("_"));
		if (thread_name.isEmpty() || line_name.isEmpty() || thread_name.startsWith(QLatin1Char('.')) ||
		    n < 0 || at < 0 || total <= 0 || m_photo_dir.isEmpty())
			return;
		const QByteArray bytes = QByteArray::fromBase64(record.value(QLatin1String("data")).toString().toLatin1());
		if (bytes.isEmpty() || at + bytes.size() > total)
			return;
		QDir dir(m_photo_dir);
		if (!dir.mkpath(thread_name))
			return;
		QFile::setPermissions(m_photo_dir, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
		static const QList<QPair<QLatin1String, QLatin1String>> exts{
			{ QLatin1String("jpeg"), QLatin1String("jpg") }, { QLatin1String("png"), QLatin1String("png") },
			{ QLatin1String("webp"), QLatin1String("webp") }, { QLatin1String("gif"), QLatin1String("gif") },
			{ QLatin1String("avif"), QLatin1String("avif") }, { QLatin1String("heic"), QLatin1String("heic") },
			{ QLatin1String("webm"), QLatin1String("webm") }, { QLatin1String("mp4"), QLatin1String("mp4") },
			{ QLatin1String("quicktime"), QLatin1String("mov") } };
		QString ext = video ? QStringLiteral("mp4") : QStringLiteral("jpg");
		for (const auto &e : exts)
			if (type.contains(e.first))
				ext = e.second;
		const QString name = thread_name + QLatin1Char('/') + line_name +
		                     (video ? QStringLiteral("-v") : QStringLiteral("-")) +
		                     QString::number(n) + QLatin1Char('.') + ext;
		QFile part(dir.filePath(name + QStringLiteral(".part")));
		if (at == 0)
			part.remove();
		if (part.size() != at) {
			part.remove();
			return;
		}
		if (!part.open(QIODevice::Append) || part.write(bytes) != bytes.size())
			return;
		part.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
		part.close();
		if (at + bytes.size() < total)
			return;
		QFile::remove(dir.filePath(name));
		if (!QFile::rename(dir.filePath(name + QStringLiteral(".part")), dir.filePath(name)))
			return;
		QJsonObject entry{ { QStringLiteral("n"), n }, { QStringLiteral("file"), name },
		                   { QStringLiteral("bytes"), double(total) } };
		if (video) {
			entry.insert(QStringLiteral("video"), true);
			qInfo("messenger: video written, %s (%lld bytes)", qPrintable(name), total);
		} else {
			const QSize size = QImageReader(dir.filePath(name)).size();
			entry.insert(QStringLiteral("w"), size.width());
			entry.insert(QStringLiteral("h"), size.height());
			qInfo("messenger: photo written, %s (%dx%d, %lld bytes)", qPrintable(name),
			      size.width(), size.height(), total);
		}
		// The capture sends a line's files before the line itself, so one
		// whose line is not kept yet waits for it (the `lines` record).
		if (!list_photo(thread, line, entry))
			m_waiting_photos[thread + QLatin1Char('|') + line].append(entry);
	} else if (kind == QLatin1String("viewer")) {
		// What a walk through Facebook's viewer brought, for the photos the
		// page draws no tile for.
		qInfo("messenger: %s, line %s: Facebook's viewer for the photos past the tiles: %d more, of %d "
		      "in the message (%s)",
		      qPrintable(field(record, "thread")), qPrintable(field(record, "id", 300)),
		      record.value(QLatin1String("got")).toInt(), record.value(QLatin1String("want")).toInt(),
		      qPrintable(field(record, "why", 60)));
	} else if (kind == QLatin1String("structure")) {
		// The page's shape, its words masked by the capture: one line a
		// message, beside the conversation's photos (#site-app-export).
		static const QRegularExpression unsafe(QStringLiteral("[^A-Za-z0-9._-]"));
		const QString thread_name = field(record, "thread").replace(unsafe, QStringLiteral("_"));
		if (thread_name.isEmpty() || thread_name.startsWith(QLatin1Char('.')) || m_photo_dir.isEmpty())
			return;
		QDir dir(m_photo_dir);
		if (!dir.mkpath(thread_name))
			return;
		QFile out(dir.filePath(thread_name + QStringLiteral("/structure.jsonl")));
		if (out.size() > 20 * 1024 * 1024 || !out.open(QIODevice::Append))
			return;
		out.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
		QJsonObject line{ { QStringLiteral("id"), field(record, "id") },
		                  { QStringLiteral("row"), record.value(QLatin1String("row")) } };
		out.write(QJsonDocument(line).toJson(QJsonDocument::Compact) + '\n');
	} else if (kind == QLatin1String("sent")) {
		emit sent(field(record, "nonce", 64), record.value(QLatin1String("ok")).toBool(),
		          field(record, "why", 100));
	} else if (kind == QLatin1String("composer")) {
		const QString thread = field(record, "thread");
		const bool w = record.value(QLatin1String("writable")).toBool();
		// The address it is open at says too: a conversation reached other
		// than from the list -- the self-chat's Continue leads to a new
		// encrypted one (2026-12-04) -- is opened again at that address.
		if (!thread.isEmpty() && record.value(QLatin1String("e2ee")).toBool())
			m_encrypted.insert(thread);
		if (!thread.isEmpty() && m_writable.value(thread, true) != w) {
			m_writable.insert(thread, w);
			emit writable_changed(thread, w);
		}
	} else if (kind == QLatin1String("prompt")) {
		emit prompt(record.value(QLatin1String("open")).toBool(), field(record, "text"));
	}
}
