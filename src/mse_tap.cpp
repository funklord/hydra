#include "mse_tap.h"

#include <QJsonArray>
#include <QJsonDocument>

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

// Runs in the page's own world. Deliberately small and dull: it wraps two
// methods, counts bytes, and dispatches a DOM event. No bridge, no tokens,
// nothing worth taking, nothing to escalate with.
//
// **And nothing a page can see**, which it was not until 2026-10-25. It ran
// on every page with a global named `__hydra_mse`, replaced
// `addSourceBuffer` with a plain function whose source any page could read,
// and planted its own `appendBuffer` on every SourceBuffer -- the call a
// video player makes most. Measured on a YouTube watch page while YouTube
// was telling the holder "Ad blockers are not allowed". So: no global (one
// script per document, so the guard bought nothing); the two methods are
// wrapped once, on the prototypes, by a Proxy whose source reads as the
// engine's; which buffer carries which mime is kept in a WeakMap; and the
// event and the query it reports with are the engine's own, taken before
// the page's scripts could replace them.
const char *k_hook = R"JS(
(function () {
  if (typeof Proxy !== 'function' || typeof Reflect !== 'object' ||
      typeof WeakMap !== 'function' || !window.MediaSource ||
      !window.SourceBuffer)
    return;
  var MS = MediaSource.prototype, SB = SourceBuffer.prototype;
  var add = MS.addSourceBuffer, append = SB.appendBuffer;
  if (typeof add !== 'function' || typeof append !== 'function') return;

  var dispatch = EventTarget.prototype.dispatchEvent;
  var Custom = window.CustomEvent;
  var query = Document.prototype.querySelector;
  var post = window.postMessage;
  var in_frame = window.top !== window;

  // The engine's answer for a wrapped method's source, whoever asks.
  var real_of = new WeakMap();
  var source_of = Function.prototype.toString;
  var answer = new Proxy(source_of, {
    apply: function (target, self, args) {
      var f = self;
      while (real_of.has(f)) f = real_of.get(f);
      return Reflect.apply(target, f, args);
    }
  });
  real_of.set(answer, source_of);
  try { Function.prototype.toString = answer; } catch (e) {}
  var wrap = function (real, apply) {
    var p = new Proxy(real, { apply: apply });
    real_of.set(p, real);
    return p;
  };

  var seen = {};
  var mime_of = new WeakMap();
  var send = function (mime) {
    var s = seen[mime];
    var v = null;
    try { v = query.call(document, 'video'); } catch (e) {}
    var detail = {
      mime: mime,
      bytes: s.bytes,
      appends: s.appends,
      position: v && isFinite(v.currentTime) ? v.currentTime : 0,
      duration: v && isFinite(v.duration) ? v.duration : 0
    };
    // In the top frame the relay is in the isolated world of this same
    // document, and a DOM event reaches it.
    //
    // In a subframe there is no relay: Qt installs `qt.webChannelTransport` in
    // the main frame alone, so one injected into an iframe would have nothing
    // to connect a QWebChannel to. A DOM event dispatched here is heard by
    // nobody. So a subframe hands its report up to the frame that does have a
    // relay -- which is the whole difference between the tap working and the
    // tap being silent on every page whose player is an embed, and that is most
    // of them.
    try {
      if (in_frame)
        post.call(window.top, { __hydra_mse: detail }, '*');
      else
        dispatch.call(document, new Custom('hydra-mse', { detail: detail }));
    } catch (e) { /* nothing to do */ }
  };

  try {
    MS.addSourceBuffer = wrap(add, function (target, self, args) {
      var sb = Reflect.apply(target, self, args);
      var mime = String(args[0]);
      if (!seen[mime]) seen[mime] = { bytes: 0, appends: 0, last: 0 };
      try { mime_of.set(sb, mime); } catch (e) {}
      send(mime);
      return sb;
    });
    SB.appendBuffer = wrap(append, function (target, self, args) {
      var mime = mime_of.get(self);
      var buf = args[0];
      if (mime !== undefined) {
        var n = 0;
        if (buf) n = (buf.byteLength !== undefined) ? buf.byteLength : (buf.length || 0);
        var s = seen[mime];
        s.bytes += n;
        s.appends += 1;
        // If capture is armed, the same bytes go to the shell. Order matters:
        // this is the *first* buffer of this mime, so an init segment reaches
        // the file before any media segment does, and the result is playable.
        if (window.__hydra_capture && n > 0 && !s.skip) {
          try {
            var copy = buf.buffer ? buf.buffer.slice(buf.byteOffset || 0,
                                                     (buf.byteOffset || 0) + n)
                                  : buf;
            fetch(window.__hydra_capture, { method: 'POST', body: copy,
                                            mode: 'cors', keepalive: false })
              .catch(function () { s.skip = true; });
          } catch (e) { s.skip = true; }
        }
        // Report on a byte threshold rather than per append: a player appends
        // constantly, and the shell only needs to know roughly how much is
        // buffered.
        if (s.bytes - s.last >= 262144) { s.last = s.bytes; send(mime); }
      }
      return Reflect.apply(target, self, args);
    });
  } catch (e) {}
})();
)JS";

