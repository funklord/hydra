// Messenger read in the background only for somebody who uses it (project.md
// #messenger-quiet): nothing is loaded where no conversation was ever read, and
// a page that turns out to be a sign-in is let go, not loaded again and again.
// A server here stands in for Facebook, and its count of requests is the proof.
#include "data_dirs.h"
#include "message_store.h"
#include "shell_fixture.h"

#include <QApplication>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>

using namespace shell;

int main(int argc, char **argv) {
	std::setvbuf(stdout, nullptr, _IOLBF, 0);
	QTemporaryDir dir;
	QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
	QApplication app(argc, argv);
	app.setApplicationName("Hydra");
	// A store of its own, or an earlier run's would decide.
	data_dirs::redirect(dir.filePath("data"), dir.filePath("cache"));
	QDir().mkpath(dir.filePath("data"));
	QStringList asked;
	QTcpServer server;
	server.listen(QHostAddress::LocalHost);
	QObject::connect(&server, &QTcpServer::newConnection, [&] {
		QTcpSocket *s = server.nextPendingConnection();
		QObject::connect(s, &QTcpSocket::readyRead, s, [s, &asked] {
			const QByteArray path = s->readAll().split(' ').value(1);
			asked << QString::fromLatin1(path);
			const bool login = path.startsWith("/login");
			const QByteArray body = login ? "<title>Log in</title>Log in" : "";
			s->write((login ? "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n"
			                : "HTTP/1.1 302 Found\r\nLocation: /login/\r\n") +
			         QByteArray("Connection: close\r\nContent-Length: ") + QByteArray::number(body.size()) +
			         "\r\n\r\n" + body);
			s->disconnectFromHost();
		});
	});
	qputenv("HYDRA_SITE_APPS_BASE", QByteArray("http://127.0.0.1:") + QByteArray::number(server.serverPort()) + "/");
	policy_engine policy;
	request_filter filter(&policy);
	qtwebengine_factory factory(&filter, true);
	const auto hidden_pages = [] {
		int n = 0;
		for (QWidget *t : QApplication::topLevelWidgets())
			n += t->size() == QSize(1400, 2400);
		return n;
	};

	section("nobody has used Messenger here");
	{
		main_window w(&factory, &policy, &filter);
		w.load_tree(dir.filePath("tree.txt"));
		w.show();
		spin(13000);   // the background reading starts ten seconds in
		check(settings_store::messenger_background() && asked.isEmpty() && !hidden_pages(),
		      QString("with background reading on, nothing is asked of Facebook (%1 requests)").arg(asked.size()));
	}

	section("a conversation was read once, and the sign-in has ended");
	{
		message_store store;
		site_thread ana;
		ana.id = "100";
		ana.title = "Ana";
		store.take_threads("messenger", { ana });
		QString why;
		check(store.save_to_disk(&why), "a conversation is kept " + why);
		main_window w(&factory, &policy, &filter);
		w.load_tree(dir.filePath("tree.txt"));
		w.show();
		for (int i = 0; i < 100 && asked.filter("/login").isEmpty(); ++i)
			spin(200);
		check(!asked.filter("/login").isEmpty(), "it is read in the background, and comes to the sign-in: " + asked.join(' '));
		spin(2000);
		const int so_far = int(asked.size());
		check(!hidden_pages(), "whose page is let go");
		w.save_site_store(&why);
		spin(5000);
		check(asked.size() == so_far && so_far <= 4, QString("and not asked for again (%1 requests in all)").arg(asked.size()));
	}
	return report();
}
