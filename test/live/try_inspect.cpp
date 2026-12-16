// The developer tools open on the page they are asked about, and "Inspect" on
// an element shows that element (project.md #developer-tools). The real
// engine; what the tools show is read out of their own page.
#include "policy_engine.h"
#include "qtwebengine_factory.h"
#include "request_filter.h"
#include "web_view_backend.h"

#include <QApplication>
#include <QEventLoop>
#include <QMenu>
#include <QMouseEvent>
#include <QPointer>
#include <QTimer>
#include <QVBoxLayout>
#include <QWebEnginePage>
#include <QWebEngineView>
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
static QString js(QWebEnginePage *p, const QString &code) {
	QString out;
	QEventLoop l;
	p->runJavaScript(code, [&](const QVariant &v) { out = v.toString(); l.quit(); });
	QTimer::singleShot(5000, &l, &QEventLoop::quit);
	l.exec();
	return out;
}
// The text of the selected row of the Elements panel, through its shadow roots.
static const char *k_selected =
  "(() => { const out = []; const walk = n => { for (const e of n.querySelectorAll('*')) {"
  " if (e.matches('li.selected')) out.push(e.textContent); if (e.shadowRoot) walk(e.shadowRoot); } };"
  " walk(document); return out.join(' | '); })()";

int main(int argc, char **argv) {
	std::setvbuf(stdout, nullptr, _IOLBF, 0);
	QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
	QApplication app(argc, argv);
	policy_engine policy;
	request_filter filter(&policy);
	qtwebengine_factory factory(&filter, true);
	auto *window = new QWidget;
	window->resize(800, 500);
	auto *col = new QVBoxLayout(window);
	col->setContentsMargins(0, 0, 0, 0);
	web_view_backend *v = factory.create_view(window);
	col->addWidget(v->widget());
	window->show();
	auto *view = qobject_cast<QWebEngineView *>(v->widget());
	if (!view)
		view = v->widget()->findChild<QWebEngineView *>();
	if (!view)
		return 2;
	view->setHtml("<title>The page</title><body style='margin:0'><div style='height:200px'>above</div>"
	              "<div id=marked_7351 style='height:200px'>this one</div>");
	spin(2500);

	QWidget *target = view->focusProxy() ? view->focusProxy() : view;
	const QPoint in = target->mapFrom(view, QPoint(40, 300));
	for (auto type : { QEvent::MouseButtonPress, QEvent::MouseButtonRelease }) {
		QMouseEvent e(type, in, target->mapToGlobal(in), Qt::RightButton,
		              type == QEvent::MouseButtonPress ? Qt::RightButton : Qt::NoButton, Qt::NoModifier);
		QApplication::sendEvent(target, &e);
	}
	QMenu *menu = nullptr;
	for (int i = 0; i < 40 && !menu; ++i) {
		spin(100);
		menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
	}
	QAction *inspect = nullptr;
	for (QAction *a : menu ? menu->actions() : QList<QAction *>())
		if (a->text() == "Inspect")
			inspect = a;
	check(inspect, "a page's menu offers it");
	if (inspect)
		inspect->trigger();
	if (menu)
		menu->close();
	QPointer<QWebEngineView> tools = view->findChild<QWebEngineView *>("developer_tools");
	check(tools && tools->isWindow() && tools->isVisible(), "the tools are a window of their own");
	check(tools && tools->windowTitle() == "Developer tools: The page", "named for the page");
	QString selected;
	for (int i = 0; i < 30 && tools && !selected.contains("marked_7351"); ++i) {
		spin(500);
		selected = js(tools->page(), QString::fromLatin1(k_selected));
	}
	check(selected.contains("marked_7351"), "and show the element that was clicked: " + selected.left(120));

	v->inspect();
	check(view->findChildren<QWebEngineView *>("developer_tools").size() == 1, "asked for again, there is still one");
	if (tools)
		tools->close();
	spin(500);
	check(!tools, "closed, they are gone");
	check(js(view->page(), "document.title") == "The page", "and the page is as it was");
	v->inspect();
	spin(1500);
	tools = view->findChild<QWebEngineView *>("developer_tools");
	check(tools, "they open again");
	delete window;
	spin(500);
	check(!tools, "and go with the tab");
	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
