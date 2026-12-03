// The fingerprint noise, read from the page's side (project.md,
// #fingerprint-noise): what a fingerprinting script gets from the canvas,
// WebGL, an offline audio render and the screen, with the noise off and on,
// on two hosts and twice on one.
//
// **The noise-off run is the control.** Every "differs" below is measured
// against what the same page read with the noise off, so a script that does
// nothing fails here rather than passing on hashes that were never compared.
//
// Two hosts from one server: 127.0.0.1 and localhost are different hosts to
// the page and the same machine to the driver. Offline; nothing leaves it.
#include "policy_engine.h"
#include "qtwebengine_factory.h"
#include "request_filter.h"
#include "web_view_backend.h"

#include <QApplication>
#include <QEventLoop>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QWidget>
#include <cstdio>
#include <functional>
#include <memory>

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

// What a fingerprinting script reads, put in one function so the page and
// its frame read alike. Hashes only: the driver compares, it does not need
// the pixels.
static const char *k_read = R"JS(
function hydra_hash(s) {
  var x = 0x811c9dc5;
  for (var i = 0; i < s.length; i++) { x ^= s.charCodeAt(i); x = Math.imul(x, 16777619) >>> 0; }
  return x.toString(16);
}
function hydra_canvas() {
  var c = document.createElement('canvas'); c.width = 220; c.height = 40;
  var g = c.getContext('2d');
  g.textBaseline = 'top'; g.font = '14px sans-serif';
  g.fillStyle = '#f60'; g.fillRect(100, 1, 62, 20);
  g.fillStyle = '#069'; g.fillText('Hydra fingerprint 1.0', 2, 15);
  g.fillStyle = 'rgba(102, 204, 0, 0.7)'; g.fillText('Hydra fingerprint 1.0', 4, 17);
  return c;
}
function hydra_read() {
  var c = hydra_canvas(), g = c.getContext('2d');
  var join = function (d) { return Array.prototype.join.call(d, ','); };
  var d = g.getImageData(0, 0, 220, 40).data;
  var out = { img: hydra_hash(join(d)),
              img_again: hydra_hash(join(g.getImageData(0, 0, 220, 40).data)),
              url: hydra_hash(c.toDataURL()), url_again: hydra_hash(c.toDataURL()),
              sum: 0, drawn: 0 };
  for (var i = 0; i < d.length; i++) out.sum += d[i];
  for (i = 3; i < d.length; i += 4) if (d[i]) out.drawn++;
  // Read, write back, read: noise that undid itself would give the truth.
  var img = g.getImageData(0, 0, 220, 40); g.putImageData(img, 0, 0);
  out.round = hydra_hash(join(g.getImageData(0, 0, 220, 40).data));
  // By name: a Proxy of a function prints as native code anyway, but
  // nameless -- "function () { [native code] }" -- which a script can spot.
  var natives = [[CanvasRenderingContext2D.prototype.getImageData, 'getImageData'],
                 [HTMLCanvasElement.prototype.toDataURL, 'toDataURL'],
                 [Function.prototype.toString, 'toString'],
                 [Object.getOwnPropertyDescriptor(Screen.prototype, 'width').get, 'get width'],
                 [AudioBuffer.prototype.getChannelData, 'getChannelData']];
  out.native = natives.every(function (p) {
    var want = 'function ' + p[1] + '() { [native code] }';
    return Function.prototype.toString.call(p[0]) === want && String(p[0]) === want;
  });
  out.cores = navigator.hardwareConcurrency;
  out.memory = navigator.deviceMemory;
  natives.push([Object.getOwnPropertyDescriptor(Navigator.prototype, 'hardwareConcurrency').get,
                'get hardwareConcurrency']);
  out.native = out.native && natives.every(function (p) {
    return Function.prototype.toString.call(p[0]) === 'function ' + p[1] + '() { [native code] }';
  });
  out.screen = [screen.width, screen.height, screen.availWidth, screen.availHeight,
                outerWidth, outerHeight, innerWidth, innerHeight, screenX, screenY];
  try {
    var gc = document.createElement('canvas'); gc.width = gc.height = 16;
    var gl = gc.getContext('webgl');
    if (gl) {
      gl.clearColor(0.2, 0.4, 0.6, 1); gl.clear(gl.COLOR_BUFFER_BIT);
      var px = new Uint8Array(16 * 16 * 4);
      gl.readPixels(0, 0, 16, 16, gl.RGBA, gl.UNSIGNED_BYTE, px);
      out.gl = hydra_hash(join(px));
      var info = gl.getExtension('WEBGL_debug_renderer_info');
      out.card = info ? gl.getParameter(info.UNMASKED_VENDOR_WEBGL) + ' | ' +
                        gl.getParameter(info.UNMASKED_RENDERER_WEBGL) : 'no info';
    } else out.gl = 'none';
  } catch (e) { out.gl = 'error'; }
  return out;
}
function hydra_audio(done) {
  var ctx = new OfflineAudioContext(1, 44100, 44100);
  var o = ctx.createOscillator(); o.type = 'triangle'; o.frequency.value = 10000;
  var k = ctx.createDynamicsCompressor();
  o.connect(k); k.connect(ctx.destination); o.start(0);
  ctx.startRendering().then(function (b) {
    var a = b.getChannelData(0), s = 0;
    for (var i = 4500; i < 5000; i++) s += Math.abs(a[i]);
    var t = new Float32Array(500), s2 = 0;
    b.copyFromChannel(t, 0, 4500);
    for (i = 0; i < 500; i++) s2 += Math.abs(t[i]);
    done({ sum: s.toPrecision(17), copy: s2.toPrecision(17) });
  });
}
)JS";

