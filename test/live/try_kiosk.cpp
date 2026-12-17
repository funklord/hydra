// A kiosk with somebody at it, on the real engine (architecture sec 8):
//
//   * using the page puts off the return to the home page, and leaving it
//     alone does not;
//   * the pointer is hidden over the page, whatever the page asks for;
//   * with input turned off, nothing a visitor does reaches the page.
#include "kiosk_controller.h"
#include "policy_engine.h"
#include "qtwebengine_factory.h"
#include "request_filter.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QHash>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QScreen>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QWebEngineView>
#include <QWheelEvent>
#include <cstdio>

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const QString &w) {
	ok ? ++g_pass : ++g_fail;
	std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", qPrintable(w));
}
static void section(const char *n) { std::printf("\n== %s ==\n", n); }
static void spin(int ms) {
	QEventLoop l;
	QTimer::singleShot(ms, &l, &QEventLoop::quit);
	l.exec();
}
static QString js(QWebEnginePage *p, const QString &code) {
	QString out;
	QEventLoop l;
	p->runJavaScript(code, [&](const QVariant &v) { out = v.toString(); l.quit(); });
	QTimer::singleShot(4000, &l, &QEventLoop::quit);
	l.exec();
	return out;
}

int main(int argc, char **argv) {
	std::setvbuf(stdout, nullptr, _IOLBF, 0);
	QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
	QApplication app(argc, argv);
	// Served, as a page from a disk runs no script here.
	QHash<QByteArray, QByteArray> pages;
	QTcpServer server;
	server.listen(QHostAddress::LocalHost);
	QObject::connect(&server, &QTcpServer::newConnection, [&] {
		QTcpSocket *s = server.nextPendingConnection();
		QObject::connect(s, &QTcpSocket::readyRead, s, [&pages, s] {
			const QByteArray body = pages.value(s->readAll().split(' ').value(1).mid(1));
			s->write("HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nContent-Length: " + QByteArray::number(body.size()) +
			         "\r\nConnection: close\r\n\r\n" + body);
			s->disconnectFromHost();
		});
	});
	const auto page = [&](const char *name, const QByteArray &body) {
		pages.insert(name, body);
		return QUrl(QString("http://127.0.0.1:%1/%2").arg(server.serverPort()).arg(name));
	};
	const QUrl home = page("home.html", "<title>home</title>home");
	const QUrl used = page("used.html", "<title>used</title><body style='margin:0;height:5000px;cursor:pointer'>"
	                                    "<script>window.n=0;for(const e of ['mousedown','keydown','wheel','touchstart'])"
	                                    "addEventListener(e,()=>++n)</script>used");
	policy_engine policy;
	request_filter filter(&policy);
	qtwebengine_factory factory(&filter, true);
	auto *back = new QWidget;
	back->resize(800, 600);
	back->show();
	web_view_backend *v = factory.create_view(back);
	auto *view = qobject_cast<QWebEngineView *>(v->widget());
	kiosk_controller kiosk;
	const auto begin = [&](int idle, bool input) {
		kiosk_config c;
		c.home = home;
		c.idle_reset_seconds = idle;
		c.disable_input = !input;
		kiosk.set_config(c);
		kiosk.enter(v, back);
		v->load(used);
		spin(1800);
	};
	const auto target = [&] { return view->focusProxy() ? view->focusProxy() : static_cast<QWidget *>(view); };
	const auto click = [&] {
		const QPoint at(60, 60);
		for (auto type : { QEvent::MouseButtonPress, QEvent::MouseButtonRelease }) {
			QMouseEvent e(type, at, target()->mapToGlobal(at), Qt::LeftButton,
			              type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
			QApplication::sendEvent(target(), &e);
		}
	};
	const auto key = [&] {
		QKeyEvent down(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier, "a"), up(QEvent::KeyRelease, Qt::Key_A, Qt::NoModifier, "a");
		QApplication::sendEvent(target(), &down);
		QApplication::sendEvent(target(), &up);
	};
	const auto wheel = [&] {
		QWheelEvent e(QPointF(60, 60), target()->mapToGlobal(QPointF(60, 60)), QPoint(), QPoint(0, -120), Qt::NoButton,
		              Qt::NoModifier, Qt::NoScrollPhase, false);
		QApplication::sendEvent(target(), &e);
	};

	section("where it starts, and as whom");
	{
		view_settings own;
		own.javascript = false;
		own.popups = true;
		v->apply_settings(own);
		v->load(used);
		spin(2500);
		kiosk_config c;
		c.home = home;
		kiosk.set_config(c);
		kiosk.enter(v, back);
		for (int i = 0; i < 40 && view->url() != home; ++i)
			spin(100);
		check(view->url() == home, "at the home page it was given: " + view->url().fileName());
		spin(300);
		check(view->size() == QGuiApplication::primaryScreen()->size(), QString("filling the screen, with no window manager to "
		      "make it: %1 by %2").arg(view->width()).arg(view->height()));
		const view_settings has = v->applied_settings();
		check(!has.javascript && has.popups && !has.scrollbars, "with the site's own settings, and no scrollbars");
		kiosk.exit();
		check(v->applied_settings().scrollbars && !v->applied_settings().javascript, "which it has back afterwards, bars too");
		own.javascript = true;
		v->apply_settings(own);
	}

	section("somebody at the page");
	struct { const char *what; std::function<void()> act; } ways[] = {
		{ "clicking", click }, { "typing", key }, { "scrolling", wheel } };
	for (const auto &w : ways) {
		begin(3, true);
		QElapsedTimer t;
		t.start();
		while (t.elapsed() < 7000) {
			w.act();
			spin(700);
		}
		const QString at = view->url().fileName();
		check(at == "used.html", QString("%1, they are left where they are: %2").arg(w.what, at));
		spin(4500);
		check(view->url() == home, QString("and gone, it goes home: %1").arg(view->url().fileName()));
		kiosk.exit();
	}

	section("a link to a window of its own");
	const QUrl links = page("links.html", "<title>links</title><body style='margin:0'><a target=_blank href='home.html' "
	                                      "style='display:block;height:400px'>a link</a>");
	begin(0, true);
	v->load(links);
	// Pressed again if need be: the engine ignores a press on a page it has not
	// shown for long enough.
	for (int i = 0; i < 6 && view->url() != home; ++i) {
		spin(1500);
		click();
	}
	check(view->url() == home, QString("opens where they are, there being nowhere else: %1").arg(view->url().fileName()));
	kiosk.exit();

	section("the pointer");
	begin(0, true);
	{
		const QPoint at(80, 80);
		QMouseEvent e(QEvent::MouseMove, at, target()->mapToGlobal(at), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
		QApplication::sendEvent(target(), &e);
		spin(700);
		const QCursor *all = QGuiApplication::overrideCursor();
		const Qt::CursorShape over = all ? all->shape() : target()->cursor().shape();
		check(over == Qt::BlankCursor, QString("is hidden over a page that asks for a hand: shape %1").arg(int(over)));
	}
	kiosk.exit();
	spin(300);
	check(!QGuiApplication::overrideCursor() && target()->cursor().shape() != Qt::BlankCursor, "and is back when the kiosk is left");

	section("input turned off");
	begin(0, true);
	for (int i = 0; i < 4; ++i) {
		click();
		key();
		wheel();
		spin(700);
	}
	const int heard = js(view->page(), "n").toInt();
	check(heard >= 6, QString("on, the page hears them (the control): %1").arg(heard));
	kiosk.exit();
	begin(0, false);
	for (int i = 0; i < 4; ++i) {
		click();
		key();
		wheel();
		spin(700);
	}
	const QString off = js(view->page(), "n");
	check(off == "0", "off, it hears nothing: " + off);
	QKeyEvent esc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
	QApplication::sendEvent(target(), &esc);
	spin(300);
	check(!kiosk.active(), "and Esc still leaves");
	view->show();
	for (int i = 0; i < 4; ++i) {
		spin(700);
		click();
	}
	spin(500);
	check(js(view->page(), "n").toInt() >= 1, "after which the page is used as before");

	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
