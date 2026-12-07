#include "ad_probe.h"

#include "filter_list.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace {

// **What it looks for, and why each is there.**
//
// Players first, because a player that says it is in an ad is the one
// finding that is not a guess. Each names its state in its own classes:
// YouTube's `ad-showing` and `ad-interrupting` while one plays, and
// `ad-created` alone when one has been set up for the video -- measured on the
// second video of a session, where the holder saw a pre-roll and that was the
// only class present -- Video.js's
// `vjs-ad-playing`, JW Player's `jw-flag-ads`. Google's IMA SDK, which most
// other players use for video ads, draws into a container of its own, and a
// visible one means an ad is up.
//
// Elements by name, where an id or class TOKEN is an ad word. Tokens, split on
// `-` and `_`, rather than substrings: `ad` as a substring is in `header`,
// `shadow`, `download` and `read-more`, and a probe that finds an ad in every
// page's header is one nobody reads twice. Visible and at least 20 pixels each
// way, and only the outermost of a nested run, since an ad wrapper and its
// three inner divs are one ad.
//
// Frames from hosts that serve ads, by name. A short list of the ones that
// carry most display advertising, not a filter list: this answers "is there
// one", and the subscriptions answer "block it".
//
// Labels: short visible text that says what it is -- "Ad", "Sponsored",
// "Skip ad", and the same in the languages this browser's holder reads.
// Matched whole, so "Ads" is a label and "Adsorption" is not.
const char *k_script = R"JS(
(function () {
	var out = { players: [], elements: [], frames: [], labels: [] };
	var MAX_NODES = 20000, MAX_EACH = 12;
	var seen = 0;
	var visible = function (el) {
		try {
			var r = el.getBoundingClientRect();
			if (r.width < 2 || r.height < 2) return null;
			var s = window.getComputedStyle(el);
			if (s.display === 'none' || s.visibility === 'hidden' ||
			    parseFloat(s.opacity) === 0) return null;
			return r;
		} catch (e) { return null; }
	};
	var esc = function (t) {
		try { if (window.CSS && CSS.escape) return CSS.escape(t); } catch (e) {}
		return String(t).replace(/[^\w-]/g, '\\$&');
	};
	var classes = function (el) {
		var c = el.getAttribute && el.getAttribute('class');
		return c ? String(c).split(/\s+/).filter(Boolean) : [];
	};
	var selector = function (el) {
		var s = String(el.tagName || '').toLowerCase();
		if (el.id) return s + '#' + esc(el.id);
		var c = classes(el).slice(0, 3);
		for (var i = 0; i < c.length; i++) s += '.' + esc(c[i]);
		return s;
	};
	var size = function (r) { return Math.round(r.width) + 'x' + Math.round(r.height); };

	var players = [
		['youtube',  '#movie_player, .html5-video-player', /^ad-(created|showing|interrupting)$/],
		['video.js', '.video-js',                          /^vjs-ad-(playing|loading)$/],
		['jwplayer', '.jwplayer, .jw-wrapper',             /^jw-flag-ads(-.*)?$/]
	];
	var is_player = [];
	for (var p = 0; p < players.length; p++) {
		var found = [];
		try { found = document.querySelectorAll(players[p][1]); } catch (e) {}
		for (var j = 0; j < found.length && out.players.length < MAX_EACH; j++) {
			is_player.push(found[j]);
			var hits = classes(found[j]).filter(function (c) {
				return players[p][2].test(c);
			});
			if (hits.length)
				out.players.push({ kind: players[p][0], at: selector(found[j]),
				                   state: hits.join(' ') });
		}
	}
	var ima = [];
	try { ima = document.querySelectorAll('.ima-ad-container, [id^="ima-ad"]'); } catch (e) {}
	for (var k = 0; k < ima.length && out.players.length < MAX_EACH; k++) {
		var ir = visible(ima[k]);
		if (ir && ima[k].children.length)
			out.players.push({ kind: 'ima', at: selector(ima[k]),
			                   state: 'ad container visible, ' + size(ir) });
	}

	var words = { ad: 1, ads: 1, advert: 1, adverts: 1, advertisement: 1,
	              advertising: 1, sponsor: 1, sponsored: 1, adslot: 1,
	              adunit: 1, adsbygoogle: 1, adbox: 1, adbanner: 1,
	              banner_ad: 1, dfp: 1, annons: 1, reklam: 1 };
	var ad_named = function (el) {
		var names = classes(el);
		if (el.id) names.push(el.id);
		for (var i = 0; i < names.length; i++) {
			var low = String(names[i]).toLowerCase();
			if (words[low]) return names[i];
			var parts = low.split(/[-_]/);
			for (var j = 0; j < parts.length; j++)
				if (words[parts[j]]) return names[i];
		}
		return null;
	};
	var reported = [];
	var inside_reported = function (el) {
		for (var i = 0; i < reported.length; i++)
			if (reported[i] !== el && reported[i].contains(el)) return true;
		return false;
	};
	var all = [];
	try { all = document.querySelectorAll('[class], [id]'); } catch (e) {}
	for (var n = 0; n < all.length && n < MAX_NODES; n++) {
		if (out.elements.length >= MAX_EACH) break;
		var el = all[n];
		// A player's ad classes are its state, read above; as a name they
		// would report the player itself as an ad element.
		if (is_player.indexOf(el) >= 0) continue;
		var why = ad_named(el);
		if (!why || inside_reported(el)) continue;
		var r = visible(el);
		if (!r || r.width < 20 || r.height < 20) continue;
		reported.push(el);
		out.elements.push({ at: selector(el), name: String(why), size: size(r) });
	}
	seen += Math.min(all.length, MAX_NODES);

	var hosts = /(^|\.)(doubleclick\.net|googlesyndication\.com|googleadservices\.com|adservice\.google\.[a-z.]+|amazon-adsystem\.com|adnxs\.com|criteo\.(com|net)|taboola\.com|outbrain\.com|pubmatic\.com|rubiconproject\.com|imasdk\.googleapis\.com|moatads\.com|adsrvr\.org|teads\.tv)$/i;
	var frames = [];
	try { frames = document.querySelectorAll('iframe'); } catch (e) {}
	for (var f = 0; f < frames.length && out.frames.length < MAX_EACH; f++) {
		var host = '';
		try { host = new URL(frames[f].src, location.href).hostname; } catch (e) {}
		if (!host || !hosts.test(host)) continue;
		var fr = visible(frames[f]);
		if (fr) out.frames.push({ host: host, at: selector(frames[f]), size: size(fr) });
	}

	var label = /^(ad|ads|advertisement|sponsored|sponsored content|promoted|skip ads?|ad \d+ of \d+|annons|reklam|anzeige|werbung)\b[\s:\u00b7\u2022\d]*$/i;
	try {
		var walk = document.createTreeWalker(document.body || document,
		                                     NodeFilter.SHOW_TEXT, null, false);
		var t, steps = 0;
		while ((t = walk.nextNode()) && steps++ < MAX_NODES &&
		       out.labels.length < MAX_EACH) {
			var text = String(t.nodeValue || '').replace(/\s+/g, ' ').trim();
			if (!text || text.length > 40 || !label.test(text)) continue;
			var holder = t.parentElement;
			if (!holder || !visible(holder)) continue;
			out.labels.push({ text: text, at: selector(holder) });
		}
	} catch (e) {}

	// **Covers**: something fixed over most of the window -- a sign-up
	// wall, a newsletter box, a "turn off your ad blocker" sheet. Not an
	// ad by name, so none of the above sees one, and it was the one thing
	// the holder's Medium report was about while the report named ten
	// small boxes. Fixed or sticky, visible, taking pointer events, over at
	// least 40 % of the window; the outermost of a nested run. With what it
	// says, briefly, since "Sign up to read" is what tells a cover from a
	// player gone full screen -- and whether the page has locked its own
	// scroll, which hiding the cover alone does not undo.
	out.covers = [];
	try {
		var vw = window.innerWidth || 1, vh = window.innerHeight || 1;
		var share_of = function (r) {
			var w = Math.max(0, Math.min(r.right, vw) - Math.max(r.left, 0));
			var h = Math.max(0, Math.min(r.bottom, vh) - Math.max(r.top, 0));
			return (w * h) / (vw * vh);
		};
		// Something a person sees: a background with some colour in it, a
		// picture, or a backdrop filter. A layer that only passes clicks
		// through is skipped unless it paints -- a grey sheet that lets
		// clicks through is still a grey sheet over the page.
		var painted = function (cs) {
			if (cs.backgroundImage && cs.backgroundImage !== 'none') return true;
			if (cs.backdropFilter && cs.backdropFilter !== 'none') return true;
			var m = /rgba?\(([^)]*)\)/.exec(cs.backgroundColor || '');
			if (!m) return false;
			var p = m[1].split(/[\s,\/]+/).filter(Boolean);
			return p.length < 4 || parseFloat(p[3]) > 0.1;
		};
		var fixed = [];
		var take = function (ce, cs, cr) {
			for (var q = 0; q < fixed.length; q++)
				if (fixed[q] === ce || fixed[q].contains(ce)) return;
			if (out.covers.length >= MAX_EACH) return;
			fixed.push(ce);
			var says = String(ce.innerText || '').replace(/\s+/g, ' ').trim().slice(0, 80);
			out.covers.push({ at: selector(ce), size: size(cr),
			                  share: Math.round(share_of(cr) * 100), z: cs.zIndex, says: says });
		};
		var every = document.body ? document.body.getElementsByTagName('*') : [];
		for (var c = 0; c < every.length && c < MAX_NODES; c++) {
			var ce = every[c], cs = window.getComputedStyle(ce);
			if (cs.position !== 'fixed' && cs.position !== 'sticky') continue;
			if (ce.tagName === 'VIDEO') continue;
			if (cs.pointerEvents === 'none' && !painted(cs)) continue;
			var cr = visible(ce);
			if (!cr || share_of(cr) < 0.4) continue;
			take(ce, cs, cr);
		}
		// **And by what is on top where a person looks.** A wall is often a
		// fixed container with no size of its own -- a portal -- whose
		// children are laid over the page, so the scan above measures an
		// empty box. From five points of the window, up from what is on
		// top: under a fixed ancestor, the outermost positioned element
		// over 40 % is the cover.
		var points = [[0.5, 0.5], [0.25, 0.3], [0.75, 0.3], [0.25, 0.7], [0.75, 0.7]];
		for (var pi = 0; pi < points.length; pi++) {
			var hit = document.elementFromPoint(vw * points[pi][0], vh * points[pi][1]);
			var cand = null, cand_cs = null, cand_r = null, under_fixed = false;
			for (var a = hit; a && a !== document.body && a !== document.documentElement;
			     a = a.parentElement) {
				var acs = window.getComputedStyle(a);
				if (acs.position === 'fixed' || acs.position === 'absolute') {
					var ar = visible(a);
					if (ar && share_of(ar) >= 0.4) { cand = a; cand_cs = acs; cand_r = ar; }
				}
				if (acs.position === 'fixed') { under_fixed = true; break; }
			}
			if (under_fixed && cand && cand.tagName !== 'VIDEO')
				take(cand, cand_cs, cand_r);
		}
		// **When none is found, what is at the centre**, so a report filed
		// over a cover this missed says what it was (#cover-probe): the
		// element on top and its positioned ancestors.
		if (!out.covers.length) {
			var chain = [];
			for (var e2 = document.elementFromPoint(vw / 2, vh / 2);
			     e2 && e2 !== document.documentElement && chain.length < 8; e2 = e2.parentElement) {
				var e2cs = window.getComputedStyle(e2), e2r = e2.getBoundingClientRect();
				if (chain.length && e2cs.position === 'static' && e2cs.zIndex === 'auto') continue;
				chain.push(selector(e2) + ' ' + e2cs.position + ' z=' + e2cs.zIndex + ' ' +
				           Math.round(e2r.width) + 'x' + Math.round(e2r.height) +
				           (e2cs.opacity !== '1' ? ' opacity=' + e2cs.opacity : '') +
				           (e2cs.pointerEvents === 'none' ? ' no-clicks' : '') +
				           (painted(e2cs) ? ' painted' : ''));
			}
			out.centre = chain.join(' < ');
		}
		var locked = [];
		out.locked_at = [];
		[document.documentElement, document.body].forEach(function (e) {
			if (!e) return;
			var o = window.getComputedStyle(e).overflowY;
			if (o === 'hidden' || o === 'clip') {
				locked.push(e.tagName.toLowerCase() + ' overflow ' + o);
				out.locked_at.push(e.tagName.toLowerCase());
			}
		});
		out.locked = locked.join(', ');
	} catch (e) {}

	out.scanned = seen;
	return JSON.stringify(out);
})()
)JS";

