// What a page of many small videos costs in Hydra against a plain engine view
// (project.md, *Open: pages with many hover-preview videos load slower*).
//
//     ./test/build-make/try_video_grid_cost          # needs a display; see below
//
// A local page of N tiles, each a muted, looping, autoplaying <video> of a
// small real MP4 -- what a grid of hover previews is once they play -- loaded
// in Hydra's own window (interceptor, injected scripts, the media tap) and in
// a bare QWebEngineView on a profile of its own. The page times itself:
// the load event, the moment every video can play, and the long tasks its
// main thread ran. Medians of five loads per size.
//
// **Run it under a real X server, not offscreen.** Tearing down a page that
// holds a <video> takes Qt WebEngine's in-process GPU thread down under the
// offscreen platform (project.md, #site-app-away), and this driver tears down
// a page of them for every load. `Xvfb :77 & xfwm4 --display :77 &` and
// `DISPLAY=:77` is what it was measured with.
//
// It needs ffmpeg to make the clip, and says so rather than measuring nothing.
#include "main_window.h"
#include "policy_engine.h"
#include "qtwebengine_factory.h"
#include "request_filter.h"
#include "web_view_backend.h"

#include <QApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <QTreeView>
#include <QWebEnginePage>
#include <QWebEngineProfile>
#include <QWebEngineView>

#include <algorithm>
#include <cstdio>
#include <functional>

static void spin(int ms) {
	QEventLoop l;
	QTimer::singleShot(ms, &l, &QEventLoop::quit);
	l.exec();
}

static bool until(const std::function<bool()> &pred, int ms) {
	for (int i = 0; i < ms / 50 && !pred(); ++i)
		spin(50);
	return pred();
}

// `/g?n=N&r=R` is the grid; `/v/<i>.mp4` the clip, under a name of its own
// per tile so nothing is shared from the cache between tiles.
class grid_server : public QTcpServer {
public:
	QByteArray clip;
	QByteArray fragmented;   // the same clip as fragments, for Media Source

protected:
	void incomingConnection(qintptr fd) override {
		auto *s = new QTcpSocket(this);
		s->setSocketDescriptor(fd);
		connect(s, &QTcpSocket::readyRead, s, [this, s] {
			const QByteArray head = s->readAll();
			const QByteArray line = head.left(head.indexOf('\r'));
			QByteArray type = "text/html";
			QByteArray body;
			const int at = line.indexOf("/g?n=");
			const bool mse = line.contains("&m=1");
			if (line.contains(" /v/")) {
				type = "video/mp4";
				body = clip;
			} else if (line.contains(" /f/")) {
				type = "video/mp4";
				body = fragmented;
			} else if (at >= 0) {
				const int n = line.mid(at + 5, line.indexOf('&', at) - at - 5).toInt();
				body = "<!doctype html><html><head><style>video{width:160px;height:90px}"
				       "</style></head><body><script>"
				       "window.__t={long:0,ready:0,need:" + QByteArray::number(n) + ",at:0};"
				       "try{new PerformanceObserver(function(l){l.getEntries().forEach("
				       "function(e){__t.long+=e.duration;});}).observe({type:'longtask',"
				       "buffered:true});}catch(e){}"
				       "function r(){if(++__t.ready===__t.need)__t.at=performance.now();}"
				       // Mirrored into the DOM, which Hydra's isolated world reads too.
				       "setInterval(function(){document.documentElement.setAttribute("
				       "'data-t',JSON.stringify(__t));},100);"
				       "</script>";
				const QByteArray run = line.mid(line.indexOf("&r=") + 3, 2);
				// Media Source, as a hover preview plays: the page fetches
				// the fragments and appends them -- through Hydra's tap.
				if (mse)
					body += "<script>function tile(i){var v=document.createElement('video');"
					        "v.muted=true;v.loop=true;v.autoplay=true;"
					        "v.oncanplay=function(){v.oncanplay=null;r();};"
					        "var ms=new MediaSource();v.src=URL.createObjectURL(ms);"
					        "ms.addEventListener('sourceopen',function(){"
					        "var sb=ms.addSourceBuffer('video/mp4; codecs=\"avc1.42E01E\"');"
					        "fetch('/f/'+i+'-" + run + ".mp4').then(function(x){return x.arrayBuffer();})"
					        ".then(function(b){sb.addEventListener('updateend',function(){"
					        "if(ms.readyState==='open')ms.endOfStream();});sb.appendBuffer(b);});});"
					        "document.body.appendChild(v);}"
					        "for(var i=0;i<__t.need;++i)tile(i);</script>";
				for (int i = 0; !mse && i < n; ++i)
					body += "<video muted loop autoplay playsinline preload=auto "
					        "oncanplay=\"this.oncanplay=null;r()\" src=\"/v/" +
					        QByteArray::number(i) + "-" + run + ".mp4\"></video>";
				body += "</body></html>";
			}
			s->write("HTTP/1.1 200 OK\r\nContent-Type: " + type +
			         "\r\nCache-Control: no-store\r\nContent-Length: " +
			         QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
			s->disconnectFromHost();
		});
		connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
	}
};

struct sample { double load = -1, ready = -1, longtasks = -1; };

static double median(QList<double> v) {
	v.removeIf([](double x) { return x < 0; });
	if (v.isEmpty())
		return -1;
	std::sort(v.begin(), v.end());
	return v.at(v.size() / 2);
}

// One page's own account of itself, once every video can play or 20 s have gone.
static sample read_page(const std::function<void(const QString &, std::function<void(const QString &)>)> &run) {
	sample out;
	const QString js = QStringLiteral(
	  "(function(){var t=JSON.parse(document.documentElement.getAttribute('data-t')||'{}');"
	  "return JSON.stringify({ready: t.ready === undefined ? -1 : t.ready,"
	  " need: t.need === undefined ? -1 : t.need, at: t.at || -1, long: t.long === undefined ? -1 : t.long,"
	  " load: (performance.getEntriesByType('navigation')[0] || {}).loadEventEnd || -1});})()");
	QJsonObject o;
	until([&] {
		bool got = false;
		QString text;
		run(js, [&](const QString &r) { text = r; got = true; });
		until([&] { return got; }, 3000);
		o = QJsonDocument::fromJson(text.toUtf8()).object();
		return o.value("need").toInt() > 0 && o.value("ready").toInt() >= o.value("need").toInt() &&
		       o.value("load").toDouble() > 0;
	}, 20000);
	out.load = o.value("load").toDouble(-1);
	out.ready = o.value("at").toDouble(0) > 0 ? o.value("at").toDouble() : -1;
	spin(1500);   // the long tasks of playing, not only of loading
	bool got = false;
	QString text;
	run(js, [&](const QString &r) { text = r; got = true; });
	until([&] { return got; }, 3000);
	out.longtasks = QJsonDocument::fromJson(text.toUtf8()).object().value("long").toDouble(-1);
	return out;
}

int main(int argc, char *argv[]) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	QTemporaryDir home;
	const QByteArray base = home.path().toLocal8Bit();
	qputenv("HOME", base);
	qputenv("XDG_CONFIG_HOME", base + "/config");
	qputenv("XDG_DATA_HOME", base + "/data");
	qputenv("XDG_CACHE_HOME", base + "/cache");
	QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
	QApplication app(argc, argv);

