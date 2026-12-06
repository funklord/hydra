// Does a YouTube video keep playing in a Hydra tab? Live: it needs a display
// and the network.
//
//     xvfb-run -a ./test/build-make/try_youtube_play [watch url] [seconds]
//
// **Why this exists**: the holder, 2026-12-06: "Hydra is failing to play
// youtube videos in the browser past a certain point." This loads a watch
// page through the real window and loader, with a copy of the subscribed
// lists and nothing else of the profile, starts the video muted (a page
// may not start sound unasked), and samples it every ten seconds: where it
// is, how far it has loaded, whether it is paused, waiting or stopped with
// an error, and every request the shield refused since the last sample --
// so the moment it stops, and what was refused around it, are side by side.
//
// Reported, not asserted: what YouTube does is YouTube's. Bounded by its
// own deadline (the seconds asked, plus a minute).
#include "main_window.h"
#include "policy_engine.h"
#include "qtwebengine_factory.h"
#include "request_filter.h"
#include "theme.h"
#include "user_agent.h"

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QLineEdit>
#include <QTemporaryDir>
#include <QRegularExpression>
#include <QTimer>
#include <QUrlQuery>
#include <QWebEngineFrame>
#include <QWebEnginePage>
#include <QHostAddress>
#include <QTcpServer>
#include <QTcpSocket>
#include <QWebEngineProfile>
#include <QWebEngineClientHints>
#include <QWebEngineView>
#include <cstdio>

static void spin(int ms) {
	QEventLoop l;
	QTimer::singleShot(ms, &l, &QEventLoop::quit);
	l.exec();
}

// Every request refused, with when, and a count of what was asked of
// YouTube's video servers.
class watch_log : public request_observer {
public:
	QStringList refused;   // since the last sample
	int video_asked = 0, video_refused = 0;
	void on_request(const request_context &ctx, const request_decision &d) override {
		const bool video = ctx.request_host.endsWith(QLatin1String("googlevideo.com"));
		video_asked += video;
		if (!d.block)
			return;
		video_refused += video;
		QUrl u = ctx.url;
		u.setQuery(QString());
		u.setFragment(QString());
		refused << u.toString().left(160) + QStringLiteral("  [%1; %2]").arg(d.why.left(160),
		                                                        QUrlQuery(ctx.url).query().left(300));
	}
};

static const char *k_sample = R"JS(
(function () {
	var v = document.querySelector('video');
	if (!v) return 'no video';
	var end = 0;
	try { for (var i = 0; i < v.buffered.length; ++i) end = Math.max(end, v.buffered.end(i)); } catch (e) {}
	var p = document.querySelector('#movie_player');
	var cls = p ? String(p.className) : '';
	var state = '';
	try { state = p && p.getPlayerState ? String(p.getPlayerState()) : ''; } catch (e) {}
	return [
		'at ' + v.currentTime.toFixed(1) + '/' + (isFinite(v.duration) ? v.duration.toFixed(0) : '?'),
		'loaded to ' + end.toFixed(1),
		'ready ' + v.readyState, 'network ' + v.networkState,
		v.paused ? 'PAUSED' : 'playing', v.ended ? 'ENDED' : '',
		v.error ? 'ERROR ' + v.error.code + ' ' + (v.error.message || '') : '',
		'player state ' + state,
		/ad-showing/.test(cls) ? 'AD SHOWING' : '',
		/ad-interrupting/.test(cls) ? 'AD INTERRUPTING' : '',
		document.hidden ? 'HIDDEN' : '',
		'page ' + location.pathname + location.search.slice(0, 20),
		(function () {
			var e = document.querySelector('.ytp-error, ytd-enforcement-message-view-model, .ytp-error-content-wrap-reason');
			return e ? 'OVERLAY “' + String(e.textContent).trim().replace(/\s+/g, ' ').slice(0, 140) + '”' : '';
		})(),
		v.src ? 'src ' + String(v.src).slice(0, 30) : 'NO SRC',
		(function () {
			// The page's own view of its video requests: status and size of
			// the last few, which the shield's interceptor never sees.
			try {
				var e = performance.getEntriesByType('resource').filter(function (r) {
					return /googlevideo\.com\/videoplayback/.test(r.name);
				}).slice(-4);
				return 'last video replies ' + e.map(function (r) {
					return (r.responseStatus || '?') + '/' + r.transferSize + 'B/' + r.initiatorType;
				}).join(' ');
			} catch (x) { return 'no timing'; }
		})()
	].filter(Boolean).join(', ');
})()
)JS";

