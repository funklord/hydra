// The menu bar and the tree's context menu, checked against the conventions
// desktop software settled on between about 1995 and 2010.
//
// **Why a test and not a careful afternoon.** Menus rot by appending. Every one
// of the twenty items that had accumulated in Tools was added by someone with a
// reason, and the result was Settings fourth from the top between a video
// capture and an AI parser, the two importers separated by an unrelated action,
// and Undo at the bottom under a name that only made sense if you already knew
// what it undid. Nothing was wrong with any single addition. The order was
// nobody's decision, and it will stop being one again the moment this is not
// checked.
//
// So the rules are written down as assertions rather than as a comment: Quit
// last in File, About last in Help, Settings last in Tools, Properties last and
// Delete above it in the context menu, and no menu longer than fits in the
// glance a menu is for.
#include "main_window.h"
#include "node.h"
#include "policy_engine.h"
#include "qtwebengine_factory.h"
#include "request_filter.h"
#include "theme.h"
#include "tab_tree_model.h"
#include "tab_tree_view.h"

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QMenu>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QMenuBar>
#include <QContextMenuEvent>
#include <QHash>
#include <QGuiApplication>
#include <QScreen>
#include <QRegularExpression>
#include <QTimer>
#include <QToolBar>
#include <cstdio>

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const QString &w) {
	if (ok) { ++g_pass; std::printf("  ok    %s\n", qPrintable(w)); }
	else    { ++g_fail; std::printf("  FAIL  %s\n", qPrintable(w)); }
}
static void section(const char *n) { std::printf("\n== %s ==\n", n); }
static void spin(int ms) { QEventLoop l; QTimer::singleShot(ms, &l, &QEventLoop::quit); l.exec(); }

// A menu's items by visible text, separators as "-", submenus marked.
static QStringList items_of(QMenu *m) {
	QStringList out;
	for (QAction *a : m->actions()) {
		if (a->isSeparator())        out << "-";
		else if (a->menu())          out << a->text() + " >";
		else                         out << a->text();
	}
	return out;
}

// Last item that is not a separator.
static QString last_item(QMenu *m) {
	const QStringList it = items_of(m);
	for (int i = it.size() - 1; i >= 0; --i)
		if (it[i] != "-")
			return it[i];
	return QString();
}

static QMenu *menu_named(QMenuBar *bar, const QString &title) {
	for (QAction *a : bar->actions())
		if (a->menu() && a->text().remove('&').compare(title, Qt::CaseInsensitive) == 0)
			return a->menu();
	return nullptr;
}