const char *k_tells = R"JS(
(function () {
  var out = [];
  var fns = {
    'fetch': window.fetch, 'JSON.parse': JSON.parse, 'JSON.stringify': JSON.stringify,
    'XMLHttpRequest.prototype.open': window.XMLHttpRequest && XMLHttpRequest.prototype.open,
    'XMLHttpRequest.prototype.send': window.XMLHttpRequest && XMLHttpRequest.prototype.send,
    'Response.prototype.json': window.Response && Response.prototype.json,
    'setTimeout': window.setTimeout, 'setInterval': window.setInterval,
    'EventTarget.prototype.addEventListener': EventTarget.prototype.addEventListener,
    'Function.prototype.toString': Function.prototype.toString,
    'MediaSource.prototype.addSourceBuffer': window.MediaSource && MediaSource.prototype.addSourceBuffer,
    'SourceBuffer.prototype.appendBuffer': window.SourceBuffer && SourceBuffer.prototype.appendBuffer,
    'Permissions.prototype.query': window.Permissions && Permissions.prototype.query,
    'MediaDevices.prototype.enumerateDevices': window.MediaDevices && MediaDevices.prototype.enumerateDevices
  };
  for (var k in fns) {
    try {
      if (typeof fns[k] === 'function' && String(fns[k]).indexOf('[native code]') < 0)
        out.push('function ' + k + ' hands back its source');
    } catch (e) {}
  }
  try {
    Object.getOwnPropertyNames(window).forEach(function (k) {
      if (/hydra|^qt$|webchannel/i.test(k)) out.push('global ' + k);
    });
  } catch (e) {}
  try {
    var named = document.querySelectorAll('[id*=hydra i],[class*=hydra i]').length;
    if (named) out.push(named + ' element(s) named for this browser');
  } catch (e) {}
  if (document.querySelector('ytd-enforcement-message-view-model'))
    out.push('youtube: the "Ad blockers are not allowed" wall is up');
  try {
    var ua = window.ytcfg && ytcfg.data_ && ytcfg.data_.INNERTUBE_CONTEXT.client.userAgent;
    if (ua) out.push('youtube: the player sends userAgent "' + String(ua).slice(0, 160) + '"');
  } catch (e) {}
  try {
    var p = window.ytInitialPlayerResponse;
    if (p && p.adPlacements !== undefined)
      out.push('youtube: the first player response still carries adPlacements');
  } catch (e) {}
  // **Everything the wall's cause turns on**, read while it is up, because it
  // comes rarely and only for a signed-in session, so it cannot be arranged.
  // quick-fixes answers the wall by stalling on a refused ad segment and
  // reloading the video with a marker; this says how far that got.
  try {
    if (/(^|\.)youtube\.com$/.test(location.hostname)) {
      var wall = document.querySelector('ytd-enforcement-message-view-model');
      if (wall)
        out.push('youtube: the wall says "' + String(wall.textContent).trim().slice(0, 120) + '"');
      var cfg = window.ytcfg && ytcfg.data_;
      if (cfg) out.push('youtube: signed in: ' + cfg.LOGGED_IN);
      var rewritten = Array.prototype.some.call(document.scripts, function (s) {
        return String(s.textContent).indexOf('YOUTUBE_PREMIUM_LOGO') >= 0;
      });
      out.push('youtube: the recovery script is ' + (rewritten ? 'in the page' : 'NOT in the page'));
      var player = document.getElementById('movie_player');
      var r = player && player.getPlayerResponse && player.getPlayerResponse();
      if (r) {
        var st = r.playabilityStatus || {};
        out.push('youtube: playability ' + st.status + (st.reason ? ': ' + String(st.reason).slice(0, 120) : ''));
        var track = ((r.playbackTracking || {}).videostatsPlaybackUrl || {}).baseUrl || '';
        out.push('youtube: recovery ' + (track.indexOf('reloadxhr') >= 0 ? 'reloaded this video' : 'has not reloaded this video'));
        if (r.adPlacements !== undefined || r.adSlots !== undefined || r.playerAds !== undefined)
          out.push('youtube: the current player response carries ads');
      }
      var nerds = player && player.getStatsForNerds && player.getStatsForNerds();
      if (nerds)
        out.push('youtube: buffer ' + nerds.buffer_health_seconds + ', resolution ' + nerds.resolution);
      var at = player && player.getProgressState && player.getProgressState();
      if (at)
        out.push('youtube: at ' + at.current + ' of ' + at.duration + ', loaded to ' + at.loaded);
    }
  } catch (e) { out.push('youtube: reading the player threw ' + e); }
  return JSON.stringify(out);
})()
)JS";