static const char *k_start = R"JS(
(function () {
	var v = document.querySelector('video');
	if (!v) return 'no video';
	v.muted = true;
	var p = v.play();
	if (p && p.catch) p.catch(function (e) { window.__hydra_play_error = String(e); });
	return 'asked to play';
})()
)JS";

// HYDRA_YT_EMBED=<video id>: a page of another site, served here, with the
// video in an embedded player -- the frame the samples are read from.
class embed_server : public QTcpServer {
public:
	QByteArray page;
	QString start() {
		return listen(QHostAddress::LocalHost, 0) ? QStringLiteral("http://127.0.0.1:%1/").arg(serverPort()) : QString();
	}
protected:
	void incomingConnection(qintptr fd) override {
		auto *s = new QTcpSocket(this);
		s->setSocketDescriptor(fd);
		connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
		connect(s, &QTcpSocket::readyRead, this, [this, s] {
			s->readAll();
			s->write("HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nContent-Length: " + QByteArray::number(page.size()) +
			         "\r\nConnection: close\r\n\r\n" + page);
			s->flush();
			s->disconnectFromHost();
		});
	}
};

int main(int argc, char *argv[]) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
	qtwebengine_factory::register_resource_scheme();
	QApplication app(argc, argv);
	const QString watch = argc > 1 ? QString::fromLocal8Bit(argv[1])
	                               : QStringLiteral("https://www.youtube.com/watch?v=aqz-KE-bpKQ");
	const int seconds = argc > 2 ? qBound(30, QString::fromLocal8Bit(argv[2]).toInt(), 3600) : 360;
	// Its own deadline, whatever the page does.
	QTimer::singleShot((seconds + 60) * 1000, &app, [] {
		std::printf("deadline\n");
		QCoreApplication::exit(3);
	});

	const QString own = QDir::homePath() + "/.local/share/Hydra";
	QTemporaryDir profile;
	if (!profile.isValid())
		return 1;
	const QString dir = profile.path();
	// HYDRA_YT_NO_LISTS=1: none of the person's lists, to tell the lists
	// apart from the rest of the shield.
	QDir().mkpath(dir + "/filters-subscribed");
	if (qgetenv("HYDRA_YT_NO_LISTS") != "1") {
		QFile::copy(own + "/filters-subscribed.json", dir + "/filters-subscribed.json");
		for (const QString &f : QDir(own + "/filters-subscribed").entryList(QDir::Files))
			QFile::copy(own + "/filters-subscribed/" + f, dir + "/filters-subscribed/" + f);
	}
	{
		QFile tf(dir + "/tree.txt");
		tf.open(QIODevice::WriteOnly);
		tf.write("- [p1] unopened | Watch | about:blank\n");
	}

	// HYDRA_YT_BARE=1: a plain QWebEngineView in a profile of its own, none
	// of Hydra's shield, scripts or window -- the control.
	if (qgetenv("HYDRA_YT_BARE") == "1") {
		QWebEngineProfile bare(QStringLiteral("yt-bare"));
		auto *page = new QWebEnginePage(&bare);
		QWebEngineView v;
		v.setPage(page);
		v.resize(1280, 800);
		v.show();
		v.load(QUrl(watch));
		spin(12000);
		auto ask = [&v](const char *js) {
			QString said;
			bool done = false;
			v.page()->runJavaScript(QString::fromLatin1(js), [&](const QVariant &r) {
				said = r.toString();
				done = true;
			});
			for (int i = 0; i < 100 && !done; ++i)
				spin(50);
			return done ? said : QStringLiteral("(no answer)");
		};
		std::printf("bare: %s\n", qPrintable(ask(k_start)));
		for (int t = 0; t <= seconds; t += 10) {
			const QString at = ask(k_sample);
			std::printf("%4d s: %s\n", t, qPrintable(at));
			if (at.contains(QLatin1String("PAUSED")))
				ask(k_start);
			spin(10000);
		}
		delete page;
		return 0;
	}

	theme::apply(theme::choice::light);
	policy_engine  policy;
	// HYDRA_YT_EXACT=1: the shield's "Exact machine details" allowed, so no
	// fingerprint noise is put into the page (#fingerprint-noise).
	if (qgetenv("HYDRA_YT_EXACT") == "1")
		policy.set_global_default(policy::feature::fingerprinting, policy::setting::allow);
	request_filter filter(&policy);
	watch_log log;
	filter.add_observer(&log);
	qtwebengine_factory factory(&filter);
	// HYDRA_YT_ENGINE_UA=1: the engine's own user agent and client hints, not
	// the "current Chrome" Hydra claims (user_agent.h).
	// HYDRA_YT_TRUE_CLAIM=1: Hydra's cleaned string and hints, but claiming
	// the engine's real major rather than k_claimed_chrome.
	if (qgetenv("HYDRA_YT_TRUE_CLAIM") == "1") {
		QWebEngineProfile plain(QStringLiteral("yt-plain-ua"));
		const int real = user_agent::engine_version(plain.httpUserAgent()).section('.', 0, 0).toInt();
		factory.profile()->setHttpUserAgent(user_agent::corrected(plain.httpUserAgent(), real));
		factory.profile()->clientHints()->setFullVersion(user_agent::claimed_full_version(real));
		factory.profile()->clientHints()->setFullVersionList(user_agent::claimed_brands(true, real));
		std::printf("user agent: %s\n", qPrintable(factory.profile()->httpUserAgent()));
	}
	// HYDRA_YT_SPLIT=string: Hydra's string, the engine's hints;
	// HYDRA_YT_SPLIT=hints: the engine's string, Hydra's hints.
	if (qgetenv("HYDRA_YT_SPLIT") == "string") {
		factory.profile()->clientHints()->resetAll();
		std::printf("user agent: %s, the engine's hints\n", qPrintable(factory.profile()->httpUserAgent()));
	}
	if (qgetenv("HYDRA_YT_SPLIT") == "hints") {
		QWebEngineProfile plain(QStringLiteral("yt-plain-ua"));
		factory.profile()->setHttpUserAgent(plain.httpUserAgent());
		std::printf("user agent: %s, Hydra's hints\n", qPrintable(factory.profile()->httpUserAgent()));
	}
	// HYDRA_YT_SPLIT=token: the claimed version, the engine's token kept.
	if (qgetenv("HYDRA_YT_SPLIT") == "token") {
		QWebEngineProfile plain(QStringLiteral("yt-plain-ua"));
		QString ua = plain.httpUserAgent();
		ua.replace(QRegularExpression(QStringLiteral("Chrome/[0-9.]+")),
		           QStringLiteral("Chrome/%1.0.0.0").arg(user_agent::k_claimed_chrome));
		factory.profile()->setHttpUserAgent(ua);
		std::printf("user agent: %s, Hydra's hints\n", qPrintable(factory.profile()->httpUserAgent()));
	}
	if (qgetenv("HYDRA_YT_ENGINE_UA") == "1") {
		QWebEngineProfile plain(QStringLiteral("yt-plain-ua"));
		factory.profile()->setHttpUserAgent(plain.httpUserAgent());
		factory.profile()->clientHints()->resetAll();
		std::printf("user agent: %s\n", qPrintable(factory.profile()->httpUserAgent()));
	}
	main_window window(&factory, &policy, &filter);
	// HYDRA_WINDOW=<w>x<h>: a window of the caller's size.
	{
		const QStringList wh = QString::fromLocal8Bit(qgetenv("HYDRA_WINDOW")).split('x');
		if (wh.size() == 2)
			window.resize(wh.at(0).toInt(), wh.at(1).toInt());
		else
			window.resize(1280, 800);
	}
	window.load_tree(dir + "/tree.txt");
	window.show();
	spin(1500);

	QLineEdit *bar = nullptr;
	for (QLineEdit *e : window.findChildren<QLineEdit *>())
		if (!e->placeholderText().isEmpty()) { bar = e; break; }
	if (!bar)
		return 1;
	embed_server embed;
	const QString embed_id = QString::fromLocal8Bit(qgetenv("HYDRA_YT_EMBED"));
	if (!embed_id.isEmpty()) {
		embed.page = "<!doctype html><title>An article</title><p>An article with a video.</p>"
		             "<iframe width=640 height=360 referrerpolicy=strict-origin-when-cross-origin allow=autoplay "
		             "src=\"https://www.youtube-nocookie.com/embed/" + embed_id.toLatin1() + "?autoplay=1&mute=1\"></iframe>";
		bar->setText(embed.start());
	} else {
		bar->setText(watch);
	}
	QMetaObject::invokeMethod(bar, "returnPressed");
	spin(12000);

	QWebEngineView *view = nullptr;
	for (QWebEngineView *v : window.findChildren<QWebEngineView *>())
		if (v->isVisible()) view = v;
	if (!view) {
		std::printf("no visible view\n");
		return 1;
	}
	auto ask = [view, &embed_id](const char *js) {
		QString said;
		bool done = false;
		auto take = [&](const QVariant &r) {
			said = r.toString();
			done = true;
		};
		// Embedded: the player's own frame.
		bool asked = false;
		if (!embed_id.isEmpty())
			for (QWebEngineFrame f : view->page()->mainFrame().children())
				if (f.url().host().contains(QLatin1String("youtube"))) {
					f.runJavaScript(QString::fromLatin1(js), take);
					asked = true;
					break;
				}
		if (!embed_id.isEmpty() && !asked)
			return QStringLiteral("(no player frame)");
		if (!asked)
			view->page()->runJavaScript(QString::fromLatin1(js), take);
		for (int i = 0; i < 100 && !done; ++i)
			spin(50);
		return done ? said : QStringLiteral("(no answer)");
	};
	// HYDRA_PROBE_JS=<file>: any page, a script of the caller's run in it
	// once loaded and its answer printed -- for looking at what covers a
	// page the holder reported.
	if (!qEnvironmentVariableIsEmpty("HYDRA_PROBE_JS")) {
		QFile js(QString::fromLocal8Bit(qgetenv("HYDRA_PROBE_JS")));
		js.open(QIODevice::ReadOnly);
		const QByteArray src = js.readAll();
		std::printf("%s\n", qPrintable(ask(src.constData())));
		// And again after scrolling a few screens, where covers tend to come.
		ask("window.scrollBy(0, innerHeight * 3), 'scrolled'");
		spin(6000);
		std::printf("-- after scrolling --\n%s\n", qPrintable(ask(src.constData())));
		// HYDRA_SHOT=<file.png>: then wait, go further down, and keep a
		// picture of the window as it stands.
		if (!qEnvironmentVariableIsEmpty("HYDRA_SHOT")) {
			spin(15000);
			ask("window.scrollBy(0, innerHeight * 4), 'scrolled'");
			spin(6000);
			std::printf("-- later, further down --\n%s\n", qPrintable(ask(src.constData())));
			window.grab().save(QString::fromLocal8Bit(qgetenv("HYDRA_SHOT")));
		}
		window.close();
		spin(300);
		return 0;
	}
	std::printf("%s\n", qPrintable(ask(k_start)));
	// What each frame is told the browser is: YouTube's the engine's own,
	// any other the corrected string (#youtube-engine-name).
	{
		QString top;
		bool done = false;
		view->page()->runJavaScript(QStringLiteral("navigator.userAgent"), [&](const QVariant &r) { top = r.toString(); done = true; });
		for (int i = 0; i < 100 && !done; ++i)
			spin(50);
		std::printf("page's navigator.userAgent: %s\n", qPrintable(top));
		std::printf("player's navigator.userAgent: %s\n", qPrintable(ask("navigator.userAgent")));
	}
	std::printf("refused while loading:\n");
	for (const QString &r : log.refused)
		std::printf("        refused %s\n", qPrintable(r));
	log.refused.clear();
	for (int t = 0; t <= seconds; t += 10) {
		std::printf("%4d s: %s; video requests %d, refused %d\n", t, qPrintable(ask(k_sample)),
		            log.video_asked, log.video_refused);
		for (const QString &r : log.refused)
			std::printf("        refused %s\n", qPrintable(r));
		log.refused.clear();
		spin(10000);
	}
	window.close();
	spin(300);
	return 0;
}
