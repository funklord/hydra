// Two pages side by side (project.md #side-by-side), in the real shell on the
// real engine: the side clicked in is the one the address bar and the menus
// are about, and neither is put to sleep, lost or left behind by what closes,
// deletes or fills the screen.
#include "node.h"
#include "page_pane.h"
#include "shell_fixture.h"
#include "tab_tree_model.h"

#include <QApplication>
#include <QLabel>
#include <QMouseEvent>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QToolButton>
#include <QWebEngineView>

using namespace shell;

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
			const QByteArray name = s->readAll().split(' ').value(1).mid(1);
			const QByteArray body = "<title>Page " + name + "</title><body style='margin:0'><a target=_blank href=/from-" + name +
			                        " style='display:block;height:150px'>link</a>"
			                        "<button style='height:150px;width:300px' onclick='document.documentElement.requestFullscreen()'>full</button>"
			                        "<textarea style='display:block;height:100px;width:300px'></textarea>";
			s->write("HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nContent-Length: " + QByteArray::number(body.size()) +
			         "\r\nConnection: close\r\n\r\n" + body);
			s->disconnectFromHost();
		});
	});
	const auto at = [&](const char *p) { return QUrl(QString("http://127.0.0.1:%1/%2").arg(server.serverPort()).arg(p)); };
	policy_engine policy;
	request_filter filter(&policy);
	qtwebengine_factory factory(&filter, true);
	main_window w(&factory, &policy, &filter);
	w.load_tree(dir.filePath("tree.txt"));
	w.resize(1200, 750);
	w.show();
	w.activateWindow();
	auto *model = w.findChild<tab_tree_model *>();
	auto *beside = w.findChild<QAction *>("side_by_side");
	auto *side = w.findChild<QWidget *>("side_pane");
	QLineEdit *address = nullptr;
	for (QLineEdit *e : w.findChildren<QLineEdit *>())
		if (e->placeholderText() == "Address")
			address = e;
	// The page of each side, found as it is seen: by where it is.
	const auto in_side = [&]() -> QWebEngineView * {
		for (QWebEngineView *v : side->findChildren<QWebEngineView *>())
			if (v->isVisible())
				return v;
		return nullptr;
	};
	const auto in_main = [&]() -> QWebEngineView * {
		for (QWebEngineView *v : w.findChildren<QWebEngineView *>())
			if (v->isVisible() && !side->isAncestorOf(v))
				return v;
		return nullptr;
	};
	const auto click = [&](QWebEngineView *v, const QPoint &p) {
		QWidget *t = v->focusProxy() ? v->focusProxy() : v;
		t->setFocus(Qt::MouseFocusReason);   // as a press does, through the window system
		for (auto type : { QEvent::MouseButtonPress, QEvent::MouseButtonRelease }) {
			QMouseEvent e(type, p, t->mapToGlobal(p), Qt::LeftButton,
			              type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
			QApplication::sendEvent(t, &e);
		}
		spin(1200);
	};
	const auto name = [](QWebEngineView *v) { return v ? v->url().fileName() : QString("(none)"); };
	const auto shown = [&] { return name(in_main()) + " | " + name(in_side()); };
	const auto all_on_tree = [&] {
		QStringList out;
		for (node *n : model->node_for_index(QModelIndex())->children)
			out << QUrl(n->url).fileName();
		return out;
	};

	section("shown");
	node *one = w.open_argument(at("one"));
	spin(1500);
	node *two = w.open_argument(at("two"));
	spin(1500);
	beside->trigger();
	spin(800);
	check(shown() == "two | one", "the tab seen before comes beside this one: " + shown());
	check(qAbs(in_main()->width() - in_side()->width()) < 40, QString("at half the width each: %1, %2").arg(in_main()->width()).arg(in_side()->width()));
	check(address->text().endsWith("/one"), "and is in front: " + address->text());
	{
		// A page's title is the page's words: one like markup is shown as it is.
		page_pane *pane = w.findChildren<page_pane *>().value(0);
		QLabel    *label = pane ? pane->findChild<QLabel *>() : nullptr;
		if (pane)
			pane->set_title("<h1>Big</h1><img src=x>");
		check(label && label->textFormat() == Qt::PlainText && label->text() == "<h1>Big</h1><img src=x>",
		      "a title like markup is words: " + (label ? label->text() : QString("no label")));
	}
	if (const QString keep = qEnvironmentVariable("HYDRA_TRY_SHOT"); !keep.isEmpty())
		w.grab().save(keep);

	section("the side clicked in is in front");
	click(in_main(), QPoint(50, 400));
	check(address->text().endsWith("/two"), "the address bar follows: " + address->text());
	click(in_side(), QPoint(50, 400));
	check(address->text().endsWith("/one"), "and back: " + address->text());
	node *three = w.open_argument(at("three"));
	spin(1500);
	check(shown() == "two | three", "a tab opened comes up on that side: " + shown());
	w.show_node(two);
	spin(500);
	check(shown() == "two | three" && address->text().endsWith("/two"), "a row already shown brings its side to the front: " + address->text());
	w.show_node(one);
	spin(1500);
	check(shown() == "one | three", "and another takes the place of the one in front: " + shown());

	section("the limit of two, and links");
	w.open_argument(at("four"));
	spin(1500);
	check(three->type == node_type::open_tab && shown() == "four | three", "the page beside is not put to sleep: " + shown());
	click(in_side(), QPoint(50, 50));
	spin(1500);
	check(name(in_side()) == "from-three" && name(in_main()) == "four", "a link to a new tab opens on its own side: " + shown());

	section("filling the screen");
	click(in_side(), QPoint(50, 220));
	spin(800);
	check(in_side() && !in_main(), "the page beside can, alone");
	in_side()->page()->triggerAction(QWebEnginePage::ExitFullScreen);
	spin(1000);
	check(name(in_main()) == "four" && name(in_side()) == "from-three", "and both are back after it: " + shown());

	section("closing");
	QAction *close_tab = nullptr;
	for (QAction *a : w.findChildren<QAction *>())
		if (a->text() == "&Close Tab")
			close_tab = a;
	click(in_side(), QPoint(50, 400));
	close_tab->trigger();
	spin(1200);
	check(!all_on_tree().contains("from-three") && in_main() && w.isVisible(), "the tab beside can be closed: " + shown());
	if (side->isVisible())
		beside->trigger();
	spin(500);
	check(!side->isVisible() && in_main() && !beside->isChecked(), "and one page is left: " + shown());
	beside->trigger();
	spin(1500);
	const QString pair = shown();
	click(in_main(), QPoint(50, 400));
	close_tab->trigger();
	spin(1200);
	check(!side->isVisible() && in_main() && pair.endsWith(name(in_main())), "closing the other side leaves this one, whole: " + pair + ", then " + shown());
	const int tabs = all_on_tree().size();
	w.open_argument(at("five"));
	spin(1500);
	beside->trigger();
	spin(800);
	if (auto *cross = side->findChild<QToolButton *>("pane_close"))
		cross->click();
	spin(800);
	check(!side->isVisible() && all_on_tree().size() == tabs + 1, "its cross closes the side and no tab: " + shown());
	w.resize(1200, 750);
	beside->trigger();
	spin(1000);
	w.resize(420, 750);
	spin(800);
	check(!side->isVisible(), "a window too narrow for two has one");
	return report();
}
