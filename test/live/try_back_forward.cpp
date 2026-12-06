// Back and Forward while pages load slowly, in the real window (the holder,
// 2026-12-06: "when pressing back and forth it misses/skips steps sometimes
// when loading is slow"). A local server serves pages A to E, each answered
// after a delay the test sets; the test opens them in turn, then presses the
// window's own Back and Forward actions -- singly, twice in quick succession,
// and back-then-forward -- while a page is still loading, and says where the
// tab lands and what its history says.
//
//     QT_QPA_PLATFORM=offscreen ./test/build-make/try_back_forward
//
// No network. Bounded by its own deadline of three minutes.
#include "main_window.h"
#include "policy_engine.h"
#include "qtwebengine_factory.h"
#include "request_filter.h"
#include "theme.h"

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QHostAddress>
#include <QLineEdit>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <QWebEngineHistory>
#include <QWebEnginePage>
#include <QWebEngineView>
#include <cstdio>
#include <memory>

static void spin(int ms) {
	QEventLoop l;
	QTimer::singleShot(ms, &l, &QEventLoop::quit);
	l.exec();
}

static int g_fail = 0;
static void check(bool ok, const QString &what) {
	std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", qPrintable(what));
	g_fail += !ok;
}

// Pages /a ... /e, each titled by its letter, answered after `delay` ms.
class slow_server : public QTcpServer {
public:
	int delay = 0;
	QStringList asked;
	QString start() {
		return listen(QHostAddress::LocalHost, 0) ? QStringLiteral("http://127.0.0.1:%1").arg(serverPort()) : QString();
	}
protected:
	void incomingConnection(qintptr fd) override {
		auto *s = new QTcpSocket(this);
		s->setSocketDescriptor(fd);
		auto buf = std::make_shared<QByteArray>();
		connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
		connect(s, &QTcpSocket::readyRead, this, [this, s, buf] {
			*buf += s->readAll();
			if (!buf->contains("\r\n\r\n"))
				return;
			const QByteArray path = buf->split(' ').value(1);
			asked << QString::fromLatin1(path);
			const QByteArray letter = path.mid(1, 1).toUpper();
			QByteArray body = "<!doctype html><title>" + letter + "</title><p>page " + letter + "</p>";
			// /s: a page that adds two history entries of its own, as a
			// single-page site does.
			if (letter == "S")
				body += "<script>history.pushState({}, '', '/s#one'); history.pushState({}, '', '/s#two');</script>";
			QTimer::singleShot(delay, s, [s, body] {
				s->write("HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nCache-Control: no-store\r\nContent-Length: " +
				         QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
				s->flush();
				s->disconnectFromHost();
			});
		});
	}
};

int main(int argc, char *argv[]) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
	qtwebengine_factory::register_resource_scheme();
	QApplication app(argc, argv);
	QTimer::singleShot(180000, &app, [] {
		std::printf("deadline\n");
		QCoreApplication::exit(3);
	});
	slow_server server;
	const QString base = server.start();
	if (base.isEmpty())
		return 1;

	QTemporaryDir profile;
	const QString dir = profile.path();
	{
		QFile tf(dir + "/tree.txt");
		tf.open(QIODevice::WriteOnly);
		tf.write("- [p1] unopened | Pages | about:blank\n");
	}
	theme::apply(theme::choice::light);
	policy_engine policy;
	request_filter filter(&policy);
	qtwebengine_factory factory(&filter);
	main_window window(&factory, &policy, &filter);
	window.resize(1024, 700);
	window.load_tree(dir + "/tree.txt");
	window.show();
	spin(1000);

	QLineEdit *bar = nullptr;
	for (QLineEdit *e : window.findChildren<QLineEdit *>())
		if (!e->placeholderText().isEmpty()) { bar = e; break; }
	QAction *back = nullptr, *forward = nullptr;
	for (QAction *a : window.findChildren<QAction *>()) {
		const QString t = a->text().remove('&');
		if (t == "Back") back = a;
		if (t == "Forward") forward = a;
	}
	if (!bar || !back || !forward) {
		std::printf("no address bar or no Back/Forward (%d %d %d)\n", bar != nullptr, back != nullptr, forward != nullptr);
		return 1;
	}
	auto view = [&window]() -> QWebEngineView * {
		QWebEngineView *v = nullptr;
		for (QWebEngineView *w : window.findChildren<QWebEngineView *>())
			if (w->isVisible()) v = w;
		return v;
	};
	auto open = [&](const QString &letter) {
		bar->setText(base + "/" + letter);
		QMetaObject::invokeMethod(bar, "returnPressed");
		for (int i = 0; i < 100; ++i) {
			spin(50);
			if (view() && view()->title() == letter.toUpper())
				break;
		}
	};
	auto where = [&]() {
		QWebEngineView *v = view();
		if (!v)
			return QStringLiteral("(no view)");
		return QStringLiteral("%1 (history %2 of %3)").arg(v->title()).arg(v->history()->currentItemIndex() + 1)
		         .arg(v->history()->count());
	};
	// Pressed as a person would: the action, if it is enabled.
	auto press = [](QAction *a, const char *name) {
		std::printf("    press %s (%s)\n", name, a->isEnabled() ? "enabled" : "DISABLED");
		a->trigger();
	};
	auto settle = [&](int ms) { spin(ms); };

