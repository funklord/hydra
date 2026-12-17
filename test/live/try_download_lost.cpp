// A page's download whose connection is lost for good says so and can be gone
// on with (project.md #download-lost), in the real shell: a server that hangs
// up on every try, more often than the engine tries, and then does not.
#include "download_manager.h"
#include "shell_fixture.h"

#include <QApplication>
#include <QFile>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>

using namespace shell;

template <typename F> static bool until(int ms, F f) {
	for (int waited = 0; waited < ms; waited += 100) {
		if (f())
			return true;
		spin(100);
	}
	return f();
}

int main(int argc, char **argv) {
	std::setvbuf(stdout, nullptr, _IOLBF, 0);
	QTemporaryDir dir;
	QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
	QApplication app(argc, argv);
	app.setApplicationName("Hydra");
	QByteArray all;
	for (int i = 0; i < 1000000; ++i)
		all += QByteArray::number(i % 10000).rightJustified(4, '0');
	bool hang_up = true, slow = false;
	int tries = 0;
	QTcpServer server;
	server.listen(QHostAddress::LocalHost);
	QObject::connect(&server, &QTcpServer::newConnection, [&] {
		QTcpSocket *s = server.nextPendingConnection();
		QObject::connect(s, &QTcpSocket::readyRead, s, [&, s] {
			const QByteArray head = s->readAll();
			if (!head.startsWith("GET /")) return;
			if (!head.startsWith("GET /file")) {
				const QByteArray page = "<title>p</title><a href=/file>file</a>";
				s->write("HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nConnection: close\r\nContent-Length: " +
				         QByteArray::number(page.size()) + "\r\n\r\n" + page);
				return s->disconnectFromHost();
			}
			++tries;
			const int at = head.toLower().indexOf("range: bytes=");
			const qint64 from = at > 0 ? head.mid(at + 13).split('-').value(0).toLongLong() : 0;
			const QByteArray rest = all.mid(from);
			s->write((from ? "HTTP/1.1 206 Partial Content\r\nContent-Range: bytes " + QByteArray::number(from) + "-3999999/4000000\r\n"
			               : QByteArray("HTTP/1.1 200 OK\r\n")) +
			         "ETag: \"a\"\r\nAccept-Ranges: bytes\r\nContent-Type: application/octet-stream\r\n"
			         "Content-Disposition: attachment; filename=lost.bin\r\nContent-Length: " + QByteArray::number(rest.size()) + "\r\n\r\n");
			if (hang_up) {
				s->write(rest.left(rest.size() / 2));
				s->flush();
				QTimer::singleShot(300, s, [s] { s->abort(); });
			} else if (slow) {
				auto *drip = new QTimer(s);
				auto sent = std::make_shared<qint64>(0);
				QObject::connect(drip, &QTimer::timeout, s, [s, rest, sent] {
					if (*sent >= rest.size())
						return s->disconnectFromHost();
					s->write(rest.mid(*sent, 100000));
					*sent += 100000;
				});
				drip->start(100);
			} else {
				s->write(rest);
				s->disconnectFromHost();
			}
		});
	});
	const QString base = QString("http://127.0.0.1:%1/").arg(server.serverPort());
	policy_engine policy;
	request_filter filter(&policy);
	qtwebengine_factory factory(&filter, true);
	main_window w(&factory, &policy, &filter);
	w.load_tree(dir.filePath("tree.txt"));
	w.show();
	auto *downloads = w.findChild<download_manager *>();
	w.open_argument(QUrl(base));
	spin(2000);
	const auto last = [&] { return downloads->jobs().isEmpty() ? download_job() : downloads->jobs().last(); };
	const auto whole = [&](const QString &path) {
		QFile f(path);
		return f.open(QIODevice::ReadOnly) && f.readAll() == all;
	};

	section("the connection lost for good");
	w.open_argument(QUrl(base + "file"));
	const bool stopped = until(25000, [&] { return last().status == download_state::paused; });
	check(stopped && tries >= 2, QString("after the engine's own %1 tries the row says it has stopped").arg(tries));
	check(last().detail.contains("connection was lost"), "and why: " + last().detail);
	const qint64 had = last().received;
	check(had > 0 && had < all.size(), QString("with what had come: %1").arg(had));
	hang_up = false;
	downloads->unpause(last().id);
	const bool done = until(15000, [&] { return last().status == download_state::done; });
	check(done && last().detail.isEmpty(), "Resume goes on to the end");
	check(whole(last().path), "and the file is whole: " + last().path);
	QFile::remove(last().path);

	section("paused by the person");
	slow = true;
	w.open_argument(QUrl(base + "file?2"));
	until(8000, [&] { return last().received > 300000 && !last().terminal(); });
	downloads->pause(last().id);
	const bool held = until(4000, [&] { return last().status == download_state::paused; });
	spin(500);
	const qint64 at = last().received;
	spin(1500);
	check(held && last().received == at, QString("it stands still: %1").arg(at));
	slow = false;
	downloads->unpause(last().id);
	const bool finished = until(20000, [&] { return last().status == download_state::done; });
	check(finished && whole(last().path), "and goes on to a whole file");
	QFile::remove(last().path);
	return report();
}