// Runs in the isolated world, where the bridge is. Its only job is to carry
// events across; it never touches the page's objects.
const char *k_relay = R"JS(
(function () {
  if (window.__hydra_mse_relay) return;
  window.__hydra_mse_relay = 1;
  var bridge = null;
  var pending = [];
  var flush = function () {
    if (!bridge) return;
    while (pending.length) {
      var d = pending.shift();
      bridge.report(location.hostname, String(d.mime || ''),
                    Number(d.bytes) || 0, Number(d.appends) || 0,
                    Number(d.position) || 0, Number(d.duration) || 0);
    }
  };
  var take = function (d) {
    if (!d) return;
    pending.push(d);
    if (pending.length > 64) pending.shift();   // bound a hostile page
    flush();
  };
  document.addEventListener('hydra-mse', function (e) {
    take(e && e.detail);
  }, true);
  // The same report, handed up by a player in a subframe. Any window can post
  // here, so this is exactly as trustworthy as the DOM event above -- which is
  // to say not at all, and it gets the same treatment: a claim about a mime and
  // a byte count, length-capped and bounded per site on the C++ side.
  //
  // What is *not* taken from the message is the name it gets filed under. That
  // stays `location.hostname` of this, the top frame: the page the user is on,
  // which is also the name the shell looks the tap up by. A frame does not get
  // to choose the site it speaks for, for the same reason §13.2 does not let a
  // page choose the origin it asks for credentials about.
  window.addEventListener('message', function (e) {
    if (e && e.data && e.data.__hydra_mse) take(e.data.__hydra_mse);
  }, true);
  // The page's one channel, not a second one: see the bootstrap in
  // qtwebengine_view.cpp for what building your own costs.
  var start = function () {
    if (!window.hydraChannel) return setTimeout(start, 50);
    window.hydraChannel(function (objs) {
      bridge = objs.hydraMse;
      flush();
    });
  };
  start();
})();
)JS";

}  // namespace

mse_tap::mse_tap(QObject *parent) : QObject(parent) {}

QString mse_tap::hook_source()  { return QString::fromUtf8(k_hook); }
QString mse_tap::relay_source() { return QString::fromUtf8(k_relay); }

QString mse_tap::capture_source(const QUrl &endpoint) {
	// Only a loopback URL is ever handed to a page. Belt and braces: the caller
	// is the shell, but this is the one value that crosses into the page's own
	// world and it should be impossible to point somewhere else by accident.
	if (endpoint.host() != "127.0.0.1")
		return QStringLiteral("/* refused: capture endpoint is not loopback */");
	return QString("window.__hydra_capture = %1;")
	    .arg(QString::fromUtf8(QJsonDocument(QJsonArray{ endpoint.toString() })
	                                .toJson(QJsonDocument::Compact))
	             .mid(1)      // strip the array brackets, leaving the quoted string
	             .chopped(1));
}

void mse_tap::report(const QString &site_host, const QString &mime, double bytes,
                      double appends, double position, double duration) {
	// Everything here came from a page and is a claim, not a fact. Clamp it and
	// bound what one site can occupy; a hostile page calling this in a loop
	// with random mimes must not be able to grow this map without limit.
	const QString site = site_host.left(255);
	if (site.isEmpty())
		return;
	QHash<QString, mse_stream> &per_mime = m_by_site[site];
	const QString key = mime.isEmpty() ? QStringLiteral("(unknown)") : mime.left(120);
	if (!per_mime.contains(key) && per_mime.size() >= 8)
		return;

	mse_stream &s = per_mime[key];
	s.mime     = key;
	// **Clamped as a double, before it becomes an integer.** A double out of
	// an integer's range -- 1e300, an infinity, NaN, all one postMessage away
	// -- is undefined behaviour to convert, and `qMax` after the cast cannot
	// undo that: on x86 it came out as the type's minimum and read as zero,
	// so a claim of "a great deal" was shown as "nothing". 2^53 is the largest
	// count a double holds exactly.
	const auto count = [](double v, double cap) {
		return std::isfinite(v) || v > 0 ? std::clamp(v, 0.0, cap) : 0.0;
	};
	s.bytes    = qint64(count(bytes, 9007199254740992.0));
	s.appends  = int(count(appends, double(std::numeric_limits<int>::max())));
	s.position = std::isfinite(position) && position > 0 ? position : 0;
	s.duration = std::isfinite(duration) && duration > 0 ? duration : 0;
	emit site_updated(site);
}

QList<mse_stream> mse_tap::streams_for(const QString &site_host) const {
	QList<mse_stream> out = m_by_site.value(site_host).values();
	std::sort(out.begin(), out.end(), [](const mse_stream &a, const mse_stream &b) {
		return a.bytes > b.bytes;
	});
	return out;
}

bool mse_tap::active_for(const QString &site_host) const {
	for (const mse_stream &s : m_by_site.value(site_host))
		if (s.bytes > 0)
			return true;
	return false;
}

int mse_tap::clear_all() {
	const QStringList sites = m_by_site.keys();
	m_by_site.clear();
	for (const QString &s : sites)
		emit site_updated(s);
	return int(sites.size());
}

void mse_tap::clear_site(const QString &site_host) {
	// **Conditional, and that is load-bearing rather than tidy.** The shell
	// refreshes the badge on this signal, and the refresh is what calls this
	// when a site's watching has been turned off -- so an unconditional emit
	// would call back into a second `clear_site` for ever. Returning when
	// nothing was held ends it after one round, and it also avoids repainting
	// a badge for a site that had no record to drop.
	if (!m_by_site.remove(site_host))
		return;
	// **Emitted, which this did not do.** `clear_all` below announces every site
	// it drops, because the badge is driven by this signal and a clear that says
	// nothing empties the record while leaving the button up. The per-site
	// version was written without it and had no caller anywhere, so nothing had
	// ever shown the fault -- the same pair `media_detector::clear_site` carried.
	emit site_updated(site_host);
}

QStringList mse_tap::sites() const {
	QStringList out = m_by_site.keys();
	out.sort();
	return out;
}
