// Work in a page that is nowhere else yet (project.md #unsent-work), in the
// real shell on the real engine:
//
//   * a tab with text typed into it is not put to sleep to keep within the
//     limit, and is again once the text is sent;
//   * a page that says it has unsaved changes is asked about before its tab is
//     closed or deleted, or Hydra quit -- and no other page is.
#include "data_dirs.h"
#include "shell_fixture.h"
#include "node.h"
#include "site_icons.h"
#include "tab_tree_model.h"
#include "tab_tree_view.h"

#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QDialog>
#include <QElapsedTimer>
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
	if (path == "/form")
		return "<title>form</title><body style='margin:0'><textarea id=t style='width:500px;height:300px'></textarea>";
	if (path == "/app")
		return "<title>app</title><body style='margin:0'><script>const d=document.createElement('div');d.id='t';d.contentEditable=true;"
		       "d.style='width:500px;height:300px';document.body.append(d)</script>";
	if (path == "/framed")
		return "<title>framed</title><body style='margin:0'><iframe style='border:0;width:500px;height:300px' "
		       "srcdoc='<body contenteditable style=height:280px>'></iframe>";
	if (path == "/search")
		return "<title>search</title><body style='margin:0'><input id=t name=q style='width:500px;height:300px'>";
	if (path == "/keys")
		return "<title>keys</title><body id=t style='margin:0;height:500px'><script>addEventListener('keydown',()=>0)</script>";
	if (path == "/hangs")
		return "<title>hangs</title><body style='margin:0'><textarea id=t style='width:500px;height:300px'></textarea>"
		       "<script>addEventListener('beforeunload',()=>{const t=Date.now();while(Date.now()-t<60000);})</script>";
	if (path == "/warns")
		return "<title>warns</title><body style='margin:0'><textarea id=t style='width:500px;height:300px'></textarea>"
		       "<script>addEventListener('beforeunload',e=>{e.preventDefault();e.returnValue='x'})</script>";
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

	section("text typed and not sent");
	const auto type_into = [&](const char *text) {
		QWebEngineView *v = showing();
		w.activateWindow();
		v->setFocus();
		spin(400);
		click(v, QPoint(60, 60));
		spin(400);
		QWidget *t = v->focusProxy() ? v->focusProxy() : v;
		for (const char *c = text; *c; ++c) {
			QKeyEvent d(QEvent::KeyPress, 0, Qt::NoModifier, QString(QChar(*c))), u(QEvent::KeyRelease, 0, Qt::NoModifier, QString(QChar(*c)));
			QApplication::sendEvent(t, &d);
			QApplication::sendEvent(t, &u);
		}
		spin(500);
	};
	const auto read = [&](const char *js) {
		QString out;
		QEventLoop l;
		showing()->page()->runJavaScript(QString::fromLatin1(js), [&](const QVariant &v) { out = v.toString(); l.quit(); });
		QTimer::singleShot(4000, &l, &QEventLoop::quit);
		l.exec();
		return out;
	};
	const char *what = "document.getElementById('t').value||document.getElementById('t').textContent";
	const auto three_others = [&] {
		for (const char *p : { "1", "2", "3" }) {
			w.open_argument(at("127.0.0.1", p));
			spin(1500);
		}
	};
	for (const char *kind : { "form", "app", "framed" }) {
		node *n = w.open_argument(at("localhost", kind));
		spin(2500);
		type_into("half a comment");
		three_others();
		const bool awake = n->type == node_type::open_tab;
		w.show_node(n);
		spin(1500);
		const QString kept = read(QByteArray(kind) == "framed"
		                            ? "document.querySelector('iframe').contentDocument.body.textContent" : what);
		check(awake && kept == "half a comment", QString("%1: kept through three other tabs: '%2'").arg(kind, kept));
		// Sent: a web app's box is emptied where it stands, with no new page.
		showing()->page()->runJavaScript("for (const e of [document.getElementById('t'), document.querySelector('iframe')"
		                                 "&&document.querySelector('iframe').contentDocument.body]) if (e) { e.value=''; e.textContent=''; }");
		spin(300);
		three_others();
		spin(1500);
		check(n->type == node_type::suspended_tab, QString("%1: once it is sent, the tab is as any other").arg(kind));
	}
	for (const char *kind : { "search", "keys" }) {
		node *n = w.open_argument(at("localhost", kind));
		spin(2500);
		type_into("jk");
		three_others();
		spin(1500);
		check(n->type == node_type::suspended_tab, QString("%1: nothing to keep it for").arg(kind));
	}

	section("a page that says it has unsaved work");
	int asked = 0;
	QString answer_with;
	QTimer answering;
	QObject::connect(&answering, &QTimer::timeout, [&] {
		auto *d = qobject_cast<QDialog *>(QApplication::activeModalWidget());
		if (auto *b = d ? d->findChild<QPushButton *>(answer_with) : nullptr) {
			++asked;
			b->click();
		}
	});
	answering.start(150);
	QAction *close_tab = nullptr;
	for (QAction *a : w.findChildren<QAction *>())
		if (a->text() == "&Close Tab")
			close_tab = a;
	const auto with = [&](const char *kind, const char *typed) {
		node *n = w.open_argument(at("localhost", kind));
		spin(2500);
		if (*typed)
			type_into(typed);
		asked = 0;
		return n->id;
	};

	answer_with = "unsaved_keep";
	QString id = with("warns", "precious");
	close_tab->trigger();
	spin(500);
	check(asked == 1 && model->node_by_id(id), QString("closing it asks, and Keep Open keeps it (asked %1)").arg(asked));
	check(read(what) == "precious", "with what was typed: " + read(what));
	asked = 0;
	w.close();
	check(asked == 1 && w.isVisible(), QString("so does quitting (asked %1)").arg(asked));
	asked = 0;
	auto *rows = w.findChild<tab_tree_view *>();
	check(!rows->confirm_and_remove(model->node_by_id(id)) && asked == 1 && model->node_by_id(id), "and deleting its row");
	answer_with = "unsaved_close";
	asked = 0;
	close_tab->trigger();
	spin(500);
	check(asked == 1 && !model->node_by_id(id), "Close Anyway closes it");
	id = with("warns", "");
	close_tab->trigger();
	spin(300);
	check(asked == 0 && !model->node_by_id(id), "one nobody touched is closed unasked");
	id = with("form", "half");
	close_tab->trigger();
	spin(300);
	check(asked == 0 && !model->node_by_id(id), "and so is one that does not object");
	id = with("hangs", "x");
	QElapsedTimer took;
	took.start();
	close_tab->trigger();
	check(!model->node_by_id(id) && took.elapsed() < 6000, QString("one that hangs can be closed (%1 ms)").arg(took.elapsed()));
	return report();
}
