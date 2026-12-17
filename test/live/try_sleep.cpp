// What a tab keeps when the limit on loaded tabs puts it to sleep, in the
// real shell on the real engine: its place on the page, and that it is muted.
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
	if (path.startsWith("/long"))
		return "<title>long</title><body style='height:9000px'>long";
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

	section("what a tab keeps while it sleeps");
	const auto read = [&](const char *js) {
		QString out;
		QEventLoop l;
		showing()->page()->runJavaScript(QString::fromLatin1(js), [&](const QVariant &v) { out = v.toString(); l.quit(); });
		QTimer::singleShot(4000, &l, &QEventLoop::quit);
		l.exec();
		return out;
	};
	const auto three_others = [&] {
		for (const char *p : { "1", "2", "3" }) {
			w.open_argument(at("127.0.0.1", p));
			spin(1500);
		}
	};
	for (const char *kind : { "long" }) {
		node *n = w.open_argument(at("localhost", kind));
		spin(2500);
		read("scrollTo(0, 3000); 1");
		spin(600);
		const QString was = read("Math.round(scrollY)");
		three_others();
		const bool slept = n->type == node_type::suspended_tab;
		w.show_node(n);
		spin(3500);
		check(slept && read("Math.round(scrollY)") == was, QString("%1: its place: %2, then %3").arg(kind, was, read("Math.round(scrollY)")));
	}
	{
		node *n = w.open_argument(at("localhost", "long2"));
		spin(2000);
		for (QAction *a : w.findChildren<QAction *>())
			if (a->text() == "&Mute Tab") a->trigger();
		const bool muted = showing()->page()->isAudioMuted();
		three_others();
		const bool slept = n->type == node_type::suspended_tab;
		w.show_node(n);
		spin(2500);
		check(muted && slept, "(a muted tab is put to sleep)");
		check(showing()->page()->isAudioMuted(), "that it is muted");
	}
	return report();
}