QStringList strings(const QJsonArray &a,
                     QString (*line)(const QJsonObject &)) {
	QStringList out;
	for (const QJsonValue &v : a)
		if (v.isObject())
			out << line(v.toObject());
	return out;
}

QString s(const QJsonObject &o, const char *k) {
	return o.value(QLatin1String(k)).toString();
}

}  // namespace

namespace ad_probe {

QString source() {
	return QString::fromUtf8(k_script);
}

bool parse(const QString &json, findings *out) {
	const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8());
	if (!doc.isObject())
		return false;
	const QJsonObject o = doc.object();
	if (!o.contains(QLatin1String("players")))
		return false;
	findings f;
	f.players = strings(o.value("players").toArray(), [](const QJsonObject &p) {
		return QString("%1 player %2 says it is in an ad (%3)")
		    .arg(s(p, "kind"), s(p, "at"), s(p, "state"));
	});
	f.elements = strings(o.value("elements").toArray(), [](const QJsonObject &e) {
		return QString("%1, %2, named \"%3\"")
		    .arg(s(e, "at"), s(e, "size"), s(e, "name"));
	});
	f.frames = strings(o.value("frames").toArray(), [](const QJsonObject &e) {
		return QString("frame from %1 at %2, %3")
		    .arg(s(e, "host"), s(e, "at"), s(e, "size"));
	});
	f.labels = strings(o.value("labels").toArray(), [](const QJsonObject &e) {
		return QString("\"%1\" shown at %2").arg(s(e, "text"), s(e, "at"));
	});
	f.covers = strings(o.value("covers").toArray(), [](const QJsonObject &e) {
		const QString says = s(e, "says");
		return QString("%1, %2, over %3 % of the window%4")
		    .arg(s(e, "at"), s(e, "size"))
		    .arg(e.value("share").toInt())
		    .arg(says.isEmpty() ? QString() : QString(", saying \"%1\"").arg(says));
	});
	f.locked = s(o, "locked");
	f.centre = s(o, "centre");
	for (const QJsonValue &v : o.value("covers").toArray())
		f.cover_at << v.toObject().value("at").toString();
	for (const QJsonValue &v : o.value("locked_at").toArray())
		f.locked_at << v.toString();
	if (out)
		*out = f;
	return true;
}