	grid_server srv;
	{
		const QString clip = home.path() + "/clip.mp4";
		QProcess ff;
		ff.start("ffmpeg", { "-loglevel", "error", "-f", "lavfi", "-i",
		                     "testsrc=duration=3:size=320x180:rate=24", "-pix_fmt", "yuv420p",
		                     "-c:v", "libx264", "-profile:v", "baseline", "-level", "3.0",
		                     "-movflags", "+faststart", "-y", clip });
		if (!ff.waitForFinished(60000) || ff.exitCode() != 0) {
			std::printf("ffmpeg could not make the clip: nothing measured\n");
			return 2;
		}
		QFile f(clip);
		f.open(QIODevice::ReadOnly);
		srv.clip = f.readAll();
		const QString frag = home.path() + "/frag.mp4";
		QProcess ff2;
		ff2.start("ffmpeg", { "-loglevel", "error", "-i", clip, "-c", "copy", "-movflags",
		                      "frag_keyframe+empty_moov+default_base_moof", "-y", frag });
		QFile g(frag);
		if (!ff2.waitForFinished(60000) || ff2.exitCode() != 0 || !g.open(QIODevice::ReadOnly)) {
			std::printf("ffmpeg could not fragment the clip: nothing measured\n");
			return 2;
		}
		srv.fragmented = g.readAll();
		std::printf("clip: %lld bytes\n", (long long)srv.clip.size());
	}
	srv.listen(QHostAddress::LocalHost, 0);
	const QString origin = QString("http://127.0.0.1:%1").arg(srv.serverPort());
	// HYDRA_GRID_SIZES ("12,48,96"), HYDRA_GRID_MODES ("0,1": plain <video src>,
	// then Media Source, `&m=1`), HYDRA_GRID_RUNS (5); HYDRA_GRID_NO_TAP=1 runs
	// Hydra a second time with the Media Source tap's two scripts taken out.
	const auto ints = [](const char *name, const QList<int> &fallback) {
		const QString v = qEnvironmentVariable(name);
		if (v.isEmpty())
			return fallback;
		QList<int> out;
		for (const QString &p : v.split(QLatin1Char(',')))
			out << p.toInt();
		return out;
	};
	const QList<int> sizes = ints("HYDRA_GRID_SIZES", { 12, 48, 96 });
	const QList<int> modes = ints("HYDRA_GRID_MODES", { 0, 1 });
	const bool no_tap = qEnvironmentVariableIntValue("HYDRA_GRID_NO_TAP") == 1;
	QList<QPair<int, int>> cases;   // mode, size
	for (int m : modes) {
		for (int n : sizes)
			cases << qMakePair(m, n);
	}
	const int runs = qMax(1, ints("HYDRA_GRID_RUNS", { 5 }).value(0));

