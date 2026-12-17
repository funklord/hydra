// What a tab is doing while nobody looks at it, in the real shell:
//
//   * a tab playing sound is not put to sleep to keep within the limit, and
//     its row shows a speaker (project.md #tabs-in-use) -- with the same tab
//     silent as the control, which is;
//   * a row shows its site's own icon, another site's does not, and the icon
//     is there again for a store read afresh (#site-icons);
//   * a page's Copy button copies, and a page by itself does not
//     (#clipboard-write).
//
// The site is served from here, on two names of this machine.
#include "data_dirs.h"
#include "shell_fixture.h"
#include "node.h"
#include "site_icons.h"
#include "tab_tree_model.h"

#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QWebEngineView>
#include <QtMath>
#include <QtEndian>

using namespace shell;

static QByteArray square(const QColor &c) {
	QImage i(32, 32, QImage::Format_ARGB32);
	i.fill(c);
	QByteArray out;
	QBuffer b(&out);
	b.open(QIODevice::WriteOnly);
	i.save(&b, "PNG");
	return out;
}

// Half a minute of a tone, as a WAV file.
static QByteArray tone() {
	const quint32 rate = 22050, bytes = rate * 30 * 2;
	const auto le = [](auto v) { v = qToLittleEndian(v); return QByteArray(reinterpret_cast<const char *>(&v), sizeof v); };
	QByteArray out = "RIFF" + le(quint32(36 + bytes)) + "WAVEfmt " + le(quint32(16)) + le(quint16(1)) + le(quint16(1)) +
	                 le(rate) + le(rate * 2) + le(quint16(2)) + le(quint16(16)) + "data" + le(bytes);
	for (quint32 i = 0; i < bytes / 2; ++i)
		out += le(qint16(9000 * qSin(i * 0.12)));
	return out;
}

static QByteArray answer(const QByteArray &path, QByteArray *type) {
	*type = "text/html";
	if (path == "/red.png" || path == "/green.png") {
		*type = "image/png";
		return square(path == "/red.png" ? QColor(220, 40, 40) : QColor(30, 160, 70));
	}
	if (path == "/tone.wav") {
		*type = "audio/wav";
		return tone();
	}
	if (path == "/song")
		return "<title>A song</title><link rel=icon href=/red.png><body style='margin:0'>"
		       "<button onclick='a.play()' style='width:300px;height:200px;display:block'>play</button>"
		       "<button onclick='navigator.clipboard.writeText(\"copied\")' style='width:300px;height:200px'>copy</button>"
		       "<button onclick='navigator.clipboard.readText().then(t=>document.title=\"read \"+t,e=>document.title=e.name)' "
		       "style='width:300px;height:200px;display:block'>read</button>"
		       "<audio id=a src=/tone.wav loop></audio>";
	if (path == "/ads")
		return "<title>Ads</title><link rel=icon href=/green.png><script src='https://ad.doubleclick.net/a.js'></script>"
		       "<img src='https://ad.doubleclick.net/b.gif'><img src='https://googleads.g.doubleclick.net/c.gif'>";
	if (path == "/sly")
		return "<title>Sly</title><link rel=icon href=/green.png><script>navigator.clipboard.writeText('sly')</script>";
	return "<title>Page " + path.mid(1) + "</title><link rel=icon href=/green.png>page";
}