int main(int argc, char *argv[]) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
	QApplication app(argc, argv);
	// **What main() does, because otherwise this is not a picture of the app.**
	// The icon theme is chosen once at startup and lives on QIcon, and a driver
	// with its own main() does not inherit that. Without this line the toolbar
	// here renders with Qt's built-in style icons and a text Shield -- which is
	// exactly what it looked like before the icons were added, so the change
	// appeared to have done nothing at all.
	// The palette as well as the icons. A driver that sets neither photographs a
	// light window with the desktop's dark icons in it, which is a picture of
	// the harness rather than of the application.
	theme::apply(theme::choice::system);
	theme::apply_icon_theme(theme::detect_system());

	const QString out = qEnvironmentVariableIsSet("HYDRA_TEST_OUT")
	                        ? qgetenv("HYDRA_TEST_OUT") : QString("/tmp/hydra-menus");
	QDir().mkpath(out);
	const QString tree = out + "/tree.txt";
	QFile tf(tree);
	if (!tf.open(QIODevice::WriteOnly | QIODevice::Truncate)) return 1;
	tf.write("- [f0] folder | Mine\n"
	          "  - [a1] unopened | A tab | https://example.test/one | "
	          "created=2026-01-01T00:00:00 | seen=2026-01-01T00:00:00\n");
	tf.close();

	policy_engine       policy;
	request_filter      filter(&policy);
	qtwebengine_factory factory(&filter);
	main_window w(&factory, &policy, &filter);
	w.load_tree(tree);
	w.resize(1000, 700);
	w.show();
	spin(1000);

	QMenuBar *bar = w.findChild<QMenuBar *>();
	check(bar != nullptr, "the menu bar is reachable");
	if (!bar) { std::printf("\n%d passed, %d failed\n", g_pass, g_fail); return 1; }

	section("the bar itself");
	{
		QStringList titles;
		for (QAction *a : bar->actions())
			if (a->menu())
				titles << a->text().remove('&');
		std::printf("     %s\n", qPrintable(titles.join("  |  ")));
		// The order everyone already knows. Go sits where History/Bookmarks sat
		// in the browsers of the period; what matters is that File and Edit lead
		// and Help is last.
		check(titles == QStringList({ "File", "Edit", "View", "Go", "Tools", "Help" }),
		      "File, Edit, View, Go, Tools, Help — in that order");
	}

	struct { const char *name; const char *last; } tails[] = {
		{ "File",  "&Quit" },
		{ "Help",  "&About" },
		{ "Tools", "&Settings…" },
	};
	section("where the conventions are strongest");
	for (const auto &t : tails) {
		QMenu *m = menu_named(bar, t.name);
		check(m && last_item(m) == QString::fromUtf8(t.last),
		      QString("%1 ends with %2 (%3)")
		          .arg(t.name, t.last, m ? last_item(m) : QStringLiteral("no menu")));
	}

	section("Edit exists at all, and Undo leads it");
	{
		QMenu *e = menu_named(bar, "Edit");
		check(e != nullptr, "there is an Edit menu");
		if (e) {
			const QStringList it = items_of(e);
			std::printf("     %s\n", qPrintable(it.join(" / ")));
			check(!it.isEmpty() && it.first().contains("Undo"),
			      "Undo is the first item, where it has always been");
			// Rename and Delete were reachable only by right-clicking a row.
			check(!it.filter(QRegularExpression("Rename")).isEmpty(),
			      "and Rename is on a menu, not only on a right-click");
			check(!it.filter(QRegularExpression("Delete")).isEmpty(),
			      "and so is Delete");
		}
	}

	section("no two items in a menu answer the same Alt key");
	{
		// **Found by looking at the screenshots, not by the checks above.** The
		// order was right and every label was sensible, and Edit still had
		// `&Undo Reorganize` beside `D&uplicate` -- both claiming Alt+U -- while
		// Tools had `&Cookie Banners We Missed` beside `Site &Controls`, both
		// claiming Alt+C. Qt matches mnemonics case-insensitively and simply
		// cycles between the collisions, so nothing looks broken; the key just
		// stops doing what it says.
		//
		// This is the check that would have caught it, so it exists now.
		for (QAction *top : bar->actions()) {
			QMenu *m = top->menu();
			if (!m)
				continue;
			QHash<QChar, QString> claimed;
			QStringList clashes;
			for (QAction *a : m->actions()) {
				const QString t = a->text();
				const int amp = t.indexOf('&');
				if (a->isSeparator() || amp < 0 || amp + 1 >= t.size())
					continue;
				const QChar key = t.at(amp + 1).toLower();
				if (claimed.contains(key))
					clashes << QString("%1 vs %2 (Alt+%3)")
					               .arg(claimed.value(key), t, QString(key.toUpper()));
				else
					claimed.insert(key, t);
			}
			check(clashes.isEmpty(),
			      QString("%1: %2").arg(top->text().remove('&'),
			                             clashes.isEmpty()
			                                 ? QStringLiteral("every Alt key is its own")
			                                 : clashes.join("; ")));
		}
	}

	section("no menu is a list to read");
	for (QAction *a : bar->actions()) {
		QMenu *m = a->menu();
		if (!m)
			continue;
		int n = 0;
		for (const QString &i : items_of(m))
			if (i != "-")
				++n;
		std::printf("     %-8s %2d items\n", qPrintable(a->text().remove('&')), n);
		// Tools held twenty. A menu past about a dozen is being scanned rather
		// than glanced at, which is what submenus are for.
		check(n <= 12, QString("%1 has %2 items, twelve or fewer")
		                   .arg(a->text().remove('&')).arg(n));
	}

	section("what other browsers have is in one place");
	{
		QMenu *f = menu_named(bar, "File");
		QMenu *imp = nullptr;
		if (f)
			for (QAction *a : f->actions())
				if (a->menu() && a->text().contains("Import"))
					imp = a->menu();
		check(imp != nullptr, "File has an Import submenu");
		if (imp) {
			const QStringList it = items_of(imp);
			check(!it.filter("Bookmarks from a File").isEmpty() && !it.filter("Tree as Bookmarks").isEmpty(),
			      "holding a bookmarks file, in and out");
			check(!it.filter("Firefox").isEmpty() && !it.filter("Chromium").isEmpty(),
			      "and Firefox's and Chromium's tabs");
		}
	}

	section("a bookmarks file, in and out");
	{
		QTemporaryDir dir;
		const QString in = dir.filePath("bookmarks.html"), out = dir.filePath("out.html");
		QFile f(in);
		if (f.open(QIODevice::WriteOnly))
			f.write("<DL><DT><H3>Kept</H3><DL><DT><A HREF=\"https://kept.example/\">A page</A>"
			        "<DT><A HREF=\"javascript:1\">A script</A></DL></DL>");
		f.close();
		check(w.import_bookmarks(in), "it is read");
		const QString said = w.findChild<QStatusBar *>()->currentMessage();
		check(said.contains("bookmarks.html") && said.contains("1 left out"), "and says so: " + said);
		// And another Hydra's tabs, with what this one's phone would write.
		const QString tabs = dir.filePath("tabs.json");
		check(w.export_tabs(tabs) && w.import_tabs(tabs), "every tab to a file, and merged from one");
		check(w.findChild<QStatusBar *>()->currentMessage().contains("Tabs from "),
		      "which says where they are");
		check(w.export_bookmarks(out), "the tree is written");
		QFile g(out);
		const QByteArray html = g.open(QIODevice::ReadOnly) ? g.readAll() : QByteArray();
		check(html.contains("Bookmarks from bookmarks.html</H3>") && html.contains("HREF=\"https://kept.example/\""),
		      "with what was read in it");
		const bool    read_nothing = !w.import_bookmarks(dir.filePath("none.html"));
		const QString why          = w.findChild<QStatusBar *>()->currentMessage();
		check(read_nothing && why.contains("none.html"), "a file that is not there says so: " + why);
	}

	section("Tools groups rather than lists");
	{
		QMenu *t = menu_named(bar, "Tools");
		QStringList subs;
		if (t)
			for (QAction *a : t->actions())
				if (a->menu())
					subs << a->text().remove('&');
		std::printf("     submenus: %s\n", qPrintable(subs.join(", ")));
		check(subs.size() >= 3,
		      QString("the twenty flat items became %1 submenus plus the rest")
		          .arg(subs.size()));
	}

	// A picture of each menu, when asked for. The assertions above say the order
	// is right; they cannot say it *looks* right -- mnemonic collisions, a
	// separator in an odd place, a submenu arrow missing, a label that wraps.
	// Popups are their own windows, so this grabs the screen rather than the
	// widget.
	if (qEnvironmentVariableIsSet("HYDRA_SHOTS")) {
		const QString dir = QString::fromLocal8Bit(qgetenv("HYDRA_SHOTS"));
		QDir().mkpath(dir);
		int shot = 0;
		for (QAction *a : bar->actions()) {
			QMenu *m = a->menu();
			if (!m)
				continue;
			const QString name = a->text().remove('&').remove(' ');
			m->popup(w.mapToGlobal(QPoint(40 + 90 * shot, 60)));
			spin(400);
			// **The menu widget, not the screen.** The first version grabbed the
			// root window, which on a real desktop means capturing whatever else
			// the person had open -- their terminals, their mail, all of it --
			// into a file in /tmp, to look at a menu that is four hundred pixels
			// wide. Grabbing the popup itself is both the correct picture and
			// the only thing this has any business seeing.
			const QString f = QString("%1/%2-%3.png")
			                      .arg(dir).arg(shot, 2, 10, QChar('0')).arg(name);
			if (m->grab().save(f))
				std::printf("     shot %s\n", qPrintable(f));
			else
				std::printf("     could not write %s\n", qPrintable(f));
			// The submenus too, since they are where the twenty flat Tools items
			// went and a picture is the only way to see that they read as groups
			// rather than as somewhere things were put to get them out of sight.
			for (QAction *sub : m->actions()) {
				QMenu *sm = sub->menu();
				if (!sm)
					continue;
				sm->popup(w.mapToGlobal(QPoint(300, 120)));
				spin(300);
				const QString sf = QString("%1/%2-%3-%4.png")
				                       .arg(dir).arg(shot, 2, 10, QChar('0'))
				                       .arg(name, sub->text().remove('&').remove(' '));
				if (sm->grab().save(sf))
					std::printf("     shot %s\n", qPrintable(sf));
				sm->close();
				spin(100);
			}
			m->close();
			spin(120);
			++shot;
		}

		// The toolbar, which is a widget rather than a popup and so grabs plainly.
		if (QToolBar *tb = w.findChild<QToolBar *>()) {
			const QString f = dir + "/10-Toolbar.png";
			if (tb->grab().save(f))
				std::printf("     shot %s\n", qPrintable(f));
			else
				std::printf("     could not write %s\n", qPrintable(f));
		}
	}

	section("the context menu, where Delete sits above Properties");
	{
		// `QMenu::exec` blocks, so the menu is inspected from a timer while it is
		// up and then dismissed -- the same shape `try_rename` needed for the
		// properties dialog, and captured by value for the same reason: this
		// scope is still alive here, but the lambda must not depend on that.
		auto *view  = w.findChild<tab_tree_view *>();
		auto *model = w.findChild<tab_tree_model *>();
		check(view && model, "the tree view is reachable");
		if (view && model) {
			QStringList seen;
			bool opened = false;
			const QString shots = qEnvironmentVariableIsSet("HYDRA_SHOTS")
			                          ? QString::fromLocal8Bit(qgetenv("HYDRA_SHOTS"))
			                          : QString();
			QTimer::singleShot(400, [&seen, &opened, shots] {
				for (QWidget *popup : QApplication::topLevelWidgets()) {
					auto *m = qobject_cast<QMenu *>(popup);
					if (!m || !m->isVisible())
						continue;
					opened = true;
					seen = items_of(m);
					// Photographed while it is up; there is no other moment.
					if (!shots.isEmpty())
						m->grab().save(shots + "/20-ContextMenu.png");
					m->close();
					return;
				}
			});
			// Right-click the tab, which is the row with the most items on it.
			// Addressed through the view's own (proxy) model rather than the
			// model's index_for_node, whose indexes belong to the source and do
			// not name the same row here.
			view->expandAll();
			spin(200);
			const QModelIndex idx =
			    view->model()->index(0, 0, view->model()->index(0, 0));
			const QPoint at = idx.isValid()
			                      ? view->visualRect(idx).center()
			                      : QPoint(20, 20);
			QApplication::postEvent(
			    view->viewport(),
			    new QContextMenuEvent(QContextMenuEvent::Mouse, at,
			                           view->viewport()->mapToGlobal(at)));
			spin(1200);

			check(opened, "right-clicking a tab opens a menu");
			if (opened) {
				std::printf("     %s\n", qPrintable(seen.join(" / ")));
				const int del   = seen.indexOf("&Delete");
				const int props = seen.indexOf("P&roperties…");
				check(props >= 0 && props == seen.size() - 1,
				      "Properties is last, on its own");
				// The one that matters. Delete used to be *below* Properties,
				// which puts the irreversible item where the harmless one lives
				// in every file manager of the period.
				check(del >= 0 && props > del,
				      QString("and Delete is above it, not below (delete %1, "
				               "properties %2)").arg(del).arg(props));
			}
		}
	}

	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