	// --- Hydra's window ---
	const QString profile = home.path() + "/profile";
	QDir().mkpath(profile);
	{
		QFile tf(profile + "/tree.txt");
		tf.open(QIODevice::WriteOnly);
		tf.write(QString("- [f0] folder | Mine\n  - [a1] unopened | A page | %1/g?n=1&r=00 | "
		                 "created=2026-01-01T00:00:00 | seen=2026-01-01T00:00:00\n")
		             .arg(origin).toUtf8());
	}
	QHash<int, QList<sample>> hydra, untapped, plain;   // keyed by size * 10 + mode
	{
		policy_engine policy;
		request_filter filter(&policy);
		qtwebengine_factory factory(&filter);
		main_window w(&factory, &policy, &filter);
		w.load_tree(profile + "/tree.txt");
		w.resize(1200, 900);
		w.show();
		spin(800);
		auto *tree = w.findChild<QTreeView *>();
		emit tree->activated(tree->model()->index(0, 0, tree->model()->index(0, 0)));
		spin(3000);
		web_view_backend *view = w.findChild<web_view_backend *>();
		if (!view) {
			std::printf("no view\n");
			return 1;
		}
		for (int pass = 0; pass < (no_tap ? 2 : 1); ++pass) {
			if (pass == 1) {
				view->remove_script(QStringLiteral("hydra-mse-relay"));
				view->remove_script(QStringLiteral("hydra-mse-hook"));
			}
			QHash<int, QList<sample>> &into = pass ? untapped : hydra;
			for (const auto &[m, n] : cases)
				for (int r = 0; r < runs; ++r) {
					bool done = false;
					auto c = QObject::connect(view, &web_view_backend::load_finished, [&](bool) { done = true; });
					view->load(QUrl(QString("%1/g?n=%2&r=%3&m=%4").arg(origin).arg(n).arg(r + 10 + 20 * pass).arg(m)));
					until([&] { return done; }, 20000);
					QObject::disconnect(c);
					into[n * 10 + m] << read_page([&](const QString &js, std::function<void(const QString &)> cb) {
						view->run_probe(js, cb);
					});
				}
		}
	}

	// --- A plain engine view, its own profile, nothing of Hydra's ---
	{
		QWebEngineProfile prof(QStringLiteral("plain-grid"));
		prof.setPersistentStoragePath(home.path() + "/plain");
		prof.setCachePath(home.path() + "/plain-cache");
		auto *page = new QWebEnginePage(&prof);
		QWebEngineView v;
		v.setPage(page);
		v.resize(1200, 900);
		v.show();
		for (const auto &[m, n] : cases)
			for (int r = 0; r < runs; ++r) {
				bool done = false;
				auto c = QObject::connect(page, &QWebEnginePage::loadFinished, [&](bool) { done = true; });
				page->load(QUrl(QString("%1/g?n=%2&r=%3&m=%4").arg(origin).arg(n).arg(r + 50).arg(m)));
				until([&] { return done; }, 20000);
				QObject::disconnect(c);
				plain[n * 10 + m] << read_page([&](const QString &js, std::function<void(const QString &)> cb) {
					page->runJavaScript(js, [cb](const QVariant &res) { cb(res.toString()); });
				});
			}
		v.setPage(nullptr);
		delete page;
	}

	std::printf("\nvideos  medians of %d     load ms   all playable ms   long tasks ms\n", runs);
	for (const auto &[m, n0] : cases) {
		const int n = n0 * 10 + m;
		const auto col = [](const QList<sample> &s, double sample::*f) {
			QList<double> v;
			for (const sample &x : s)
				v << x.*f;
			return median(v);
		};
		std::printf("%4d %s hydra            %8.0f   %14.0f   %12.0f\n", n0, m ? "MSE" : "src",
		            col(hydra[n], &sample::load), col(hydra[n], &sample::ready),
		            col(hydra[n], &sample::longtasks));
		if (no_tap)
			std::printf("%4d %s hydra, no tap    %8.0f   %14.0f   %12.0f\n", n0, m ? "MSE" : "src",
			            col(untapped[n], &sample::load), col(untapped[n], &sample::ready),
			            col(untapped[n], &sample::longtasks));
		std::printf("%4d %s plain view       %8.0f   %14.0f   %12.0f\n", n0, m ? "MSE" : "src",
		            col(plain[n], &sample::load), col(plain[n], &sample::ready),
		            col(plain[n], &sample::longtasks));
	}
	std::printf("done\n");
	return 0;
}
