// Whether a page can be woken by its own servers in this engine: the Push API,
// end to end, against a local page and the engine's real push service
// (project.md, #web-push).
//
//     ./test/build-make/try_push [send-script]
//
// A page on 127.0.0.1 registers a service worker, asks for notifications --
// granted here -- and subscribes with a VAPID key the driver made. It prints
// the push service's host and whether a subscription came back. With
// `send-script`, the driver then hands the subscription to it (python3, the
// web-push encryption and the VAPID signature) and waits for the service
// worker's `showNotification`, with no page of the site open by then: what a
// message on Messenger would be, if Messenger's worker is subscribed.
//
// It talks to the engine's push service (Firebase Cloud Messaging) over the
// network: that is the measurement. Nothing about any account is involved.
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
#include <QWebEngineNewWindowRequest>
#include <QWebEngineNotification>
#include <QWebEnginePage>
#include <QWebEnginePermission>
#include <QWebEngineProfile>
#include <QWebEngineView>

#include <cstdio>
#include <functional>
#include <memory>

static void spin(int ms) {
	QEventLoop l;
	QTimer::singleShot(ms, &l, &QEventLoop::quit);
	l.exec();
}

static bool until(const std::function<bool()> &pred, int ms) {
	for (int i = 0; i < ms / 100 && !pred(); ++i)
		spin(100);
	return pred();
}

class site : public QTcpServer {
public:
	QByteArray page, worker;
	QStringList asked;   // request lines, for the worker's openWindow

protected:
	void incomingConnection(qintptr fd) override {
		auto *s = new QTcpSocket(this);
		s->setSocketDescriptor(fd);
		connect(s, &QTcpSocket::readyRead, s, [this, s] {
			const QByteArray head = s->readAll();
			asked << QString::fromLatin1(head.left(head.indexOf(' ', 4)));
			const bool sw = head.startsWith("GET /sw.js");
			const QByteArray body = sw ? worker : page;
			s->write("HTTP/1.1 200 OK\r\nContent-Type: " +
			         QByteArray(sw ? "text/javascript" : "text/html") +
			         "\r\nCache-Control: no-store\r\nContent-Length: " +
			         QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
			s->disconnectFromHost();
		});
		connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
	}
};

int main(int argc, char *argv[]) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	QTemporaryDir home;
	QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
	QApplication app(argc, argv);
	const QString sender = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QString();

	// The VAPID key pair, from the sender script when there is one: it signs
	// with the private half, the page subscribes with the public.
	QByteArray vapid_public;
	if (!sender.isEmpty()) {
		QProcess p;
		p.start("python3", { "-I", sender, "keys", home.path() + "/vapid.pem" });
		p.waitForFinished(30000);
		vapid_public = p.readAllStandardOutput().trimmed();
		std::printf("vapid key: %s\n", vapid_public.isEmpty() ? "NONE" : "made");
		if (vapid_public.isEmpty())
			return 2;
	}

	site srv;
	srv.worker =
	  "self.addEventListener('push', function (e) {"
	  "  var t = e.data ? e.data.text() : '(empty)';"
	  "  e.waitUntil(self.registration.showNotification('pushed', { body: t }));"
	  "});"
	  // Facebook's worker opens the conversation when its notification is
	  // clicked; this one opens /opened, so the click can be followed.
	  "self.addEventListener('notificationclick', function (e) {"
	  "  e.notification.close();"
	  "  e.waitUntil(clients.openWindow('/opened'));"
	  "});";
	srv.page =
	  "<!doctype html><body><script>"
	  "function say(o){document.title='R:'+JSON.stringify(o);}"
	  "function key(b64){var s=atob(b64.replace(/-/g,'+').replace(/_/g,'/'));"
	  " var a=new Uint8Array(s.length);for(var i=0;i<s.length;++i)a[i]=s.charCodeAt(i);return a;}"
	  "if(!('serviceWorker' in navigator)||!('PushManager' in window)){say({err:'no push api'});}"
	  "else navigator.serviceWorker.register('/sw.js').then(function(){return navigator.serviceWorker.ready;})"
	  ".then(function(reg){return Notification.requestPermission().then(function(p){"
	  "  if(p!=='granted')throw new Error('permission '+p);"
	  "  return reg.pushManager.subscribe({userVisibleOnly:true,applicationServerKey:key('" +
	  vapid_public + "')});});})"
	  ".then(function(sub){say({sub:sub.toJSON()});})"
	  ".catch(function(e){say({err:String(e)});});"
	  "</script></body>";
	srv.listen(QHostAddress::LocalHost, 0);
	const QUrl url(QString("http://127.0.0.1:%1/").arg(srv.serverPort()));

