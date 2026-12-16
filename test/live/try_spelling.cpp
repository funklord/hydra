// A misspelled word typed into a page is marked, and a right-click offers the
// right one (project.md #spelling). The real engine with the dictionaries of
// this machine; needs an English one (Debian: hunspell-en-us).
//
// A control first: the same word with checking off is offered nothing, so a
// menu that always had the entry would not pass.
#include "policy_engine.h"
#include "qtwebengine_factory.h"
#include "request_filter.h"
#include "spelling.h"
#include "web_view_backend.h"

#include <QApplication>
#include <QContextMenuEvent>
#include <QEventLoop>
#include <QMenu>
#include <QMouseEvent>
#include <QTimer>
#include <QVBoxLayout>
#include <QWebEnginePage>
#include <QWebEngineView>
#include <QWidget>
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

// Right-click in the middle of the text box's first line, and the menu that comes.
static QMenu *menu_at(QWidget *view, const QPoint &at) {
	QWidget *target = view->focusProxy() ? view->focusProxy() : view;
	const QPoint in = target->mapFrom(view, at);
	for (auto type : { QEvent::MouseButtonPress, QEvent::MouseButtonRelease }) {
		QMouseEvent e(type, in, target->mapToGlobal(in), Qt::RightButton,
		              type == QEvent::MouseButtonPress ? Qt::RightButton : Qt::NoButton, Qt::NoModifier);
		QApplication::sendEvent(target, &e);
	}
	for (int i = 0; i < 40; ++i) {
		spin(100);
		if (auto *m = qobject_cast<QMenu *>(QApplication::activePopupWidget()))
			return m;
	}
	return nullptr;
}

static QStringList texts(const QMenu *m) {
	QStringList out;
	for (const QAction *a : m ? m->actions() : QList<QAction *>())
		out << a->text();
	return out;
}

int main(int argc, char **argv) {
	std::setvbuf(stdout, nullptr, _IOLBF, 0);
	QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
	QApplication app(argc, argv);
	const QStringList with = spelling::following({ "en-US" }, spelling::installed());
	if (with.isEmpty()) {
		std::printf("no English dictionary in %s; nothing tested\n", qPrintable(spelling::dictionary_dirs().join(", ")));
		return 2;
	}
	policy_engine policy;
	request_filter filter(&policy);
	qtwebengine_factory factory(&filter, true);
	QWidget window;
	window.resize(800, 500);
	auto *col = new QVBoxLayout(&window);
	col->setContentsMargins(0, 0, 0, 0);
	web_view_backend *v = factory.create_view(&window);
	col->addWidget(v->widget());
	window.show();
	auto *view = v->widget()->findChild<QWebEngineView *>();
	if (!view)
		view = qobject_cast<QWebEngineView *>(v->widget());
	if (!view) {
		std::printf("no engine view to ask\n");
		return 2;
	}
	const auto type_word = [&] {
		view->setHtml("<body style='margin:0'><textarea id=t style='font:40px monospace;width:780px;height:300px;border:0;"
		              "padding:0'></textarea>");
		spin(2500);
		view->setFocus();
		js(view->page(), "document.getElementById('t').focus(); document.execCommand('insertText', false, 'mispeled word '); 1");
		spin(2500);
	};

	type_word();
	QMenu *m = menu_at(view, QPoint(60, 25));
	check(m && !texts(m).contains("misspelled"), "not checked, the word is offered nothing: " + texts(m).join(", "));
	if (m)
		m->close();
	spin(300);

	factory.set_spelling(with);
	type_word();
	m = menu_at(view, QPoint(60, 25));
	const QStringList offered = texts(m);
	check(offered.mid(0, 5).contains("misspelled"), "checked, the right one is at the top: " + offered.join(", "));
	for (QAction *a : m ? m->actions() : QList<QAction *>())
		if (a->text() == "misspelled") {
			a->trigger();
			break;
		}
	if (m)
		m->close();
	spin(800);
	const QString now = js(view->page(), "document.getElementById('t').value");
	check(now == "misspelled word ", "and choosing it puts it in: " + now);

	m = menu_at(view, QPoint(290, 25));
	check(m && !texts(m).isEmpty() && !texts(m).contains("word"),
	      "a word spelled right is offered nothing");
	if (m)
		m->close();
	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