static void click(QWebEngineView *view, const QPoint &at) {
	QWidget *t = view->focusProxy() ? view->focusProxy() : view;
	for (auto type : { QEvent::MouseButtonPress, QEvent::MouseButtonRelease }) {
		QMouseEvent e(type, at, t->mapToGlobal(at), Qt::LeftButton,
		              type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
		QApplication::sendEvent(t, &e);
	}
}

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
	qputenv("HYDRA_MAX_LIVE_VIEWS", "2");
	QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
	QApplication app(argc, argv);
	app.setApplicationName("Hydra");
	QTcpServer server;
	server.listen(QHostAddress::LocalHost);
	QObject::connect(&server, &QTcpServer::newConnection, [&] {
		QTcpSocket *s = server.nextPendingConnection();
		QObject::connect(s, &QTcpSocket::readyRead, s, [s] {
			QByteArray type;
			const QByteArray body = answer(s->readAll().split(' ').value(1), &type);
			s->write("HTTP/1.1 200 OK\r\nContent-Type: " + type + "\r\nContent-Length: " + QByteArray::number(body.size()) +
			         "\r\nConnection: close\r\n\r\n" + body);
			s->disconnectFromHost();
		});
	});
	const auto at = [&](const char *host, const char *path) {
		return QUrl(QString("http://%1:%2/%3").arg(host).arg(server.serverPort()).arg(path));
	};

	// The live drivers share Qt's test directories (live_paths.cpp), so what an
	// earlier run learned is there.
	const QString icons = QDir(data_dirs::cache()).filePath("site-icons");
	site_icons(icons).clear();

	policy_engine policy;
	request_filter filter(&policy);
	qtwebengine_factory factory(&filter, true);
	main_window w(&factory, &policy, &filter);
	const QString tree = dir.filePath("tree.txt");
	w.load_tree(tree);
	w.resize(1000, 800);
	w.show();
	auto *model = w.findChild<tab_tree_model *>();
	const auto showing = [&]() -> QWebEngineView * {
		for (QWebEngineView *v : w.findChildren<QWebEngineView *>())
			if (v->isVisible())
				return v;
		return nullptr;
	};
	const auto colour = [&](node *n) {
		const QIcon i = model->data(model->index_for_node(n), Qt::DecorationRole).value<QIcon>();
		return i.pixmap(16, 16).toImage().pixelColor(12, 3);
	};
	const auto is = [](const QColor &c, int r, int g, int b) {
		return qAbs(c.red() - r) < 25 && qAbs(c.green() - g) < 25 && qAbs(c.blue() - b) < 25;
	};

	section("a site's icon");
	node *song = w.open_argument(at("localhost", "song"));
	const bool red = until(15000, [&] { return is(colour(song), 220, 40, 40); });
	check(red, "is on the row of its page: " + colour(song).name());
	node *never = model->add_tab(nullptr, "Not opened", at("localhost", "later").toString());
	check(is(colour(never), 220, 40, 40), "and on a row of the same site never opened");
	node *other = model->add_tab(nullptr, "Another", at("127.0.0.1", "later").toString());
	check(!is(colour(other), 220, 40, 40), "and on no other site's: " + colour(other).name());
	{
		const site_icons afresh(icons);
		const QIcon kept = afresh.icon("localhost");
		check(!kept.isNull() && is(kept.pixmap(16, 16).toImage().pixelColor(12, 3), 220, 40, 40), "a new run has it again");
		check(afresh.icon("127.0.0.1").isNull(), "and none where none was seen");
	}

	section("copying");
	QGuiApplication::clipboard()->setText("before");
	spin(500);
	// No window manager here gives the window the focus, and a page without it
	// may not copy, in any browser.
	w.activateWindow();
	showing()->setFocus();
	until(5000, [&] { return showing()->hasFocus() || (showing()->focusProxy() && showing()->focusProxy()->hasFocus()); });
	spin(300);
	click(showing(), QPoint(50, 300));
	const bool copied = until(4000, [] { return QGuiApplication::clipboard()->text() == "copied"; });
	check(copied, "a page's Copy button copies: " + QGuiApplication::clipboard()->text());
	// Reading asks, and the answer is what decides. Answered from a timer, as
	// the question is a loop of its own; one site each, since an answer holds
	// for the session.
	for (const bool yes : { true, false }) {
		if (!yes) {
			w.open_argument(at("127.0.0.1", "song"));
			spin(2500);
		}
		QGuiApplication::clipboard()->setText("private");
		int asked = 0;
		QTimer answering;
		QObject::connect(&answering, &QTimer::timeout, [&] {
			auto *d = w.findChild<QDialog *>("permission_dialog");
			auto *b = d ? d->findChild<QPushButton *>(yes ? "permission_allow" : "permission_block") : nullptr;
			if (!b)
				return;
			++asked;
			b->click();
		});
		answering.start(200);
		click(showing(), QPoint(50, 500));
		const QString want = yes ? "read private" : "NotAllowedError";
		const bool got = until(5000, [&] { return showing()->title() == want; });
		check(asked == 1, QString("a page that wants to read it asks, once: %1").arg(asked));
		check(got, QString(yes ? "yes lets it: " : "no does not: ") + showing()->title());
	}
	QGuiApplication::clipboard()->setText("mine");
	w.open_argument(at("127.0.0.1", "sly"));
	spin(4000);
	check(QGuiApplication::clipboard()->text() == "mine", "a page by itself does not: " + QGuiApplication::clipboard()->text());

	section("what was blocked here");
	{
		auto *shield = w.findChild<QAction *>("shield");
		const auto says = [&](const QString &t) { return until(6000, [&] { return shield->toolTip().contains(t); }); };
		node *ads = w.open_argument(at("127.0.0.1", "ads"));
		const bool three = says("3 request");
		check(three, "three stopped, and the shield says so: " + shield->toolTip());
		if (const QString keep = qEnvironmentVariable("HYDRA_TRY_SHOT"); !keep.isEmpty())
			w.grab().save(keep + ".shield.png");
		showing()->reload();
		spin(2500);
		const bool still = says("3 request");
		check(still, "loaded again, counted afresh and not on top: " + shield->toolTip());
		w.open_argument(at("127.0.0.1", "0"));
		spin(1500);
		check(shield->toolTip() == "Site controls", "another page has none of them: " + shield->toolTip());
		w.show_node(ads);
		const bool again = says("3 request");
		check(again, "and back on that tab they are there: " + shield->toolTip());
	}

	section("a tab in use, and the limit of two");
	const auto open_three = [&](const char *a, const char *b, const char *c) {
		for (const char *p : { a, b, c }) {
			w.open_argument(at("127.0.0.1", p));
			spin(1500);
		}
	};
	open_three("1", "2", "3");
	check(song->type == node_type::suspended_tab, "silent, it is put to sleep when others are opened (the control)");
	w.show_node(song);
	spin(4000);
	click(showing(), QPoint(50, 50));
	check(until(10000, [&] { return model->audible(song); }), "playing, its row says so");
	check(model->data(model->index_for_node(song), Qt::ToolTipRole).toString().startsWith("Playing sound"), "and its tooltip");
	w.grab().save(dir.filePath("speaker.png"));
	if (const QString keep = qEnvironmentVariable("HYDRA_TRY_SHOT"); !keep.isEmpty())
		w.grab().save(keep);
	open_three("4", "5", "6");
	check(song->type == node_type::open_tab && model->audible(song), "and it plays on while three others are opened");
	int awake = 0;
	for (node *n : model->node_for_index(QModelIndex())->children)
		awake += n->type == node_type::open_tab ? 1 : 0;
	check(awake == 2, QString("which are put to sleep in its place: %1 loaded").arg(awake));
	return report();
}