	QWebEngineProfile profile(QStringLiteral("push-probe"));
	profile.setPersistentStoragePath(home.path() + "/profile");
	profile.setCachePath(home.path() + "/cache");
	// Off unless asked for, per profile (Qt's push example): without it the
	// subscription fails "push service not available" whatever the build.
	profile.setPushServiceEnabled(true);
	QString shown;
	std::shared_ptr<QWebEngineNotification> held;
	profile.setNotificationPresenter([&shown, &held](std::unique_ptr<QWebEngineNotification> n) {
		shown = n->title() + " | " + n->message();
		n->show();
		held = std::move(n);
	});
	// HYDRA_PUSH_IDLE=1: push on, nothing subscribes, and the process sits
	// for 25 s -- so what an enabled push service does on its own can be
	// watched from outside (`ss -tnp`).
	if (qEnvironmentVariableIntValue("HYDRA_PUSH_IDLE") == 1) {
		QWebEnginePage idle(&profile);
		idle.load(QUrl(QStringLiteral("about:blank")));
		std::printf("idle with push on, pid %lld\n", (long long)QCoreApplication::applicationPid());
		spin(25000);
		std::printf("done\n");
		return 0;
	}
	QString result;
	{
		auto *page = new QWebEnginePage(&profile);
		QObject::connect(page, &QWebEnginePage::permissionRequested, [](QWebEnginePermission p) {
			std::printf("permission asked: %d, granted\n", int(p.permissionType()));
			p.grant();
		});
		QObject::connect(page, &QWebEnginePage::titleChanged, [&result](const QString &t) {
			if (t.startsWith("R:"))
				result = t.mid(2);
		});
		QWebEngineView v;
		v.setPage(page);
		v.resize(400, 300);
		v.show();
		page->load(url);
		until([&] { return !result.isEmpty(); }, 30000);
		const QJsonObject o = QJsonDocument::fromJson(result.toUtf8()).object();
		if (o.contains("err")) {
			std::printf("subscribe: failed: %s\n", qPrintable(o.value("err").toString()));
			v.setPage(nullptr);
			delete page;
			return 1;
		}
		const QJsonObject sub = o.value("sub").toObject();
		std::printf("subscribe: %s, push service %s\n",
		            sub.isEmpty() ? "nothing came back" : "subscribed",
		            qPrintable(QUrl(sub.value("endpoint").toString()).host()));
		if (sub.isEmpty()) {
			v.setPage(nullptr);
			delete page;
			return 1;
		}
		QFile f(home.path() + "/sub.json");
		f.open(QIODevice::WriteOnly);
		f.write(QJsonDocument(sub).toJson(QJsonDocument::Compact));
		f.close();
		// The page goes: what follows reaches the worker alone -- unless
		// HYDRA_PUSH_KEEP_PAGE=1, to see whether the click needs one.
		if (qEnvironmentVariableIntValue("HYDRA_PUSH_KEEP_PAGE") != 1) {
			v.setPage(nullptr);
			delete page;
		} else {
			// Kept for the rest of the run, in a view of its own; the
			// process ends without tearing it down.
			QObject::connect(page, &QWebEnginePage::newWindowRequested, [](QWebEngineNewWindowRequest &r) {
				std::printf("the page was asked for a new window: %s\n",
				            qPrintable(r.requestedUrl().path()));
			});
			v.setPage(nullptr);
			auto *kept = new QWebEngineView;
			kept->setPage(page);
			kept->show();
		}
	}
	if (sender.isEmpty()) {
		std::printf("done (no sender given)\n");
		return 0;
	}
	spin(2000);
	QProcess p;
	p.setProcessChannelMode(QProcess::ForwardedChannels);
	p.start("python3", { "-I", sender, "send", home.path() + "/vapid.pem",
	                     home.path() + "/sub.json", "hello from the push service" });
	const bool sent = p.waitForFinished(30000) && p.exitCode() == 0;
	std::printf("sent: %s\n", sent ? "yes" : "no");
	const bool arrived = until([&] { return !shown.isEmpty(); }, 60000);
	std::printf("the worker showed a notification with no page open: %s (%s)\n",
	            arrived ? "yes" : "no", qPrintable(shown));
	// The click, as a person's would reach it: does the worker's openWindow
	// go anywhere when no page of the site is open?
	if (arrived && held) {
		const qsizetype before = srv.asked.size();
		held->click();
		const bool opened = until([&] {
			for (qsizetype i = before; i < srv.asked.size(); ++i)
				if (srv.asked.at(i).endsWith("/opened"))
					return true;
			return false;
		}, 10000);
		std::printf("clicked: the worker's openWindow %s\n",
		            opened ? "loaded /opened" : "loaded nothing");
	}
	std::printf("done\n");
	return arrived ? 0 : 1;
}