void add(findings *into, const findings &frame, const QString &frame_host,
         bool main_frame) {
	const QString in = main_frame ? QString()
	                 : QString("in a frame from %1: ").arg(
	                       frame_host.isEmpty() ? QStringLiteral("an unnamed origin")
	                                            : frame_host);
	auto copy = [&in](QStringList *to, const QStringList &from) {
		for (const QString &x : from)
			*to << in + x;
	};
	copy(&into->players, frame.players);
	copy(&into->elements, frame.elements);
	copy(&into->frames, frame.frames);
	copy(&into->labels, frame.labels);
	copy(&into->covers, frame.covers);
	// Only the top document's lock is the page's scroll, and only its
	// covers can be ruled on under the page's own site.
	if (main_frame && into->locked.isEmpty()) {
		into->locked = frame.locked;
		into->locked_at = frame.locked_at;
	}
	if (main_frame)
		into->centre = frame.centre;
	if (main_frame)
		into->cover_at << frame.cover_at;
}

QStringList cover_rules(const findings &f, const QString &host) {
	QStringList out;
	if (host.isEmpty())
		return out;
	for (const QString &at : f.cover_at) {
		// Named by an id or a class, or not at all: a bare tag would hide
		// every element of its kind, and an escaped name (a class opening
		// with a digit) is refused by the selector check anyway.
		if (!at.contains(QLatin1Char('#')) && !at.contains(QLatin1Char('.')))
			continue;
		if (!filter_list::why_selector_unsafe(at).isEmpty())
			continue;
		out << host + QLatin1String("##") + at;
	}
	// The lock only with a cover to lift it from: a page locked for some
	// other reason -- a full-screen app, a slideshow -- is its own business.
	if (out.isEmpty())
		return out;
	for (const QString &tag : f.locked_at)
		if (tag == QLatin1String("html") || tag == QLatin1String("body"))
			out << host + QLatin1String("##") + tag +
			       QLatin1String(":style(overflow: auto !important)");
	return out;
}

QString tells_source() {
	return QString::fromUtf8(k_tells);
}

QStringList parse_tells(const QString &json) {
	QStringList out;
	const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8());
	for (const QJsonValue &v : doc.array())
		if (v.isString())
			out << v.toString().left(300);
	return out.mid(0, 64);
}

QStringList describe(const findings &f) {
	QStringList out;
	for (const QString &p : f.players)
		out << "player: " + p;
	for (const QString &l : f.labels)
		out << "label: " + l;
	for (const QString &fr : f.frames)
		out << "frame: " + fr;
	for (const QString &e : f.elements)
		out << "element: " + e;
	for (const QString &c : f.covers)
		out << "cover: " + c;
	if (!f.locked.isEmpty())
		out << "scroll: the page has locked its own scrolling (" + f.locked + ")";
	return out;
}

}  // namespace ad_probe
