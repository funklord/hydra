// The README's picture of the browser, made from the current build.
//
//   make screenshots
//
// `harmonization.md` asks a program somebody looks at to carry a picture of
// itself in its README, made by a target rather than by hand so the next
// person can make it again. This is that target's program: the main window
// over the demo set the Play listing already photographs
// (`android/assets/store/`), with one page open, grabbed in-process with
// `QWidget::grab()` and written to `doc/screenshot/hydra.png`.
//
// **Demo data only.** The tree, the pages and their titles are the store set,
// written for publishing; the profile is the test-mode one `live_paths.cpp`
// gives every driver, so nothing of the person's is read, and the theme is
// pinned to Light rather than taken from whatever desktop runs this.
//
// **How the demo site is served without DNS or root.** The tree names
// `https://hydra.example/`, which resolves nowhere (`.example` is reserved);
// on Android `HydraWebView` serves it from the package. Here Chromium is told
// to send everything through a proxy this process runs, which accepts a
// CONNECT to `hydra.example:443` alone, speaks TLS inside it with a
// certificate made for this run, and answers from the store directory -- so
// a page that reached for anything else would show as missing rather than
// fetch. `--proxy-server` and `--ignore-certificate-errors` are one token
// each, which matters: Qt splits `QTWEBENGINE_CHROMIUM_FLAGS` on spaces, so
// `--host-resolver-rules` with its `MAP a b` cannot be passed that way.
// HTTPS rather than plain HTTP because the address bar marks plain HTTP as
// not secure, and the picture would then show a warning no real use of the
// demo has.
//
// Bounded: every wait has a ceiling, and the run fails, writing nothing,
// when the page does not finish loading -- a picture of a half-drawn page is
// worse than the old one.
#include "main_window.h"
#include "policy_engine.h"
#include "qtwebengine_factory.h"
#include "request_filter.h"
#include "settings_dialog.h"   // settings_store
#include "theme.h"

#include <QAbstractItemModel>
#include <QApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QLineEdit>
#include <QProcess>
#include <QLabel>
#include <QSslCertificate>
#include <QSslKey>
#include <QSslSocket>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QTreeView>
#include <cstdio>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

static void spin(int ms) {
	QEventLoop l;
	QTimer::singleShot(ms, &l, &QEventLoop::quit);
	l.exec();
}

// A free loopback port, found before Qt exists: the proxy flag has to be in
// the environment before the engine starts, and the server listens on it
// once there is an application. Released and re-bound, so another process
// could take it in between; the run then fails to listen and says so.
static int free_port() {
	const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
	if (fd < 0)
		return 0;
	sockaddr_in a{};
	a.sin_family      = AF_INET;
	a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	socklen_t len = sizeof a;
	int port = 0;
	if (::bind(fd, reinterpret_cast<sockaddr *>(&a), sizeof a) == 0 &&
	    ::getsockname(fd, reinterpret_cast<sockaddr *>(&a), &len) == 0)
		port = ntohs(a.sin_port);
	::close(fd);
	return port;
}

// A certificate for this run, made with openssl rather than committed: a
// private key in a repository is a thing somebody eventually trusts.
static bool make_cert(const QString &dir, QSslCertificate *cert, QSslKey *key) {
	const QString c = dir + "/readme-cert.pem", k = dir + "/readme-key.pem";
	QProcess p;
	p.start("openssl", { "req", "-x509", "-newkey", "rsa:2048", "-nodes",
	                     "-keyout", k, "-out", c, "-days", "2",
	                     "-subj", "/CN=hydra.example",
	                     "-addext", "subjectAltName=DNS:hydra.example" });
	if (!p.waitForFinished(20000) || p.exitCode() != 0)
		return false;
	QFile cf(c), kf(k);
	if (!cf.open(QIODevice::ReadOnly) || !kf.open(QIODevice::ReadOnly))
		return false;
	*cert = QSslCertificate(cf.readAll());
	*key  = QSslKey(kf.readAll(), QSsl::Rsa);
	return !cert->isNull() && !key->isNull();
}

// The proxy: a CONNECT to `hydra.example:443`, then TLS, then requests for
// the files in `dir`. Anything else is refused and counted.
class demo_proxy : public QTcpServer {
public:
	QString         dir;
	QSslCertificate cert;
	QSslKey         key;
	int             served  = 0;
	int             refused = 0;

protected:
	void incomingConnection(qintptr fd) override {
		auto *sock = new QSslSocket(this);
		sock->setSocketDescriptor(fd);
		auto *buffer = new QByteArray;
		connect(sock, &QSslSocket::readyRead, sock, [this, sock, buffer] {
			*buffer += sock->readAll();
			while (buffer->contains("\r\n\r\n")) {
				const int head = buffer->indexOf("\r\n\r\n") + 4;
				const QList<QByteArray> line =
				  buffer->left(buffer->indexOf("\r\n")).split(' ');
				buffer->remove(0, head);
				if (!sock->isEncrypted()) {
					if (line.value(0) == "CONNECT" && line.value(1) == "hydra.example:443") {
						sock->write("HTTP/1.1 200 Connection established\r\n\r\n");
						sock->setLocalCertificate(cert);
						sock->setPrivateKey(key);
						sock->startServerEncryption();
					} else {
						++refused;
						sock->write("HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\n"
						             "Connection: close\r\n\r\n");
						sock->disconnectFromHost();
					}
					return;
				}
				answer(sock, line.value(0), QString::fromUtf8(line.value(1)));
			}
		});
		connect(sock, &QSslSocket::disconnected, sock, [sock, buffer] {
			delete buffer;
			sock->deleteLater();
		});
	}

private:
	void answer(QSslSocket *sock, const QByteArray &method, QString name) {
		name = QUrl(name).path().mid(1);
		if (name.isEmpty())
			name = "index.html";
		QFile f(QDir(dir).filePath(name));
		if (method != "GET" || name.contains("..") || name.contains('/') ||
		    !f.open(QIODevice::ReadOnly)) {
			++refused;
			sock->write("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n");
			return;
		}
		++served;
		const QByteArray body = f.readAll();
		const QByteArray type = name.endsWith(".css") ? "text/css"
		                                              : "text/html; charset=utf-8";
		sock->write("HTTP/1.1 200 OK\r\nContent-Type: " + type +
		             "\r\nContent-Length: " + QByteArray::number(body.size()) +
		             "\r\n\r\n" + body);
	}
};

