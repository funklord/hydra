// A login kept from an earlier run is in Hydra's own jar after a restart.
//
// The engine sends a stored cookie to its site after a restart and announces
// it to nobody (measured 2026-12-16, Qt WebEngine 6.10.2), so a jar that only
// listened was empty: no login for a stream's replay, none for yt-dlp
// (project.md, #youtube-bot-check). Two runs of the real factory on one
// profile in a home of their own -- this program starting itself -- and a
// server here that sees what each sent.
#include "policy_engine.h"
#include "qtwebengine_factory.h"
#include "request_filter.h"

#include <QApplication>
#include <QEventLoop>
#include <QProcess>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <QWebEnginePage>
#include <cstdio>

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const QString &w) {
	ok ? ++g_pass : ++g_fail;
	std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", qPrintable(w));
}
static void spin(int ms) {
	QEventLoop l;
	QTimer::singleShot(ms, &l, &QEventLoop::quit);
	l.exec();
}

// One run of the browser: what the jar holds for the site before any page is
// opened, then the page.
static int one_run(const QUrl &site) {
	policy_engine policy;
	request_filter filter(&policy);
	{
		qtwebengine_factory factory(&filter);
		std::printf("jar=%s\n", qPrintable(factory.cookie_header_for(site)));
		std::fflush(stdout);
		QWebEnginePage page(factory.profile());
		page.load(site);
		spin(4000);
	}
	return 0;
}

int main(int argc, char **argv) {
	if (argc == 3 && qstrcmp(argv[1], "--run") == 0) {
		QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
		QApplication app(argc, argv);
		return one_run(QUrl(QString::fromLocal8Bit(argv[2])));
	}
	QCoreApplication app(argc, argv);
	QTemporaryDir home;
	QTcpServer server;
	QStringList sent;   // the Cookie header of each page asked for
	if (!home.isValid() || !server.listen(QHostAddress::LocalHost)) {
		std::printf("no scratch home or no port\n");
		return 2;
	}
	QObject::connect(&server, &QTcpServer::newConnection, [&] {
		QTcpSocket *s = server.nextPendingConnection();
		QObject::connect(s, &QTcpSocket::readyRead, s, [&sent, s] {
			const QByteArray head = s->readAll();
			if (head.startsWith("GET / ")) {
				QString cookie;
				for (const QByteArray &line : head.split('\n'))
					if (line.toLower().startsWith("cookie:"))
						cookie = QString::fromUtf8(line.mid(7)).trimmed();
				sent << cookie;
			}
			s->write("HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nContent-Length: 4\r\nConnection: close\r\n"
			         "Set-Cookie: login=abc; Max-Age=900000; HttpOnly; Path=/\r\n\r\n<p>x");
			s->disconnectFromHost();
		});
	});
	const QString site = QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort());
	const auto run = [&] {
		QProcess p;
		QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
		env.insert("HOME", home.path());
		env.remove("XDG_DATA_HOME");
		env.remove("XDG_CONFIG_HOME");
		env.remove("XDG_CACHE_HOME");
		p.setProcessEnvironment(env);
		QEventLoop wait;
		QObject::connect(&p, &QProcess::finished, &wait, &QEventLoop::quit);
		QTimer::singleShot(60000, &wait, &QEventLoop::quit);
		p.start(QCoreApplication::applicationFilePath(), { "--run", site });
		wait.exec();
		if (p.state() != QProcess::NotRunning) {
			p.kill();
			p.waitForFinished(3000);
		}
		for (const QByteArray &line : p.readAllStandardOutput().split('\n'))
			if (line.startsWith("jar="))
				return QString::fromUtf8(line.mid(4));
		return QStringLiteral("(no answer)");
	};
	const QString first = run(), second = run();
	check(first.isEmpty(), QString("a new profile has no cookie for the site (\"%1\")").arg(first));
	check(sent.value(0).isEmpty() && sent.value(1) == "login=abc",
	      QString("after a restart the engine sends the login it kept (\"%1\")").arg(sent.value(1)));
	check(second == "login=abc", QString("and Hydra's jar has it before any page is opened (\"%1\")").arg(second));
	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