class origin : public QTcpServer {
public:
	void incomingConnection(qintptr fd) override {
		auto *s = new QTcpSocket(this);
		s->setSocketDescriptor(fd);
		connect(s, &QTcpSocket::readyRead, this, [this, s] {
			const QByteArray head = s->readAll();
			const QByteArray target = head.mid(4, head.indexOf(' ', 4) - 4);
			QByteArray body = "<!doctype html><html><body><script>";
			body += k_read;
			if (target.startsWith("/frame")) {
				// The frame reads for itself and tells its parent.
				body += "parent.postMessage(JSON.stringify(hydra_read()), '*');";
			} else {
				body += "window.__frame = '';"
				        "addEventListener('message', function (e) { window.__frame = e.data; });"
				        "window.__audio = ''; hydra_audio(function (a) { window.__audio = JSON.stringify(a); });";
				// A page with no frame stands in as its own.
				if (!target.startsWith("/page"))
					body += "window.__frame = JSON.stringify(hydra_read());";
			}
			body += "</script>";
			if (target.startsWith("/page"))
				body += "<iframe src=\"http://localhost:" + QByteArray::number(serverPort()) +
				        "/frame\" width=50 height=50></iframe>";
			body += "</body></html>";
			s->write("HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nCache-Control: no-store\r\n"
			         "Content-Length: " + QByteArray::number(body.size()) +
			         "\r\nConnection: close\r\n\r\n" + body);
			s->flush();
			s->disconnectFromHost();
			s->deleteLater();
		});
	}
};

struct reading {
	QJsonObject page, frame, audio;
	bool ok = false;
};

// Loads `url` in `v` and reads it: the page's own reading, its frame's and
// the audio render's, each waited for.
static reading read_at(web_view_backend *v, const QUrl &url) {
	reading r;
	bool loaded = false;
	auto c = QObject::connect(v, &web_view_backend::load_finished, [&loaded](bool) { loaded = true; });
	v->load(url);
	wait_for([&] { return loaded; }, 20000);
	QObject::disconnect(c);
	auto ask = [v](const char *js) {
		auto a = std::make_shared<QString>();
		auto got = std::make_shared<bool>(false);
		v->run_page_probe(QString::fromLatin1(js), [a, got](const QString &s) { *a = s; *got = true; });
		wait_for([got] { return *got; }, 5000);
		return *a;
	};
	auto obj = [](const QString &s) { return QJsonDocument::fromJson(s.toUtf8()).object(); };
	r.page = obj(ask("JSON.stringify(hydra_read())"));
	wait_for([&] { return !ask("window.__frame").isEmpty() && !ask("window.__audio").isEmpty(); }, 10000);
	r.frame = obj(ask("window.__frame"));
	r.audio = obj(ask("window.__audio"));
	r.ok = !r.page.isEmpty() && !r.frame.isEmpty() && !r.audio.isEmpty();
	return r;
}