int main(int argc, char *argv[]) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	const int port = free_port();
	if (!port) {
		std::printf("screenshot: no free loopback port\n");
		return 1;
	}
	QByteArray flags = qgetenv("QTWEBENGINE_CHROMIUM_FLAGS");
	flags += (flags.isEmpty() ? "" : " ") +
	         QByteArray("--ignore-certificate-errors --proxy-server=http://127.0.0.1:") +
	         QByteArray::number(port);
	qputenv("QTWEBENGINE_CHROMIUM_FLAGS", flags);
	QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
	QApplication app(argc, argv);

	const QString root = QString::fromLocal8Bit(qgetenv("HYDRA_ROOT"));
	const QString out  = QString::fromLocal8Bit(qgetenv("HYDRA_SCREENSHOT"));
	const QString scratch = QString::fromLocal8Bit(qgetenv("HYDRA_TEST_OUT"));
	if (root.isEmpty() || out.isEmpty() || scratch.isEmpty()) {
		std::printf("screenshot: HYDRA_ROOT, HYDRA_SCREENSHOT and HYDRA_TEST_OUT "
		             "must name the tree, the picture and a scratch directory\n");
		return 2;
	}
	demo_proxy proxy;
	proxy.dir = root + "/android/assets/store";
	QDir().mkpath(scratch);
	if (!make_cert(scratch, &proxy.cert, &proxy.key)) {
		std::printf("screenshot: openssl could not make a certificate\n");
		return 1;
	}
	if (!proxy.listen(QHostAddress::LocalHost, quint16(port))) {
		std::printf("screenshot: could not listen on %d\n", port);
		return 1;
	}

	QFile seed(proxy.dir + "/tree.txt");
	if (!seed.open(QIODevice::ReadOnly)) {
		std::printf("screenshot: no demo tree at %s\n", qPrintable(seed.fileName()));
		return 1;
	}
	// Copied, because the window saves the tree it loads.
	const QString tree = scratch + "/readme-tree.txt";
	QFile tf(tree);
	if (!tf.open(QIODevice::WriteOnly | QIODevice::Truncate))
		return 1;
	tf.write(seed.readAll());
	tf.close();

	theme::install_icon_style();
	theme::set_web_engine_scheme(Qt::ColorScheme::Light);
	theme::apply(theme::choice::light);
	theme::apply_icon_theme(Qt::ColorScheme::Light);

	policy_engine       policy;
	request_filter      filter(&policy);
	qtwebengine_factory factory(&filter);
	main_window w(&factory, &policy, &filter);
	w.load_tree(tree);
	w.resize(1200, 760);
	w.show();
	spin(1500);

	QTreeView *tv = w.findChild<QTreeView *>();
	QLineEdit *address = nullptr;
	for (QLineEdit *e : w.findChildren<QLineEdit *>())
		if (e->placeholderText() == "Address")
			address = e;
	if (!tv || !address) {
		std::printf("screenshot: the window has no tree or no address bar\n");
		return 1;
	}
	tv->expandAll();
	const QModelIndexList hits = tv->model()->match(
	  tv->model()->index(0, 0), Qt::DisplayRole, "Tide pools", 1,
	  Qt::MatchStartsWith | Qt::MatchRecursive);
	if (hits.isEmpty()) {
		std::printf("screenshot: the demo tree has no \"Tide pools\" page\n");
		return 1;
	}
	tv->setCurrentIndex(hits.first());
	emit tv->activated(hits.first());

	// Loaded is the address bar on the page and the proxy having served it
	// and its stylesheet; then a moment for the engine to paint.
	bool loaded = false;
	for (int waited = 0; waited < 20000 && !loaded; waited += 200) {
		spin(200);
		loaded = address->text().contains("hydra.example") && proxy.served >= 2;
	}
	if (!loaded) {
		std::printf("screenshot: the page did not load in 20 s (address \"%s\", "
		             "%d served, %d refused); nothing written\n",
		             qPrintable(address->text()), proxy.served, proxy.refused);
		return 1;
	}
	spin(2500);
	// The tree is saved soon after a page opens, and a label in the status
	// bar says "Saving..." while it is; a picture should not.
	const auto saving = [&w] {
		for (QLabel *l : w.findChildren<QLabel *>())
			if (l->isVisible() && l->text().startsWith("Saving"))
				return true;
		return false;
	};
	for (int waited = 0; waited < 10000 && saving(); waited += 200)
		spin(200);

	QDir().mkpath(QFileInfo(out).absolutePath());
	if (!w.grab().save(out)) {
		std::printf("screenshot: could not write %s\n", qPrintable(out));
		return 1;
	}
	std::printf("screenshot: %dx%d to %s (%d served, %d refused)\n", w.width(),
	             w.height(), qPrintable(out), proxy.served, proxy.refused);
	return 0;
}
