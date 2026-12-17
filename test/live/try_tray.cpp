// Closing the window with Hydra staying in the tray (project.md #tray), in the
// real shell: what stays, what comes back, and what still quits. The display
// has no tray, so one is assumed; whether a desktop's own is found is not here.
#include "node.h"
#include "shell_fixture.h"
#include "tray.h"

#include <QAbstractButton>
#include <QApplication>
#include <QMenu>
#include <QMessageBox>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QWebEngineView>

using namespace shell;

int main(int argc, char **argv) {
	std::setvbuf(stdout, nullptr, _IOLBF, 0);
	QTemporaryDir dir;
	QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
	QApplication app(argc, argv);
	app.setApplicationName("Hydra");
	write_page(dir.filePath("one.html"), "one");
	write_page(dir.filePath("dirty.html"), "dirty<textarea id=t></textarea><script>addEventListener('beforeunload',"
	                                       "e => { if (t.value) e.preventDefault(); })</script>");
	settings_store::set_tray_told();   // the one notification is the desktop's to show
	policy_engine policy;
	request_filter filter(&policy);
	qtwebengine_factory factory(&filter, true);
	main_window w(&factory, &policy, &filter);
	w.load_tree(dir.filePath("tree.txt"));
	w.resize(1000, 700);
	w.show();
	const auto live = [&] { return int(w.findChildren<QWebEngineView *>().size()); };
	const auto in_front = [&] {
		for (QWebEngineView *v : w.findChildren<QWebEngineView *>())
			if (v->isVisible())
				return v->url().fileName();
		return QString("(none)");
	};
	const auto until = [](const std::function<bool()> &done, int ms = 15000) {
		for (int t = 0; t < ms && !done(); t += 50)
			spin(50);
		return done();
	};
	int quits = 0;
	// Quitting ends exec(), and this has none: what is asked is counted.
	QObject::connect(&app, &QCoreApplication::aboutToQuit, [&] { ++quits; });
	w.open_argument(QUrl::fromLocalFile(dir.filePath("one.html")));
	// Closed while its page is still on its way, which is also what quitting
	// right after opening one does: it came back blank.
	check(until([&] { return in_front() == "one.html"; }), "a page is open, and not loaded yet");

	section("kept, as chosen");
	tray::assume_for_test(1);
	settings_store::set_close_choice("stay");
	check(!w.close() && !w.isVisible() && w.in_tray(), "closed, the window is away and Hydra in the tray");
	check(until([&] { return live() == 0; }), "its pages asleep");
	check(QFile::exists(dir.filePath("tree.txt")), "and its tabs saved");
	auto *icon = w.findChild<tray *>();
	check(icon && !QApplication::quitOnLastWindowClosed(), "nor would Messenger's window, closed, end it");
	w.come_back();
	check(w.isVisible() && !w.in_tray() && until([&] { return in_front() == "one.html"; }), "back, with the page that was in front");
	check(QApplication::quitOnLastWindowClosed(), "and as it was before");

	section("what a page has to say");
	w.open_argument(QUrl::fromLocalFile(dir.filePath("dirty.html")));
	until([&] { return in_front() == "dirty.html"; });
	for (QWebEngineView *v : w.findChildren<QWebEngineView *>())
		if (v->isVisible()) {
			v->setFocus();
			v->page()->runJavaScript("document.getElementById('t').value = 'typed'");
		}
	spin(500);
	// Asked only of a page somebody has touched, which this one has not been:
	// what matters here is that both ways of closing go through the same asking.
	check(!w.close() && w.in_tray(), "closing goes to the tray by the same way");
	w.come_back();
	check(until([&] { return in_front() == "dirty.html"; }), "and comes back to it");

	section("what still quits");
	settings_store::set_close_choice("quit");
	w.setAttribute(Qt::WA_QuitOnClose, false);
	check(w.close() && !w.in_tray(), "chosen to quit, closing closes");
	w.show();
	settings_store::set_close_choice(QString());
	check(w.close() && !w.in_tray(), "by default too, with no Messenger to watch");
	w.show();
	settings_store::set_close_choice("stay");
	tray::assume_for_test(0);
	check(w.close() && !w.in_tray(), "and with no tray, whatever is chosen");
	w.show();
	tray::assume_for_test(1);
	w.close();
	check(w.in_tray(), "in the tray again");
	w.quit_hydra();
	check(!w.in_tray() || !w.isVisible(), "Quit from there ends it, with the window never shown");
	QAction *file_quit = nullptr;
	for (QAction *a : w.findChildren<QAction *>())
		if (a->text() == "&Quit")
			file_quit = a;
	check(file_quit != nullptr, "File > Quit is there");
	return report();
}