static QString s(const QJsonObject &o, const char *k) { return o.value(QLatin1String(k)).toVariant().toString(); }

int main(int argc, char **argv) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	// **Offscreen, the 2D canvas is drawn in software.** Under the offscreen
	// platform the engine's GPU runs in this process, and its accelerated
	// canvas takes the process down on the first readback (SIGSEGV in
	// Chrome_InProcGpuThread, Qt 6.8.2, 2026-12-03) -- with the noise off as
	// much as on, so it is Qt's, the same family as the media teardown in
	// project.md #site-app-away. Under Xvfb, the GPU in a process of its
	// own as a person has it, every check passes accelerated. The noise is
	// script either way, so software drawing tests the same thing.
	if (qgetenv("QT_QPA_PLATFORM") == "offscreen")
		qputenv("QTWEBENGINE_CHROMIUM_FLAGS",
		        qgetenv("QTWEBENGINE_CHROMIUM_FLAGS") + " --disable-accelerated-2d-canvas");
	QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
	QApplication app(argc, argv);

	origin server;
	if (!server.listen(QHostAddress::LocalHost, 0)) {
		std::printf("could not listen\n");
		return 1;
	}
	const QUrl here(QStringLiteral("http://127.0.0.1:%1/page").arg(server.serverPort()));
	const QUrl there(QStringLiteral("http://localhost:%1/alone").arg(server.serverPort()));

	policy_engine       policy;
	request_filter      filter(&policy);
	qtwebengine_factory factory(&filter);

	auto make = [&](bool noise) {
		auto *holder = new QWidget;
		holder->setAttribute(Qt::WA_DontShowOnScreen);
		holder->resize(1013, 707);
		web_view_backend *v = factory.create_view(holder);
		v->widget()->resize(holder->size());
		holder->show();
		view_settings vs;
		vs.fingerprint_noise = noise;
		v->apply_settings(vs);
		return std::make_pair(holder, v);
	};

	section("the noise off: the machine, exactly");
	auto off = make(false);
	const reading off_here = read_at(off.second, here);
	const reading off_there = read_at(off.second, there);
	check(off_here.ok && off_there.ok, "both pages read, with their frame and audio");
	check(s(off_here.page, "img") == s(off_there.page, "img") &&
	        s(off_here.page, "img") == s(off_here.frame, "img"),
	      "the exact canvas is the same on every host: what a fingerprint follows");
	check(s(off_here.audio, "sum") == s(off_there.audio, "sum"), "and so is the audio sum");
	std::printf("  --    screen off: %s\n",
	            QJsonDocument(off_here.page.value("screen").toArray()).toJson(QJsonDocument::Compact).constData());

	section("the noise on: a different machine for every site");
	auto on = make(true);
	const reading on_here = read_at(on.second, here);
	const reading on_again = read_at(on.second, here);
	const reading on_there = read_at(on.second, there);
	check(on_here.ok && on_there.ok, "both pages read, with their frame and audio");
	check(s(on_here.page, "img") != s(off_here.page, "img"), "the canvas reads differently from the exact one");
	check(s(on_here.page, "img") == s(on_here.page, "img_again") &&
	        s(on_here.page, "img") == s(on_again.page, "img"),
	      "the same twice on one site, and after a reload: reading twice finds nothing");
	// Written back, a canvas stores colour premultiplied by alpha, so even the
	// exact reading changes in its translucent pixels -- the comparison that
	// means something is with the exact round trip.
	std::printf("  --    exact round trip changes the reading: %s\n",
	            s(off_here.page, "round") != s(off_here.page, "img") ? "yes" : "no");
	check(s(on_here.page, "round") != s(off_here.page, "round") &&
	        s(on_here.page, "round") != s(off_here.page, "img"),
	      "read, written back and read again: the exact reading does not come back");
	check(s(on_here.page, "img") != s(on_there.page, "img"), "another host reads another canvas");
	check(s(on_here.frame, "img") == s(on_there.page, "img") &&
	        s(on_here.frame, "img") != s(on_here.page, "img"),
	      "a frame from that host reads as that host, inside this one");
	const double sum_off = off_here.page.value("sum").toDouble(), sum_on = on_here.page.value("sum").toDouble();
	const double drawn = off_here.page.value("drawn").toDouble();
	check(drawn > 100 && qAbs(sum_on - sum_off) <= drawn,
	      QString("faint: the pixel sum moves by %1 over %2 drawn pixels").arg(sum_on - sum_off).arg(drawn));
	check(s(on_here.page, "url") != s(off_here.page, "url") &&
	        s(on_here.page, "url") == s(on_here.page, "url_again"),
	      "toDataURL is noised too, and the same twice");
	check(s(on_here.audio, "sum") != s(off_here.audio, "sum") &&
	        s(on_here.audio, "sum") == s(on_again.audio, "sum") &&
	        s(on_here.audio, "sum") != s(on_there.audio, "sum"),
	      QString("the audio sum moves, stays put on one site, differs on another (%1 / %2)")
	        .arg(s(off_here.audio, "sum"), s(on_here.audio, "sum")));
	check(qAbs(s(on_here.audio, "sum").toDouble() - s(off_here.audio, "sum").toDouble()) <
	        1e-4 * qAbs(s(off_here.audio, "sum").toDouble()),
	      "by a part in ten thousand at most: inaudible");
	check(s(on_here.audio, "copy") == s(on_here.audio, "sum"), "copyFromChannel reads what getChannelData does");
	const QString gl_off = s(off_here.page, "gl"), gl_on = s(on_here.page, "gl");
	if (gl_off == "none" || gl_off == "error")
		std::printf("  --    no WebGL under this platform (%s); readPixels not measured\n", qPrintable(gl_off));
	else
		check(gl_on != gl_off && gl_on == s(on_again.page, "gl"), "WebGL's readPixels is noised, the same twice");
	check(on_here.page.value("native").toBool(), "every wrapped method still says [native code]");

	const QString card_off = s(off_here.page, "card"), card_on = s(on_here.page, "card");
	std::printf("  --    graphics card off: %s\n", qPrintable(card_off));
	std::printf("  --    graphics card on:  %s / %s\n", qPrintable(card_on), qPrintable(s(on_there.page, "card")));
	if (card_off.isEmpty() || card_off == "no info")
		std::printf("  --    no renderer info under this platform; the card not measured\n");
	else
		check(card_on != card_off && card_on.startsWith("Google Inc. (") &&
		        card_on == s(on_again.page, "card"),
		      "WebGL names a common card, not this one, the same on reload");
	const int cores_off = off_here.page.value("cores").toInt(), cores_on = on_here.page.value("cores").toInt();
	std::printf("  --    cores %d -> %d / %d, memory %s -> %s\n", cores_off, cores_on,
	            on_there.page.value("cores").toInt(), qPrintable(s(off_here.page, "memory")),
	            qPrintable(s(on_here.page, "memory")));
	check(cores_on >= 1 && cores_on <= cores_off && (cores_on == cores_off || cores_on % 2 == 0) &&
	        cores_on == on_again.page.value("cores").toInt(),
	      "the core count is a common one no larger than the machine's, the same on reload");
	check(on_here.page.value("memory").toDouble() <= off_here.page.value("memory").toDouble(),
	      "and the memory no larger than the machine's");

	const QJsonArray sc = on_here.page.value("screen").toArray();
	std::printf("  --    screen on: %s\n", QJsonDocument(sc).toJson(QJsonDocument::Compact).constData());
	check(sc.size() == 10 && sc[0].toInt() % 200 == 0 && sc[1].toInt() % 100 == 0 &&
	        sc[0].toInt() >= sc[6].toInt() && sc[1].toInt() >= sc[7].toInt() &&
	        sc[2] == sc[0] && sc[3] == sc[1],
	      "the screen is the window rounded up, with nothing taken for a taskbar");
	check(sc.size() == 10 && sc[4] == sc[6] && sc[5] == sc[7] && sc[8].toInt() == 0 && sc[9].toInt() == 0,
	      "the window's outer size is its inner one, at the corner");

	delete off.first;
	delete on.first;
	spin(500);
	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