	for (const char *p : { "a", "b", "c", "d", "e" })
		open(QString::fromLatin1(p));
	std::printf("opened: %s\n", qPrintable(where()));
	check(where().startsWith("E (history 5 of 5"), "five pages, at E");

	server.delay = 2500;
	std::printf("\n== pages answer after 2.5 s ==\n");
	press(back, "Back");
	settle(4000);
	std::printf("  one Back, settled: %s\n", qPrintable(where()));
	check(where().startsWith("D"), "one Back, waited for: D");

	press(back, "Back");
	settle(300);
	press(back, "Back");
	settle(6000);
	std::printf("  two Backs 0.3 s apart, settled: %s\n", qPrintable(where()));
	check(where().startsWith("B"), "two Backs while the first loads: two steps, B");

	press(forward, "Forward");
	settle(300);
	press(forward, "Forward");
	settle(6000);
	std::printf("  two Forwards 0.3 s apart, settled: %s\n", qPrintable(where()));
	check(where().startsWith("D"), "two Forwards while the first loads: two steps, D");

	press(back, "Back");
	settle(300);
	press(forward, "Forward");
	settle(6000);
	std::printf("  Back then Forward 0.3 s apart, settled: %s\n", qPrintable(where()));
	check(where().startsWith("D"), "Back then Forward while the Back loads: back where it was, D");

	press(back, "Back");
	settle(1200);
	press(back, "Back");
	settle(1200);
	press(back, "Back");
	settle(7000);
	std::printf("  three Backs 1.2 s apart, settled: %s\n", qPrintable(where()));
	check(where().startsWith("A"), "three Backs while each loads: three steps, A");

	// **Back while a page newly asked for is still loading.**
	server.delay = 0;
	for (const char *p : { "b", "c" })
		open(QString::fromLatin1(p));
	std::printf("\n  at %s\n", qPrintable(where()));
	server.delay = 4000;
	bar->setText(base + "/d");
	QMetaObject::invokeMethod(bar, "returnPressed");
	settle(800);
	std::printf("  D asked for, still loading: %s, address bar %s\n", qPrintable(where()), qPrintable(bar->text()));
	press(back, "Back");
	settle(6000);
	std::printf("  Back while D loads, settled: %s\n", qPrintable(where()));
	check(where().startsWith("C"), "Back while a new page loads stays on the page it was asked from, C");
	check(bar->text().endsWith("/c"), QString("and the address bar says so (%1)").arg(bar->text()));

	// **A page that adds its own history entries.**
	server.delay = 0;
	open("a");
	open("s");
	settle(500);
	std::printf("\n  after a page adding two entries: %s, url %s\n", qPrintable(where()), qPrintable(view()->url().toString()));
	for (int i = 0; i < view()->history()->count(); ++i)
		std::printf("    entry %d: %s\n", i + 1, qPrintable(view()->history()->itemAt(i).url().toString()));
	// **Chromium skips entries a page added with no person's action** (its
	// history manipulation intervention, as Chrome does): Back from /s#two
	// passes its own two entries and lands on A. That kind of skip is meant.
	server.delay = 2500;
	press(back, "Back");
	settle(5000);
	std::printf("  one Back: %s, url %s\n", qPrintable(where()), qPrintable(view()->url().toString()));
	check(where().startsWith("A") && view()->url().path() == "/a",
	      "one Back passes entries the page added unasked, as Chrome does: A");

	// **An address the shield cleans of tracking parameters.**
	server.delay = 0;
	open("a");
	bar->setText(base + "/b?utm_source=news&fbclid=x1");
	QMetaObject::invokeMethod(bar, "returnPressed");
	settle(2000);
	open("c");
	std::printf("\n  A, B with tracking, C: %s; B's entry %s\n", qPrintable(where()),
	            qPrintable(view()->history()->itemAt(view()->history()->currentItemIndex() - 1).url().toString()));
	server.delay = 2500;
	press(back, "Back");
	settle(5000);
	std::printf("  Back: %s, url %s\n", qPrintable(where()), qPrintable(view()->url().toString()));
	check(where().startsWith("B"), "Back to a page cleaned of tracking: B");
	press(back, "Back");
	settle(5000);
	std::printf("  Back: %s\n", qPrintable(where()));
	check(where().startsWith("A"), "and on back to A");

	std::printf("\nasked of the server: %s\n", qPrintable(server.asked.join(' ')));
	std::printf("\n%d failed\n", g_fail);
	window.close();
	spin(300);
	return g_fail ? 1 : 0;
}
