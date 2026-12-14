// The tree model and its sort/filter proxy (architecture doc sec 5.2/sec 5.3).
//
// Everything the user sees of the tree goes through these two, and a model that
// lies about its own shape does not produce a wrong answer -- it produces a crash
// inside Qt's view code, somewhere with no stack frames of ours in it.
//
// So this does two different things. Qt's own `QAbstractItemModelTester` walks
// the model and checks the contract -- parent/index round trips, row counts,
// signal ordering -- which is the part no hand-written assertion covers well.
// Then the rest is behaviour: sorting, and a search that has to keep the
// ancestors of a hit or the hit is invisible inside a collapsed folder.
#include "tab_tree_model.h"
#include "tree_invariants.h"
#include "tree_sort_proxy.h"
#include "tree_flat_proxy.h"
#include "tree_diff.h"
#include "node.h"

#include <QAbstractItemModelTester>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QMimeData>
#include <QSet>
#include <QSortFilterProxyModel>
#include <QTreeView>
#include <QDateTime>
#include <cstdint>
#include <functional>
#include <cstdio>

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const QString &w) {
	if (ok) { ++g_pass; std::printf("  ok    %s\n", qPrintable(w)); }
	else    { ++g_fail; std::printf("  FAIL  %s\n", qPrintable(w)); }
}
static void section(const char *n) { std::printf("\n== %s ==\n", n); }

// **Called at the end of every section below, whatever that section was
// testing.** The point is not to check the operation just performed -- each
// section already does that -- but to catch an operation leaving the tree
// wrong in a way its own assertions were never going to look at. A future
// mutation added to this file inherits the check by being written here, and a
// future mutation added *elsewhere* fails in these tests without anybody
// having anticipated it.
static void holds(tab_tree_model &m, const char *where) {
	const auto r = tree_invariants::check(m.root());
	check(r.ok, QString("%1: the tree is still well formed (%2)")
	                .arg(where, r.summary().left(60)));
}

// The tester reports through the Qt message handler in Warning mode; anything
// it says is a contract violation, so they are counted rather than watched.
static int g_warnings = 0;
static void counting_handler(QtMsgType type, const QMessageLogContext &,
                              const QString &msg) {
	if (type == QtWarningMsg || type == QtCriticalMsg || type == QtFatalMsg) {
		++g_warnings;
		std::printf("        [qt] %s\n", qPrintable(msg));
	}
}

// Rows visible in a proxy, depth-first, as titles.
static QStringList visible(const QAbstractItemModel *m,
                            const QModelIndex &parent = QModelIndex()) {
	QStringList out;
	for (int i = 0; i < m->rowCount(parent); ++i) {
		const QModelIndex idx = m->index(i, 0, parent);
		out << m->data(idx, tab_tree_model::title_role).toString();
		out += visible(m, idx);
	}
	return out;
}

int main(int argc, char **argv) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	// QApplication, not QCoreApplication: this is a *GUI* model -- it answers
	// DecorationRole with a style icon and FontRole with a font -- so it needs a
	// style to exist. Testing it under QCoreApplication segfaults inside
	// QApplication::style(), which is the test being wrong about what it is
	// testing rather than the model being wrong.
	QApplication app(argc, argv);

	const QString dir = QDir::tempPath() + "/hydra-model-test";
	QDir().mkpath(dir);
	const QString path = dir + "/tree.txt";
	{
		QFile f(path);
		f.open(QIODevice::WriteOnly | QIODevice::Truncate);
		f.write("- [f1] folder | Work\n"
		         "  - [a1] unopened | Zebra notes | https://z.example/notes | "
		         "created=2026-01-01T00:00:00 | seen=2026-03-01T00:00:00\n"
		         "  - [a2] unopened | Apple docs | https://a.example/docs | "
		         "created=2026-02-01T00:00:00 | seen=2026-01-15T00:00:00\n"
		         "- [f2] folder | Play\n"
		         "  - [a3] unopened | Music | https://m.example/tunes | "
		         "created=2026-03-01T00:00:00 | seen=2026-02-01T00:00:00\n"
		         "- [a4] unopened | Loose page | https://loose.example/ | "
		         "created=2026-01-15T00:00:00 | seen=2026-03-15T00:00:00\n");
	}

	tab_tree_model model;
	check(model.load(path), "the model loads the outline");

	section("Qt's own model contract");
	{
		QtMessageHandler prev = qInstallMessageHandler(counting_handler);
		g_warnings = 0;
		{
			QAbstractItemModelTester tester(
			  &model, QAbstractItemModelTester::FailureReportingMode::Warning);
			tree_sort_proxy proxy;
			proxy.setSourceModel(&model);
			QAbstractItemModelTester proxy_tester(
			  &proxy, QAbstractItemModelTester::FailureReportingMode::Warning);
			proxy.set_sort_mode(tree_sort_proxy::sort_mode::title_asc);
			proxy.set_search_text("a");
			proxy.set_search_text("");
			proxy.set_sort_mode(tree_sort_proxy::sort_mode::tree_order);
		}
		qInstallMessageHandler(prev);
		check(g_warnings == 0,
		      QString("the model and proxy satisfy QAbstractItemModelTester "
		               "through sorting and filtering (%1 complaint(s))")
		          .arg(g_warnings));
		holds(model, "Qt's own model contract");
	}

	section("shape");
	{
		check(model.rowCount(QModelIndex()) == 3,
		      QString("three top-level rows (%1)").arg(model.rowCount(QModelIndex())));
		const QModelIndex work = model.index(0, 0, QModelIndex());
		check(model.rowCount(work) == 2, "Work holds two");
		check(model.data(work, tab_tree_model::title_role).toString() == "Work",
		      "titles come through the role");
		check(model.rowCount(model.index(2, 0, QModelIndex())) == 0, "and a leaf holds nothing");

		node *n = model.node_by_id("a3");
		check(n && n->title == "Music", "a node can be found by id");
		const QModelIndex idx = model.index_for_node(n);
		check(idx.isValid() && model.data(idx, tab_tree_model::title_role) == "Music",
		      "and turned back into an index that points at it");
		check(model.node_for_index(idx) == n, "which maps back to the same node");
		check(!model.index_for_node(nullptr).isValid(),
		      "a null node has no index, rather than the root's");
		holds(model, "shape");
	}

	section("an imported history marks its row without becoming part of it");
	{
		node *n = model.node_by_id("a3");
		if (n) {
			n->history.entries << history_entry{ "https://p.test/1", "First" }
			                    << history_entry{ "https://p.test/2", "Second" }
			                    << history_entry{ "https://p.test/3", "Third" };
			n->history.index = 2;   // two pages behind it, none ahead
			const QModelIndex idx = model.index_for_node(n);
			// The count lives in its own column now. As a suffix on the title
			// it was the first thing elision ate on a narrow panel, cutting
			// off the only part of the row that was not already obvious.
			const QModelIndex hidx =
			  model.index(idx.row(), tab_tree_model::history_column, idx.parent());
			check(hidx.isValid(), "the row has a history column");
			const QString shown = model.data(hidx, Qt::DisplayRole).toString();
			check(shown == "2 back",
			      QString("which says how many pages are behind it (%1)").arg(shown));
			// `toInt()` is signed and a `QFlags` OR is not, so this compared
			// across signedness and the int was converted. Harmless for two
			// small positive flags, and still worth saying which type the
			// comparison is in: the next flag combination written here
			// inherits whichever answer this line implies.
			check(model.data(hidx, Qt::TextAlignmentRole).toInt() ==
			          int(Qt::AlignRight | Qt::AlignVCenter),
			      "right-aligned, so the numbers line up down the tree");
			// The column is an annotation and nothing else: an icon here would
			// give every row a second one, and a tooltip would replace the
			// url the row already offers.
			check(!model.data(hidx, Qt::DecorationRole).isValid(),
			      "and carries no icon of its own");
			// **The suffix is drawn, not stored**, and these are the three
			// places that would prove otherwise. A row found by typing "back",
			// or sorted under the count rather than its name, would be the
			// display leaking into the data.
			check(model.data(idx, tab_tree_model::title_role).toString() == "Music",
			      "while the title role is untouched, which is what sorting reads");
			check(model.data(idx, Qt::DisplayRole).toString() == "Music",
			      "and the title column carries the title alone");
			check(n->title == "Music", "and so is the node");
			tree_sort_proxy proxy;
			proxy.setSourceModel(&model);
			proxy.set_search_text("back");
			const int for_back = proxy.rowCount(QModelIndex());
			// The control, without which the line above is worthless: a proxy
			// that matched nothing at all would report exactly 0 here too.
			proxy.set_search_text("Music");
			const int for_music = proxy.rowCount(QModelIndex());
			check(for_back == 0 && for_music > 0,
			      QString("no row is found by searching for it, on a proxy that "
			               "does find the row by name (%1 vs %2)")
			          .arg(for_back).arg(for_music));
			proxy.set_search_text("");

			// The counts either side, since the dialog states both.
			check(n->history.back_count() == 2 && n->history.forward_count() == 0,
			      "a tab at the end of its history has nothing ahead");
			n->history.index = 0;
			check(n->history.back_count() == 0 && n->history.forward_count() == 2,
			      "and one at the start has nothing behind");
			// **Not silence.** Counting backwards from the start gives zero,
			// and a row that said nothing would hide a record that exists --
			// 30 of the 1144 recovered from the crashed Chromium session were
			// exactly this shape.
			const QString at_start = model.data(hidx, Qt::DisplayRole).toString();
			check(at_start == "2 ahead",
			      QString("so its row counts the other way instead (%1)")
			          .arg(at_start));
			// And back wins where both apply, so the row never carries two
			// numbers.
			n->history.index = 1;
			const QString middle = model.data(hidx, Qt::DisplayRole).toString();
			check(middle == "1 back",
			      QString("with one page either side, it counts backwards (%1)")
			          .arg(middle));
			n->history = tab_history{};
			check(!model.data(hidx, Qt::DisplayRole).isValid(),
			      "and a tab with no record leaves the column empty rather "
			      "than drawing a zero");
		}
		holds(model, "history suffix");
	}

	section("sorting keeps the nesting and groups folders first");
	{
		tree_sort_proxy proxy;
		proxy.setSourceModel(&model);
		proxy.set_sort_mode(tree_sort_proxy::sort_mode::title_asc);

		const QStringList seen = visible(&proxy);
		check(seen.value(0) == "Play" || seen.value(0) == "Work",
		      QString("a folder is first, not the loose page (%1)").arg(seen.value(0)));
		check(seen.indexOf("Loose page") > seen.indexOf("Work") &&
		          seen.indexOf("Loose page") > seen.indexOf("Play"),
		      "the loose leaf sorts after both folders, whatever its title");
		check(seen.indexOf("Apple docs") < seen.indexOf("Zebra notes"),
		      "and siblings are alphabetical within their folder");
		check(seen.contains("Music") && seen.size() == 6,
		      QString("every node is still present — sorting is not filtering (%1)")
		          .arg(seen.join(", ")));
		holds(model, "sorting keeps the nesting and groups f");
	}

	section("in tree order a tab between two folders is shown between them");
	{
		// Grouping folders first is a sort's; in tree order it drew a tab
		// dropped between two folders after all of them, so the drop seemed
		// to go elsewhere (`tree_sort_proxy::lessThan`).
		tab_tree_model tm;
		tm.add_folder(nullptr, "A");
		tm.add_tab(nullptr, "loose", "https://loose.test/");
		tm.add_folder(nullptr, "B");
		tree_sort_proxy proxy;
		proxy.setSourceModel(&tm);
		proxy.set_sort_mode(tree_sort_proxy::sort_mode::tree_order);
		QStringList seen;
		for (int r = 0; r < proxy.rowCount(); ++r)
			seen << proxy.index(r, 0).data(Qt::DisplayRole).toString();
		check(seen == QStringList({ "A", "loose", "B" }),
		      QString("A, loose, B (%1)").arg(seen.join(", ")));
		proxy.set_sort_mode(tree_sort_proxy::sort_mode::title_asc);
		seen.clear();
		for (int r = 0; r < proxy.rowCount(); ++r)
			seen << proxy.index(r, 0).data(Qt::DisplayRole).toString();
		check(seen == QStringList({ "A", "B", "loose" }),
		      QString("and sorted by title, folders first (%1)").arg(seen.join(", ")));
	}

	section("every tab as one list, the one seen last first (sec 5.2 flat sort)");
	{
		QtMessageHandler prev = qInstallMessageHandler(counting_handler);
		g_warnings = 0;
		tree_flat_proxy flat;
		QAbstractItemModelTester flat_tester(
		  &flat, QAbstractItemModelTester::FailureReportingMode::Warning);
		flat.setSourceModel(&model);
		QSortFilterProxyModel sorted;
		sorted.setSourceModel(&flat);
		sorted.setSortRole(tab_tree_model::last_seen_role);
		sorted.sort(0, Qt::DescendingOrder);

		const QStringList seen = visible(&sorted);
		check(seen == QStringList({ "Loose page", "Zebra notes", "Music", "Apple docs" }),
		      QString("the four tabs, newest seen first, folders gone and nesting "
		               "dissolved (%1)").arg(seen.join(", ")));
		{
			int zebra_row = -1;
			for (int r = 0; r < flat.rowCount(); ++r)
				if (flat.index(r, 0).data(tab_tree_model::title_role).toString() == "Zebra notes")
					zebra_row = r;
			const QString tip = flat.index(zebra_row, 0).data(Qt::ToolTipRole).toString();
			check(tip.startsWith("https://z.example/notes") && tip.contains("in Work"),
			      QString("a row's tooltip gives its address and folder (%1)")
			          .arg(QString(tip).replace('\n', " / ")));
		}
		check(flat.mapToSource(flat.index(0, 0)).isValid() &&
		          model.node_for_index(flat.mapToSource(flat.index(0, 0))) != nullptr,
		      "a row maps back to the node in the tree");

		flat.set_search_text("EXAMPLE/DOCS");
		check(visible(&sorted) == QStringList({ "Apple docs" }),
		      QString("the search reads the address and ignores case (%1)")
		          .arg(visible(&sorted).join(", ")));
		flat.set_search_text("");

		// A tab looked at now moves to the top, by the same dataChanged the
		// tree's open_node sends.
		node *apple = model.node_by_id("a2");
		apple->last_seen = QDateTime::fromString("2026-04-01T00:00:00", Qt::ISODate);
		model.refresh_node(apple);
		check(visible(&sorted).value(0) == "Apple docs",
		      QString("a tab just seen sorts first (%1)").arg(visible(&sorted).join(", ")));

		// A tab added inside a folder appears without anything asking.
		node *work = model.node_by_id("f1");
		node *added = model.add_tab(work, "Added later", "https://added.example/");
		check(visible(&sorted).contains("Added later") && flat.rowCount() == 5,
		      QString("a tab added to a folder joins the list (%1 rows)").arg(flat.rowCount()));
		model.remove_node(added);
		check(flat.rowCount() == 4 && !visible(&sorted).contains("Added later"),
		      QString("and leaves it when removed (%1 rows)").arg(flat.rowCount()));
		// Put back, for the sections after this one.
		apple->last_seen = QDateTime::fromString("2026-01-15T00:00:00", Qt::ISODate);
		model.refresh_node(apple);
		qInstallMessageHandler(prev);
		check(g_warnings == 0,
		      QString("the flat list satisfies QAbstractItemModelTester throughout "
		               "(%1 complaint(s))").arg(g_warnings));
		holds(model, "every tab as one list");
	}

	section("keeping a sorted order makes it the tree's own (sec 5.2)");
	{
		tree_sort_proxy proxy;
		proxy.setSourceModel(&model);
		proxy.set_sort_mode(tree_sort_proxy::sort_mode::title_asc);
		node *work = model.node_by_id("f1");
		node *zebra = model.node_by_id("a1");
		node *apple = model.node_by_id("a2");
		const QPersistentModelIndex held(model.index_for_node(zebra));
		int changes = 0;
		const QMetaObject::Connection counted =
		  QObject::connect(&model, &tab_tree_model::structure_changed,
		                   [&changes] { ++changes; });

		QHash<node *, QList<node *>> wrong;
		wrong.insert(work, { zebra, zebra });
		check(model.adopt_order(wrong) == 0 && work->children.value(0) == zebra,
		      "a list that is not the folder's own children is refused, nothing moved");

		QHash<node *, QList<node *>> want;
		want.insert(work, { apple, zebra });
		check(model.adopt_order(want) == 1, "a permutation is taken");
		check(work->children == QList<node *>({ apple, zebra }) &&
		          apple->order == 0 && zebra->order == 1,
		      "the children and their order numbers follow it");
		check(held.isValid() && held.row() == 1 &&
		          model.node_for_index(held) == zebra,
		      QString("a persistent index follows its node across (row %1)").arg(held.row()));
		check(changes == 1, QString("structure_changed once, so the shell saves (%1)").arg(changes));
		proxy.set_sort_mode(tree_sort_proxy::sort_mode::tree_order);
		check(visible(&proxy).mid(0, 3) == QStringList({ "Work", "Apple docs", "Zebra notes" }),
		      QString("tree order now shows it (%1)").arg(visible(&proxy).join(", ")));
		check(model.adopt_order(want) == 0, "and the same order again changes nothing");

		// Put back, for the sections after this one.
		QHash<node *, QList<node *>> back;
		back.insert(work, { zebra, apple });
		model.adopt_order(back);
		QObject::disconnect(counted);
		holds(model, "keeping a sorted order");
	}

	section("show one kind of tab, in the tree and in the flat list (sec 5.3)");
	{
		tree_sort_proxy proxy;
		proxy.setSourceModel(&model);
		tree_flat_proxy flat;
		flat.setSourceModel(&model);
		node *music = model.node_by_id("a3");
		music->type = node_type::open_tab;
		model.refresh_node(music);

		proxy.set_shown(tree_sort_proxy::shown::open);
		check(visible(&proxy) == QStringList({ "Play", "Music" }),
		      QString("open tabs: the open one and its folder only (%1)")
		          .arg(visible(&proxy).join(", ")));
		flat.set_shown(int(tree_sort_proxy::shown::open));
		check(visible(&flat) == QStringList({ "Music" }),
		      QString("and the flat list agrees (%1)").arg(visible(&flat).join(", ")));

		music->type = node_type::suspended_tab;
		model.refresh_node(music);
		check(visible(&proxy).contains("Music") && flat.rowCount() == 1,
		      "a suspended tab counts as open, as it is in the strip");
		proxy.set_shown(tree_sort_proxy::shown::suspended);
		flat.set_shown(int(tree_sort_proxy::shown::suspended));
		check(visible(&proxy) == QStringList({ "Play", "Music" }) &&
		          visible(&flat) == QStringList({ "Music" }),
		      QString("suspended tabs: that one and its folder, in both (%1)")
		          .arg(visible(&proxy).join(", ")));
		music->type = node_type::open_tab;
		model.refresh_node(music);
		check(visible(&proxy).isEmpty() && flat.rowCount() == 0,
		      QString("and woken, it leaves both (%1; %2 flat)").arg(visible(&proxy).join(", ")).arg(flat.rowCount()));
		// The other way: a tab that comes to match inside a folder shown for
		// nothing else brings the folder with it.
		node *zebra_tab = model.node_by_id("a1");
		zebra_tab->type = node_type::suspended_tab;
		model.refresh_node(zebra_tab);
		check(visible(&proxy) == QStringList({ "Work", "Zebra notes" }),
		      QString("and a tab suspended in a hidden folder appears, folder and "
		              "all (%1)").arg(visible(&proxy).join(", ")));
		zebra_tab->type = node_type::unopened_tab;
		model.refresh_node(zebra_tab);
		music->type = node_type::suspended_tab;
		model.refresh_node(music);

		proxy.set_shown(tree_sort_proxy::shown::unopened);
		const QStringList unopened = visible(&proxy);
		check(!unopened.contains("Music") && !unopened.contains("Play") &&
		          unopened.contains("Loose page") && unopened.contains("Work"),
		      QString("not yet opened: the rest, and an emptied folder goes (%1)")
		          .arg(unopened.join(", ")));
		proxy.set_search_text("zebra");
		check(visible(&proxy) == QStringList({ "Work", "Zebra notes" }),
		      QString("and it composes with the search (%1)").arg(visible(&proxy).join(", ")));
		proxy.set_search_text("Work");
		check(visible(&proxy).isEmpty(),
		      "a folder's own name does not show it when a kind of tab is asked for");

		// A tab opened while only unopened ones are shown leaves the flat list.
		flat.set_shown(int(tree_sort_proxy::shown::unopened));
		const int before = flat.rowCount();
		node *loose = model.node_by_id("a4");
		loose->type = node_type::open_tab;
		model.refresh_node(loose);
		check(flat.rowCount() == before - 1,
		      QString("a tab opened leaves the not-yet-opened list (%1 -> %2)")
		          .arg(before).arg(flat.rowCount()));

		loose->type = node_type::unopened_tab;
		music->type = node_type::unopened_tab;
		model.refresh_node(loose);
		model.refresh_node(music);
		proxy.set_search_text("");
		proxy.set_shown(tree_sort_proxy::shown::all);
		check(visible(&proxy).size() == 6, "and All shows the whole tree again");
		holds(model, "show one kind of tab");
	}

	section("the search finds a tag, whole or by a leading # (sec 5.3)");
	{
		tree_sort_proxy proxy;
		proxy.setSourceModel(&model);
		tree_flat_proxy flat;
		flat.setSourceModel(&model);
		node *loose = model.node_by_id("a4");
		model.update_node(loose, loose->title, loose->url, { "reading", "party" });
		proxy.set_search_text("reading");
		check(visible(&proxy) == QStringList({ "Loose page" }),
		      QString("a whole tag finds its tab (%1)").arg(visible(&proxy).join(", ")));
		proxy.set_search_text("art");
		check(!visible(&proxy).contains("Loose page"),
		      "a piece of a tag does not, or 'art' would find 'party'");
		proxy.set_search_text("#rea");
		check(visible(&proxy).contains("Loose page"), "a leading # matches a tag's start");
		proxy.set_search_text("#");
		check(visible(&proxy) == QStringList({ "Loose page" }),
		      QString("and # alone every tagged tab (%1)").arg(visible(&proxy).join(", ")));
		flat.set_search_text("Reading");
		check(visible(&flat) == QStringList({ "Loose page" }),
		      "the flat list answers alike, case ignored");
		model.update_node(loose, loose->title, loose->url, {});
		holds(model, "the search finds a tag");
	}

	section("sites with their own settings (sec 5.3, by policy state)");
	{
		tree_sort_proxy proxy;
		proxy.setSourceModel(&model);
		tree_flat_proxy flat;
		flat.setSourceModel(&model);
		proxy.set_shown(tree_sort_proxy::shown::own_settings);
		check(visible(&proxy).isEmpty(), "with no site test set, no tab has its own settings");
		QString asked;
		const auto test = [&asked](const QString &url) {
			asked = url;
			return url.contains("m.example");
		};
		proxy.set_site_test(test);
		proxy.refilter();
		check(visible(&proxy) == QStringList({ "Play", "Music" }),
		      QString("the tab on such a site and its folder (%1)").arg(visible(&proxy).join(", ")));
		check(!asked.isEmpty(), "the test is handed the tab's address");
		flat.set_site_test(test);
		flat.set_shown(int(tree_sort_proxy::shown::own_settings));
		check(visible(&flat) == QStringList({ "Music" }), "and the flat list agrees");
		proxy.set_shown(tree_sort_proxy::shown::all);
		holds(model, "sites with their own settings");
	}

	section("search keeps a hit's ancestors, or the hit is invisible");
	{
		tree_sort_proxy proxy;
		proxy.setSourceModel(&model);
		proxy.set_search_text("zebra");

		const QStringList seen = visible(&proxy);
		check(seen.contains("Zebra notes"), "the matching leaf is shown");
		check(seen.contains("Work"),
		      "and the folder containing it, or it would be inside something hidden");
		check(!seen.contains("Play") && !seen.contains("Music"),
		      QString("while an unrelated branch is gone entirely (%1)")
		          .arg(seen.join(", ")));
		check(!seen.contains("Apple docs"),
		      "and a sibling that does not match is not carried along");
		holds(model, "search keeps a hit's ancestors, or the");
	}

	section("search looks at the url too, and ignores case");
	{
		tree_sort_proxy proxy;
		proxy.setSourceModel(&model);

		proxy.set_search_text("m.example");
		check(visible(&proxy).contains("Music"),
		      "a url match counts, since that is what the user typed to find it");

		proxy.set_search_text("ZEBRA");
		check(visible(&proxy).contains("Zebra notes"), "case is ignored");

		proxy.set_search_text("nothing here matches");
		check(visible(&proxy).isEmpty(),
		      QString("a search with no hits shows nothing rather than everything (%1)")
		          .arg(visible(&proxy).join(", ")));

		proxy.set_search_text("");
		check(visible(&proxy).size() == 6, "and clearing it brings the tree back");
		holds(model, "search looks at the url too, and ignor");
	}

	section("a folder that matches by name");
	{
		// Worth pinning because it surprises: the search keeps a node and its
		// ancestors, not its descendants, so matching a folder shows the folder
		// without its contents. That is what the header describes; a test says so
		// out loud, so changing it later is a decision rather than a slip.
		tree_sort_proxy proxy;
		proxy.setSourceModel(&model);
		proxy.set_search_text("Play");
		const QStringList seen = visible(&proxy);
		check(seen.contains("Play"), "the folder is shown");
		check(!seen.contains("Music"),
		      QString("and its non-matching children are not (%1)").arg(seen.join(", ")));
		holds(model, "a folder that matches by name");
	}

	section("dragging a tab about, which the tree could not do at all");
	{
		// The model implemented the read-only half of QAbstractItemModel and
		// nothing else, so the view refused every drag: a tab could be moved
		// only by the AI reorganizer or by editing the outline file by hand.
		tab_tree_model m;
		check(m.load(path), "a tree loads");
		node *root = m.root();
		check(root->children.size() >= 1,
		      QString("with a folder in it (%1 children)").arg(root->children.size()));
		node *folder = root->children.first();
		check(folder->is_folder(), "which is a folder");
		node *tab = folder->children.isEmpty() ? nullptr : folder->children.first();
		check(tab != nullptr, "holding a tab");
		if (!tab) return 1;

		// The flags a view asks about before it will start a drag at all.
		const QModelIndex fi = m.index_for_node(folder);
		const QModelIndex ti = m.index_for_node(tab);
		check(m.flags(ti) & Qt::ItemIsDragEnabled, "a tab can be dragged");
		check(m.flags(fi) & Qt::ItemIsDropEnabled, "a folder accepts a drop");
		// **This assertion used to be the opposite one**, and the reason it
		// changed is worth keeping: a tab refused drops because "inside a tab"
		// named nothing, so the gesture would have meant "beside it" on one row
		// and "inside it" on the next. Sub-tabs (sec 5.5) give it a place to mean,
		// so the gesture is uniform -- onto a row puts it under that row.
		check(m.flags(ti) & Qt::ItemIsDropEnabled,
		      "and so does a tab, now that a tab can hold sub-tabs");
		check(m.flags(QModelIndex()) & Qt::ItemIsDropEnabled,
		      "and the root does, so a tab can be dragged out to the top level");

		// A second folder to move things between.
		node *other = m.add_folder(root, "Elsewhere");
		check(other && other->is_folder(), "a folder can be made");
		check(other->id != folder->id, "with an id of its own");

		const QString moved_id = tab->id;
		QMimeData *md = m.mimeData({ ti });
		check(md && md->hasFormat("application/x-hydra-node-ids"),
		      "a drag carries node ids");
		// By id, not by url: the id is what state/<id>.blob and the outline file
		// are keyed by, so moving by url would silently produce a tab that had
		// forgotten where it had been.
		check(md && QString::fromUtf8(md->data("application/x-hydra-node-ids"))
		                .contains(moved_id),
		      "naming the node that was picked up");

		const int before = folder->children.size();
		check(m.dropMimeData(md, Qt::MoveAction, -1, 0, m.index_for_node(other)),
		      "and dropping it on another folder is accepted");
		check(folder->children.size() == before - 1, "it leaves where it was");
		check(!other->children.isEmpty() &&
		          other->children.last()->id == moved_id,
		      "and arrives where it was dropped, keeping its id");
		delete md;
		holds(m, "dragging a tab about, which the tree c");
	}

	section("reordering a row inside the folder it is already in");
	{
		// The case the drop tests above never made: source parent == target
		// parent. Qt hands `dropMimeData` a row measured against the model as it
		// stands *now*, before anything is removed -- so a move that takes the
		// node out of that same list first has shortened it under the row it was
		// given, and inserting at the number it was handed lands one place too
		// far down. Only when moving *downwards*: dragging upwards removes from
		// below the insertion point and is unaffected, which is why this is the
		// kind of bug that reads as "sometimes".
		// Each case starts from the same four rows. The first version of this
		// shared one folder across the cases, so case 1's wrong answer became
		// case 2's starting position and all three failed together -- three
		// reports of one fault, and no way to see from the output which of them
		// was independently broken.
		tab_tree_model m;
		node *folder = m.add_folder(m.root(), "Reading");
		const auto titles = [&] {
			QStringList out;
			for (node *c : folder->children)
				out << c->title;
			return out;
		};
		const auto reset = [&] {
			while (!folder->children.isEmpty())
				m.remove_node(folder->children.first());
			for (const char *t : { "Alpha", "Beta", "Gamma", "Delta" })
				m.add_tab(folder, QString::fromLatin1(t), "http://x/");
		};
		// `at` is a row counted against the list as it stands before the move,
		// which is what a view hands `dropMimeData`.
		const auto drag = [&](const QString &what, int at) {
			node *pick = nullptr;
			for (node *c : folder->children)
				if (c->title == what)
					pick = c;
			if (!pick)
				return false;
			QMimeData *md = m.mimeData({ m.index_for_node(pick) });
			const bool ok = m.dropMimeData(md, Qt::MoveAction, at, 0,
			                                m.index_for_node(folder));
			delete md;
			return ok;
		};

		reset();
		check(titles() == QStringList({ "Alpha", "Beta", "Gamma", "Delta" }),
		      "four tabs in a folder, in the order they were added");

		// Downwards: Alpha dropped between Gamma and Delta, which is row 3.
		reset();
		check(drag("Alpha", 3), "dropping a row between two of its own siblings");
		check(titles() == QStringList({ "Beta", "Gamma", "Alpha", "Delta" }),
		      QString("lands it where it was dropped, not past it (%1)")
		          .arg(titles().join(", ")));

		// Downwards to the very end, the case that appends either way and so
		// cannot tell a correct implementation from the broken one on its own.
		reset();
		check(drag("Alpha", 4), "dropping a row past the last of its siblings");
		check(titles() == QStringList({ "Beta", "Gamma", "Delta", "Alpha" }),
		      QString("puts it last (%1)").arg(titles().join(", ")));

		// Upwards, which never had the fault and must not acquire one.
		reset();
		check(drag("Delta", 1), "dragging the last row up to row 1");
		check(titles() == QStringList({ "Alpha", "Delta", "Beta", "Gamma" }),
		      QString("lands it there (%1)").arg(titles().join(", ")));

		// Onto the position it already occupies: a real gesture, and the one
		// most likely to be broken by an over-eager correction.
		reset();
		check(drag("Beta", 2), "dropping a row back into its own gap");
		check(titles() == QStringList({ "Alpha", "Beta", "Gamma", "Delta" }),
		      QString("changes nothing (%1)").arg(titles().join(", ")));

		// `order` is what the outline file records and what tree-order sorting
		// reads, so a move that does not renumber it is a move the next save
		// undoes -- the row would be back where it started on the next launch.
		reset();
		drag("Alpha", 3);
		bool numbered = true;
		for (int i = 0; i < folder->children.size(); ++i)
			if (folder->children.at(i)->order != i)
				numbered = false;
		check(numbered, "and sibling order is renumbered to match the new list");

		// A drop from *another* parent at the same row must be unaffected,
		// which is the usual regression when an off-by-one is patched with a
		// blanket decrement.
		reset();
		node *elsewhere = m.add_folder(m.root(), "Elsewhere");
		node *visitor   = m.add_tab(elsewhere, "Visitor", "http://y/");
		QMimeData *md = m.mimeData({ m.index_for_node(visitor) });
		check(m.dropMimeData(md, Qt::MoveAction, 1, 0, m.index_for_node(folder)),
		      "a tab from another folder drops in at row 1");
		delete md;
		QStringList with_visitor{ "Alpha", "Visitor", "Beta", "Gamma" };
		with_visitor << "Delta";
		check(titles() == with_visitor,
		      QString("exactly at row 1 (%1)").arg(titles().join(", ")));

		// Two rows at once, dragged downwards together. Each removal shortens
		// the list under the insertion point, so the correction has to hold for
		// the second node as well as the first.
		reset();
		const QModelIndex first  = m.index_for_node(folder->children.at(0));
		const QModelIndex second = m.index_for_node(folder->children.at(1));
		QMimeData *pair = m.mimeData({ first, second });
		check(m.dropMimeData(pair, Qt::MoveAction, 3, 0, m.index_for_node(folder)),
		      "two rows dropped together before the last one");
		delete pair;
		check(titles() == QStringList({ "Gamma", "Alpha", "Beta", "Delta" }),
		      QString("both land in front of it, in order (%1)")
		          .arg(titles().join(", ")));
		holds(m, "reordering inside one folder");
	}

	section("a deleted tab can be reopened, faithfully");
	{
		tab_tree_model m;
		node *folder = m.add_folder(m.root(), "Reading");
		m.add_tab(folder, "A", "http://a/");
		node *b = m.add_tab(folder, "B", "http://b/");
		m.add_tab(folder, "C", "http://c/");
		m.set_locked(b, true, "http://b/pinned");

		check(!m.has_closed(), "nothing to reopen before anything is deleted");
		m.remove_node(b, /*remember=*/true);
		check(folder->children.size() == 2, "the tab is gone");
		check(m.has_closed(), "and it is reopenable");

		node *back = m.reopen_closed();
		check(back != nullptr, "reopen returns the restored node");
		check(folder->children.size() == 3, "the tab is back");
		check(folder->children.size() == 3 && folder->children.at(1) == back,
		      "restored at the index it was deleted from, not the end");
		check(back && back->title == "B" && back->url == "http://b/pinned",
		      "with its title and its pinned url");
		check(back && back->locked,
		      "and still locked: a faithful copy keeps the pin, unlike a duplicate");
		check(!m.has_closed(), "and the stack is empty again");
	}

	section("duplicating a multi-selection copies each root once");
	{
		tab_tree_model m;
		node *f = m.add_folder(m.root(), "F");
		node *a = m.add_tab(f, "a", "http://a/");
		node *loose = m.add_tab(m.root(), "loose", "http://l/");
		// The folder, its child, and a loose tab: only the folder and the loose
		// tab are roots -- duplicating the folder already copies the child.
		const int made = m.duplicate_nodes({f, a, loose});
		check(made == 2, "two roots duplicated; the covered child is not a third");
		check(m.root()->children.size() == 4,
		      "F and its copy, then loose and its copy");
	}

	section("a node moves up and down among its siblings, and stops at the ends");
	{
		tab_tree_model m;
		node *f = m.add_folder(m.root(), "F");
		node *a = m.add_tab(f, "a", "http://a/");
		node *b = m.add_tab(f, "b", "http://b/");
		node *c = m.add_tab(f, "c", "http://c/");
		auto order = [&] {
			QString s;
			for (node *k : f->children)
				s += k->title;
			return s;
		};
		check(order() == "abc", "starting order");
		check(m.move_sibling(b, -1) && order() == "bac", "b moves up past a");
		check(m.move_sibling(b, 1) && order() == "abc", "and back down again");
		check(!m.move_sibling(c, 1) && order() == "abc",
		      "the last child will not move down");
		check(!m.move_sibling(a, -1) && order() == "abc",
		      "and the first will not move up");
	}

	section("grouping wraps the selected rows in a new folder in place");
	{
		tab_tree_model m;
		node *a = m.add_tab(m.root(), "a", "http://a/");
		node *b = m.add_tab(m.root(), "b", "http://b/");
		node *c = m.add_tab(m.root(), "c", "http://c/");
		node *d = m.add_tab(m.root(), "d", "http://d/");
		(void)a; (void)d;
		node *f = m.group_into_folder({b, c}, "Grp");
		check(f && f->is_folder() && f->title == "Grp", "a new folder is made");
		check(f && f->parent == m.root(), "under the shared parent");
		check(f && f->children.size() == 2, "holding both grouped rows");
		check(b->parent == f && c->parent == f,
		       "and the grouped rows now live inside it");
		check(f->children.value(0) == b && f->children.value(1) == c,
		       "in the order they were given");
		check(m.root()->children.size() == 3,
		       "root keeps a, the new folder and d");
		check(m.root()->children.indexOf(f) == 1,
		       "and the folder took the first grouped row's place");
		holds(m, "grouping wraps the selected rows in a new fo");
	}

	section("grouping takes selection roots and leaves a pinned row put");
	{
		tab_tree_model m;
		node *outer = m.add_folder(m.root(), "outer");
		node *inner = m.add_tab(outer, "inner", "http://in/");
		node *pin = m.add_tab(m.root(), "pin", "http://p/");
		pin->locked = true;
		node *plain = m.add_tab(m.root(), "plain", "http://q/");
		node *f = m.group_into_folder({outer, inner, pin, plain}, "G");
		check(f && f->children.size() == 2,
		       "only the two movable roots move in");
		check(outer->parent == f && plain->parent == f, "outer and plain");
		check(inner->parent == outer,
		       "the covered child travels inside its own folder, not separately");
		check(pin->parent == m.root(), "the pinned row stays where it was");
		holds(m, "grouping takes selection roots and leaves a ");
	}

	section("grouping nothing movable makes no folder");
	{
		tab_tree_model m;
		node *pin = m.add_tab(m.root(), "pin", "http://p/");
		pin->locked = true;
		check(m.group_into_folder({pin}, "X") == nullptr,
		       "a lone pinned row cannot be grouped");
		check(m.root()->children.size() == 1, "and nothing was added to the tree");
		holds(m, "grouping nothing movable makes no folder");
	}

	section("dissolving a folder lifts its children into its place");
	{
		tab_tree_model m;
		node *a = m.add_tab(m.root(), "a", "http://a/");
		node *f = m.add_folder(m.root(), "F");
		node *x = m.add_tab(f, "x", "http://x/");
		node *y = m.add_tab(f, "y", "http://y/");
		node *b = m.add_tab(m.root(), "b", "http://b/");
		(void)a; (void)b;
		check(m.dissolve_folder(f), "the folder dissolves");
		check(m.root()->children.size() == 4,
		       "its children take its place at root (a, x, y, b)");
		check(x->parent == m.root() && y->parent == m.root(),
		       "the children now sit under the grandparent");
		check(m.root()->children.indexOf(x) == 1 &&
		      m.root()->children.indexOf(y) == 2,
		       "in order, where the folder was (after a)");
		holds(m, "dissolving a folder lifts its children into ");
	}

	section("dissolving is refused when a child is locked");
	{
		tab_tree_model m;
		node *f = m.add_folder(m.root(), "F");
		node *x = m.add_tab(f, "x", "http://x/");
		x->locked = true;
		check(!m.dissolve_folder(f),
		       "a folder with a locked child does not dissolve");
		check(x->parent == f, "and the locked child stays where it is");
		check(m.root()->children.size() == 1, "the folder is still there");
		holds(m, "dissolving is refused when a child is locked");
	}

	section("dissolving keeps a nested folder whole");
	{
		tab_tree_model m;
		node *outer = m.add_folder(m.root(), "outer");
		node *inner = m.add_folder(outer, "inner");
		node *t = m.add_tab(inner, "t", "http://t/");
		check(m.dissolve_folder(outer), "the outer folder dissolves");
		check(inner->parent == m.root(), "the inner folder moves up whole");
		check(t->parent == inner, "with its own child still inside it");
		holds(m, "dissolving keeps a nested folder whole");
	}

	section("moving a tab out of its folder promotes it to the folder's level");
	{
		tab_tree_model m;
		node *outer = m.add_folder(m.root(), "outer");
		node *a = m.add_tab(outer, "a", "http://a/");
		node *b = m.add_tab(outer, "b", "http://b/");
		node *after = m.add_tab(m.root(), "after", "http://z/");
		(void)after;
		check(m.move_out(a), "the tab moves out");
		check(a->parent == m.root(), "it now sits at the folder's level");
		check(m.root()->children.indexOf(a) ==
		      m.root()->children.indexOf(outer) + 1,
		       "just after the folder it left");
		check(outer->children.size() == 1 && b->parent == outer,
		       "and the sibling it left behind stays inside");
		holds(m, "moving a tab out of its folder promotes it t");
	}

	section("moving out is refused at the top level and for a locked tab");
	{
		tab_tree_model m;
		node *top = m.add_tab(m.root(), "top", "http://t/");
		check(!m.move_out(top), "a top-level tab has nowhere to move out to");
		node *f = m.add_folder(m.root(), "f");
		node *x = m.add_tab(f, "x", "http://x/");
		x->locked = true;
		check(!m.move_out(x), "a locked tab does not move out");
		check(x->parent == f, "it stays where it is");
		holds(m, "moving out is refused at the top level and f");
	}

	section("undo puts back the last delete, all of it, where it was");
	{
		tab_tree_model m;
		node *f = m.add_folder(m.root(), "f");
		node *a = m.add_tab(f, "a", "http://a/");
		node *b = m.add_tab(f, "b", "http://b/");
		node *c = m.add_tab(f, "c", "http://c/");
		(void)b;
		check(!m.can_undo_delete(), "nothing to undo before a delete");
		check(m.remove_nodes({ a, c }, /*remember=*/true) == 2, "two rows deleted at once");
		check(m.can_undo_delete(), "and undo is offered");
		check(m.undo_delete() == 2, "one undo brings back both");
		QStringList order;
		for (node *k : f->children)
			order << k->title;
		check(order == QStringList({ "a", "b", "c" }),
		      QString("each where it was (%1)").arg(order.join(",")));
		check(!m.can_undo_delete(), "and there is nothing left to undo");
		holds(m, "undo puts back the last delete");
	}

	section("undo is already offered when the delete is announced");
	{
		// The shell reads Undo's enabled state from `structure_changed`; a
		// count set after the signal left it greyed after the delete it was
		// for, which a fresh delete after an undo showed.
		tab_tree_model m;
		node *a = m.add_tab(m.root(), "a", "http://a/");
		node *b = m.add_tab(m.root(), "b", "http://b/");
		m.remove_node(a, true);
		m.undo_delete();
		bool seen = false;
		QObject::connect(&m, &tab_tree_model::structure_changed, &m,
		                 [&] { seen = m.can_undo_delete(); });
		m.remove_node(b, true);
		check(seen, "can_undo_delete is true inside the delete's own signal");
	}

	section("undo is only for the last delete, and a reopen spends it");
	{
		tab_tree_model m;
		node *x = m.add_tab(m.root(), "x", "http://x/");
		node *y = m.add_tab(m.root(), "y", "http://y/");
		m.remove_node(x, true);
		m.remove_node(y, true);
		check(m.undo_delete() == 1 && m.root()->children.size() == 1 &&
		          m.root()->children.first()->title == "y",
		      "undo brings back only the last one");
		check(m.has_closed(), "the older one is still in Recently Closed");
		node *z = m.add_tab(m.root(), "z", "http://z/");
		m.remove_node(z, true);
		check(m.reopen_closed() != nullptr, "a reopen of the newest");
		check(!m.can_undo_delete(), "spends the undo rather than undoing something else");
		node *w = m.add_tab(m.root(), "w", "http://w/");
		m.remove_node(w, false);
		check(!m.can_undo_delete(), "and an internal removal is never undoable");
	}

	section("moving into a folder puts a row at the end of that folder");
	{
		tab_tree_model m;
		node *work = m.add_folder(m.root(), "work");
		node *kept = m.add_tab(work, "kept", "http://k/");
		node *loose = m.add_tab(m.root(), "loose", "http://l/");
		check(m.move_into(loose, work), "a top-level tab moves into a folder");
		check(loose->parent == work && work->children.last() == loose &&
		          kept->parent == work,
		      "at the end, beside what was already there");
		check(m.move_into(loose, nullptr) && loose->parent == m.root(),
		      "and a null folder is the top level");
		holds(m, "moving into a folder puts a row at the end");
	}

	section("moving into a folder keeps the drop's refusals");
	{
		tab_tree_model m;
		node *outer = m.add_folder(m.root(), "outer");
		node *inner = m.add_folder(outer, "inner");
		node *tab = m.add_tab(m.root(), "tab", "http://t/");
		check(!m.move_into(outer, inner), "a folder does not go inside itself");
		check(inner->parent == outer && outer->parent == m.root(),
		      "and nothing moved");
		check(!m.move_into(tab, tab), "nor a row into itself");
		tab->locked = true;
		check(!m.move_into(tab, outer) && tab->parent == m.root(),
		      "a locked row stays where it is");
		check(!m.move_into(inner, outer), "nor is it moved to where it already is");
		holds(m, "moving into a folder keeps the drop's refusals");
	}

	section("the folders offered are the ones a move would accept");
	{
		tab_tree_model m;
		node *a = m.add_folder(m.root(), "a");
		node *a1 = m.add_folder(a, "a1");
		node *b = m.add_folder(m.root(), "b");
		node *t = m.add_tab(a, "t", "http://t/");
		const QList<node *> for_t = m.move_targets(t);
		check(!for_t.contains(a) && for_t.contains(a1) && for_t.contains(b),
		      "a tab is offered every folder but the one it is in");
		const QList<node *> for_a = m.move_targets(a);
		check(!for_a.contains(a) && !for_a.contains(a1) && for_a.contains(b),
		      "a folder is not offered itself or anything inside it");
		check(!m.move_targets(t).contains(t), "and a tab is never a target");
	}

	section("recently closed remembers each tab newest-first and reopens any");
	{
		tab_tree_model m;
		node *a = m.add_tab(m.root(), "alpha", "http://a/");
		node *b = m.add_tab(m.root(), "beta", "http://b/");
		node *c = m.add_tab(m.root(), "gamma", "http://c/");
		m.remove_node(a, /*remember=*/true);
		m.remove_node(b, /*remember=*/true);
		m.remove_node(c, /*remember=*/true);
		check(m.closed_count() == 3, "three closed tabs are remembered");
		check(m.closed_title(0) == "gamma", "newest first is gamma");
		check(m.closed_title(1) == "beta", "then beta");
		check(m.closed_title(2) == "alpha", "then alpha");
		node *back = m.reopen_closed_at(1);
		holds(m, "after reopening by index rather than the newest");
		check(back && back->title == "beta",
		       "reopening index 1 brings back beta, not the newest");
		check(m.closed_count() == 2, "and that one leaves the list");
		check(m.closed_title(0) == "gamma" && m.closed_title(1) == "alpha",
		       "the rest stay in newest-first order");
		node *last = m.reopen_closed();
		check(last && last->title == "gamma",
		       "reopen_closed still takes the most recent");
	}

	section("a multi-selection deletes as top-level roots, dropping covered children");
	{
		tab_tree_model m;
		node *folder = m.add_folder(m.root(), "F");
		node *a = m.add_tab(folder, "a", "http://a/");
		m.add_tab(folder, "b", "http://b/");
		node *c = m.add_tab(m.root(), "c", "http://c/");

		// A folder and a child inside it: the child is covered by the folder,
		// so it is not a root. Keeping it would double-count and, worse, a
		// later delete would touch memory the folder's removal already freed.
		const QList<node *> roots = tab_tree_model::top_level_only({folder, a, c});
		check(roots.size() == 2 && roots.contains(folder) && roots.contains(c)
		         && !roots.contains(a),
		      "a node inside a selected folder is dropped from the roots");

		// Remove two non-overlapping roots in one call (the folder takes its
		// two tabs with it); the covered child is never dereferenced.
		const int removed = m.remove_nodes({folder, c}, /*remember=*/true);
		check(removed == 2, "both roots removed in one call");
		check(m.root()->children.isEmpty(), "and the tree is empty");
		check(m.has_closed(), "each removed root is left reopenable");
	}

	section("an internal removal is not reopenable, and a subtree comes back whole");
	{
		tab_tree_model m;
		node *folder = m.add_folder(m.root(), "Work");
		m.add_tab(folder, "one", "http://1/");
		m.add_tab(folder, "two", "http://2/");

		m.remove_node(folder->children.first());   // remember defaults to false
		check(!m.has_closed(),
		      "an internal delete (remember=false) leaves nothing to reopen");

		m.remove_node(folder, /*remember=*/true);  // the folder and its one child
		check(m.has_closed(), "a user delete of a folder is reopenable");
		node *back = m.reopen_closed();
		check(back && back->is_folder() && back->title == "Work",
		      "the folder returns");
		check(back && back->children.size() == 1,
		      "with the tab that was still inside it");
	}

	section("sibling order stays unique, whatever emptied the list");
	{
		// `order` is the key tree-order sorting compares on, and the proxy is
		// in tree order by default -- so it decides what the user sees. New
		// nodes take `parent->children.size()` as their order, which is only
		// one past the highest while nothing has *left* the list. Removing a
		// row leaves a gap in the numbering but not in the count, so the next
		// node added collides with a sibling that is still there.
		//
		// Two rows comparing equal is not a wrong order, it is *no* order: the
		// proxy is free to place them either way and free to change its mind on
		// any dataChanged. A title arriving from a page therefore reorders rows
		// nobody touched, which is the shape of "the tree sometimes rearranges
		// itself" rather than anything a single reproduction pins down.
		tab_tree_model m;
		node *folder = m.add_folder(m.root(), "Reading");
		node *a = m.add_tab(folder, "Alpha", "http://a/");
		node *b = m.add_tab(folder, "Beta", "http://b/");
		node *c = m.add_tab(folder, "Gamma", "http://c/");
		check(a->order == 0 && b->order == 1 && c->order == 2,
		      "three tabs are numbered 0, 1, 2");

		m.remove_node(b);
		node *d = m.add_tab(folder, "Delta", "http://d/");

		QStringList seen;
		for (node *k : folder->children)
			seen << QString("%1=%2").arg(k->title).arg(k->order);
		QSet<int> distinct;
		for (node *k : folder->children)
			distinct << k->order;
		check(distinct.size() == folder->children.size(),
		      QString("after a delete and an add, no two siblings share an "
		               "order (%1)").arg(seen.join(", ")));

		bool sequential = true;
		for (int i = 0; i < folder->children.size(); ++i)
			if (folder->children.at(i)->order != i)
				sequential = false;
		check(sequential,
		      QString("and the numbering matches the list (%1)")
		          .arg(seen.join(", ")));

		// The same hole reached the other way: moving a row *out* shortens the
		// list without renumbering what is left, so the next add collides just
		// as it does after a delete.
		node *away = m.add_folder(m.root(), "Away");
		QMimeData *md = m.mimeData({ m.index_for_node(a) });
		m.dropMimeData(md, Qt::MoveAction, -1, 0, m.index_for_node(away));
		delete md;
		node *e = m.add_tab(folder, "Epsilon", "http://e/");
		QStringList after;
		QSet<int> after_distinct;
		for (node *k : folder->children) {
			after << QString("%1=%2").arg(k->title).arg(k->order);
			after_distinct << k->order;
		}
		check(after_distinct.size() == folder->children.size(),
		      QString("and after a row is dragged out, still no two share one "
		               "(%1)").arg(after.join(", ")));
		Q_UNUSED(c); Q_UNUSED(d); Q_UNUSED(e);

		// What it looks like from the view, which is the part that matters:
		// the proxy must show the list in the list's own order, and must still
		// show it that way after a page reports a title.
		tree_sort_proxy proxy;
		proxy.setSourceModel(&m);
		proxy.set_sort_mode(tree_sort_proxy::sort_mode::tree_order);
		const QModelIndex pf = proxy.mapFromSource(m.index_for_node(folder));
		const auto shown = [&] {
			QStringList out;
			for (int i = 0; i < proxy.rowCount(pf); ++i)
				out << proxy.data(proxy.index(i, 0, pf),
				                   tab_tree_model::title_role).toString();
			return out;
		};
		QStringList want;
		for (node *k : folder->children)
			want << k->title;
		check(shown() == want,
		      QString("the proxy shows them in list order (%1)")
		          .arg(shown().join(", ")));
		// A title arriving from a page is a dataChanged and nothing more. It
		// must not be able to move a row.
		m.set_page_title(folder->children.last(), "Renamed by the page");
		QStringList want_after;
		for (node *k : folder->children)
			want_after << k->title;
		check(shown() == want_after,
		      QString("and still does after a page reports a title (%1)")
		          .arg(shown().join(", ")));
		holds(m, "sibling order after a delete and an add");
	}

	section("what a page is allowed to call a tab");
	{
		tab_tree_model m;
		node *t = m.add_tab(m.root(), QString(), QString());
		check(t->title == "New tab", "an empty tab starts with a placeholder name");
		// A blank tab really does load `about:blank` -- that is what makes it
		// the current tab rather than a row the address bar ignores -- and the
		// engine reports the address as the title. Correct of the engine, and
		// not a name to put on a row.
		check(!m.set_page_title(t, "about:blank"),
		      "the blank page does not get to rename it");
		check(t->title == "New tab",
		      QString("so it keeps the placeholder (%1)").arg(t->title));
		check(m.set_page_title(t, "Example Domain"),
		      "a real page title is taken");
		check(t->title == "Example Domain",
		      QString("and replaces it (%1)").arg(t->title));
		// Still refused on a tab somebody has named, which is the older rule
		// and must not have been weakened by the one above.
		m.update_node(t, "My bank", "http://x/", {});
		check(!m.set_page_title(t, "Something Else"),
		      "and a tab a person named is left alone");

		// **An address does not replace a name** (2026-11-02): an error page
		// is titled with its host, so a tab warmed while offline lost its
		// saved title to "docs.example.test" and kept it.
		node *saved = m.add_tab(m.root(), "Qt documentation", "https://docs.example.test/qt");
		check(!m.set_page_title(saved, "docs.example.test") &&
		        !m.set_page_title(saved, "docs.example.test/qt") &&
		        !m.set_page_title(saved, "https://docs.example.test/qt"),
		      "a host or an address does not replace a saved title");
		check(saved->title == "Qt documentation",
		      QString("which stays (%1)").arg(saved->title));
		check(m.set_page_title(saved, "Qt 6 Documentation"),
		      "while a real title still does");
		node *bare = m.add_tab(m.root(), "example.test", "https://example.test/");
		check(m.set_page_title(bare, "example.test/") || bare->title == "example.test",
		      "and a row that is only an address already is not held to it");
		holds(m, "what a page may call a tab");
	}

	section("an invalid index is the root, and callers have to mean it");
	{
		// `node_for_index` answers the *root* for an invalid index, because
		// `rowCount(QModelIndex())` has to mean "how many top-level rows". That
		// is correct and load-bearing, and it also means every caller holding a
		// possibly-invalid index gets a non-null node back and cannot tell.
		// Written down as a test because the return is easy to read as "null if
		// there is nothing there", and one caller did read it that way: F2 with
		// no row selected opened the properties editor on the invisible root.
		tab_tree_model m;
		check(m.node_for_index(QModelIndex()) == m.root(),
		      "an invalid index resolves to the root, not to null");
		node *t = m.add_tab(m.root(), "Real", "http://x/");
		check(m.node_for_index(m.index_for_node(t)) == t,
		      "and a valid one resolves to its own node");
		holds(m, "the root is what an invalid index means");
	}

	section("Ctrl-drag copies, which is a different branch of the same drop");
	{
		// **The path Ctrl actually takes.** `supportedDropActions` offers
		// Move|Copy and the view leaves `startDrag` alone, so Qt hands both to
		// the drag and the platform draws the plus badge while Ctrl is held.
		// That badge is a *promise*, and what makes it true is `dropMimeData`
		// branching on CopyAction -- which was covered only indirectly, through
		// a test of `duplicate_node`, the function that branch happens to call.
		// A drop that ignored the action would still have passed it.
		tab_tree_model m;
		check(m.load(path), "a tree loads");
		check(m.supportedDropActions() & Qt::CopyAction,
		      "the model offers a copy action, which is what puts the plus on "
		      "the cursor");
		node *root   = m.root();
		node *folder = root->children.first();
		node *tab    = folder->children.first();
		node *other  = m.add_folder(root, "Elsewhere");

		const QString source_id = tab->id;
		const QString source_url = tab->url;
		const int before = folder->children.size();

		QMimeData *md = m.mimeData({ m.index_for_node(tab) });
		check(m.dropMimeData(md, Qt::CopyAction, -1, 0, m.index_for_node(other)),
		      "a copy drop is accepted");
		check(folder->children.size() == before,
		      "the original stays where it was -- which is the whole difference "
		      "from a move");
		check(m.node_by_id(source_id) == tab, "and is still itself");
		check(!other->children.isEmpty(), "something arrived");
		if (!other->children.isEmpty()) {
			node *copy = other->children.last();
			check(copy->id != source_id,
			      QString("the arrival has an id of its own (%1 vs %2)")
			          .arg(copy->id, source_id));
			check(copy->url == source_url, "carrying the same address");
			// Two nodes sharing an id would each claim the same state blob and
			// the same line of the tree file, which the invariant check below
			// would also catch -- stated here because it is the specific thing
			// a copy must not do.
			check(m.node_by_id(copy->id) == copy,
			      "and both are findable, so the index holds two distinct nodes");
		}
		delete md;
		holds(m, "Ctrl-drag copies");
	}

	section("the move that would eat the tree");
	{
		tab_tree_model m;
		m.load(path);
		node *root = m.root();
		node *outer = m.add_folder(root, "Outer");
		node *inner = m.add_folder(outer, "Inner");
		check(inner->parent == outer, "a folder inside a folder");

		QMimeData *md = m.mimeData({ m.index_for_node(outer) });
		// A ring: the outline writer would recurse forever and everything below
		// the drag would vanish from the file. The reorganizer refuses the same
		// move (sec 9.4); this is that rule one gesture closer to the user.
		check(!m.dropMimeData(md, Qt::MoveAction, -1, 0, m.index_for_node(inner)),
		      "cannot be dropped inside its own child");
		check(outer->parent == root, "and is left where it was");
		check(!m.dropMimeData(md, Qt::MoveAction, -1, 0, m.index_for_node(outer)),
		      "nor onto itself");
		delete md;
		holds(m, "the move that would eat the tree");
	}

	section("copying gives the copy an id of its own");
	{
		tab_tree_model m;
		m.load(path);
		node *root = m.root();
		node *folder = root->children.first();
		node *tab = folder->children.first();
		const QString original = tab->id;

		node *copy = m.duplicate_node(tab);
		check(copy != nullptr, "a tab duplicates");
		check(copy->id != original,
		      QString("with a new id (%1 vs %2)").arg(copy->id, original));
		check(m.node_by_id(original) == tab && m.node_by_id(copy->id) == copy,
		      "and both are findable, so nothing was overwritten in the index");
		check(copy->url == tab->url && copy->title == tab->title,
		      "carrying the same address and title");
		// Two nodes sharing an id would share a state blob, so one tab's scroll
		// position and form contents would be restored into the other.
		check(copy->type != node_type::open_tab &&
		          copy->type != node_type::suspended_tab,
		      "and is not claimed to be open or suspended, since the state blob "
		      "belongs to the id it was written under");
		// **The crossing the imported record has to survive.** Dragging a tab
		// out of the Firefox or Chromium mirror is this function, and the
		// mirror is thrown away whole when it next refreshes -- so a history
		// that does not copy here is one that existed for as long as the
		// dialog was open and was then lost for good.
		//
		// It copies for the same reason `tags` does and the state blob does
		// not: it describes the address, not a live view of it.
		tab->history.entries << history_entry{ "https://old.test/1", "Before" }
		                      << history_entry{ "https://old.test/2", "After" };
		tab->history.index = 1;
		node *kept = m.duplicate_node(tab);
		check(kept && kept->history.entries.size() == 2,
		      QString("a copy keeps the history it was made from (%1)")
		          .arg(kept ? kept->history.entries.size() : -1));
		check(kept && kept->history.index == 1,
		      "and the position in it");
		check(kept && kept->history.entries.at(0).url == "https://old.test/1",
		      "with the entries themselves, not just a count");
		holds(m, "copying gives the copy an id of its ow");
	}

	section("what the properties editor is allowed to change");
	{
		tab_tree_model m;
		m.load(path);
		node *tab = m.root()->children.first()->children.first();
		const QString id_before = tab->id;
		m.update_node(tab, "Renamed", "https://example.test/x", { "a", "b" });
		check(tab->title == "Renamed", "the title changes");
		check(tab->url == "https://example.test/x", "the address changes");
		check(tab->tags == QStringList({ "a", "b" }), "the tags change");
		check(tab->id == id_before,
		      "and the id does not -- it keys the saved state, and retyping it "
		      "would orphan a tab's history with no warning");
		check(m.node_by_id(id_before) == tab, "so the index still finds it");
		holds(m, "what the properties editor is allowed ");
	}

	section("deleting takes the subtree, and refuses the root");
	{
		tab_tree_model m;
		m.load(path);
		node *root = m.root();
		node *doomed = m.add_folder(root, "Doomed");
		m.add_folder(doomed, "Child");
		const int before = root->children.size();
		check(!m.remove_node(root), "the root cannot be removed");
		check(m.remove_node(doomed), "a folder can");
		check(root->children.size() == before - 1, "and is gone from its parent");
		check(m.node_by_id("Child") == nullptr,
		      "with what was inside it, rather than leaving orphans in the index");
		holds(m, "deleting takes the subtree, and refuse");
	}

	section("a mirror is shown and never written");
	{
		// The invariant the whole design rests on. A mirror is another browser's
		// session; saving it would resurrect a stale copy of somebody else's
		// tabs on the next launch, indistinguishable from tabs the user had
		// filed themselves -- and they would keep coming back, because nothing
		// would ever delete them.
		tab_tree_model m;
		check(m.load(path), "a tree loads");
		const int real_top = m.root()->children.size();

		QList<node *> tabs;
		for (int i = 0; i < 3; ++i) {
			node *n = new node;
			n->id    = QString("fx-%1").arg(i);
			n->type  = node_type::unopened_tab;
			n->title = QString("Elsewhere %1").arg(i);
			n->url   = QString("https://elsewhere.test/%1").arg(i);
			tabs << n;
		}
		node *mirror = m.replace_mirror("firefox", "Firefox (3 tabs)", tabs);
		// The header's other named case: "a mirror refresh replacing a folder
		// while a view inside it is live".
		holds(m, "after a mirror is first built");
		check(mirror != nullptr, "a mirror folder appears");
		check(m.root()->children.size() == real_top + 1, "beside the real tree");
		check(m.root()->children.first() == mirror,
		      "at the top, where a thing that is not yours is easiest to spot");
		check(!mirror->mirror.isEmpty() &&
		          mirror->children.first()->mirror == "firefox",
		      "and everything under it is marked as belonging to the source");

		const QString saved = dir + "/with-mirror.txt";
		check(m.save(saved), "the tree saves");
		tab_tree_model reloaded;
		check(reloaded.load(saved), "and loads again");
		bool found_mirror = false;
		for (node *c : reloaded.root()->children)
			if (c->title.startsWith("Firefox"))
				found_mirror = true;
		check(!found_mirror,
		      "with no trace of the mirror in it -- the file is this tree, not "
		      "a copy of another browser's");
		check(reloaded.root()->children.size() == real_top,
		      "and the real tree is intact around where it was");

		// Re-reading replaces rather than accumulating: a merge would leave
		// tabs the user closed in the other browser sitting here for ever.
		QList<node *> again;
		node *one = new node;
		one->id = "fx-0"; one->type = node_type::unopened_tab;
		one->title = "Only one now"; one->url = "https://elsewhere.test/0";
		again << one;
		m.replace_mirror("firefox", "Firefox (1 tab)", again);
		holds(m, "after a mirror is replaced with a shorter one");
		check(m.root()->children.size() == real_top + 1,
		      "a second import does not add a second folder");
		check(m.root()->children.first()->children.size() == 1,
		      "and holds what the source has now, not the union of both reads");
		// **And "keep this one" has to actually keep it.** The mirror exists so
		// a row can be dragged out of it into the tree. `deep_copy` drops the
		// mirror mark, so a Ctrl-drag was always safe -- but a plain drag is a
		// *move*, and a moved node kept the mark, landed in the user's folder
		// looking filed, and was then skipped by the writer for being
		// somebody else's. The tab was gone at the next launch and nothing
		// had reported anything.
		node *fresh_mirror = m.root()->children.first();
		node *keeper = fresh_mirror->children.first();
		node *mine = nullptr;
		for (node *c : m.root()->children)
			if (c->mirror.isEmpty() && c->is_folder()) { mine = c; break; }
		// **Eight assertions hang on this and nothing said so.** `mine` comes
		// from a loop, and a loop that finds nothing leaves it null -- at which
		// point the block below is skipped whole and the section reports
		// nothing at all, not even a green line to be suspicious of. `keeper`
		// is already safe: the assertion above pins the mirror to exactly one
		// child, so `first()` has something to return.
		//
		// The same file does this correctly ten lines further down, with
		// `check(loose != nullptr, ...)` before the block that needs it.
		check(mine != nullptr,
		      "there is a folder of the user's own to drag the mirrored tab into");
		if (mine && keeper) {
			keeper->history.entries
			  << history_entry{ "https://elsewhere.test/old", "Where it had been" };
			keeper->history.index = 0;
			QMimeData *md = m.mimeData({ m.index_for_node(keeper) });
			const bool moved = m.dropMimeData(md, Qt::MoveAction, -1, 0,
			                                   m.index_for_node(mine));
			delete md;
			check(moved, "a mirrored tab can be dragged into the tree");
			check(keeper->parent == mine, "and lands where it was dropped");
			const QString mirror_id = "fx-0";
			check(keeper->mirror.isEmpty(),
			      "and stops being the other browser's, which is what keeping "
			      "it means");
			// **Its id was the mirror's too.** `replace_mirror` mints `fx-0`
			// again on the next refresh, so a kept row holding that name would
			// collide with a mirrored tab in the id index -- and the two would
			// share a state blob and a history file.
			check(keeper->id != mirror_id,
			      QString("and is re-minted out of the mirror's namespace (%1)")
			          .arg(keeper->id));
			check(m.node_by_id(keeper->id) == keeper,
			      "findable under the name it now has");
			check(m.node_by_id(mirror_id) == nullptr,
			      "and not under the one it left behind");
			check(keeper->history.entries.size() == 1,
			      "bringing what it had been with it");

			const QString kept_path = dir + "/kept.txt";
			check(m.save(kept_path), "the tree saves");
			tab_tree_model back;
			check(back.load(kept_path), "and loads again");
			bool present = false;
			for (node *c : back.root()->children)
				for (node *k : c->children)
					if (k->url == keeper->url)
						present = true;
			check(present,
			      "with the kept tab in it -- the whole point of dragging it "
			      "out of the mirror");
		}
		holds(m, "a mirror is shown and never written");
	}

	section("dropping while the tree is filtered");
	{
		// The hazard: a drop between two rows is a *position*, the view hands
		// that position through the proxy, and while a search is active proxy
		// row N is not source row N. If nothing maps it, a drop lands somewhere
		// other than where it was aimed -- and silently, since the row it
		// displaces looks plausible.
		tab_tree_model m;
		check(m.load(path), "a tree loads");
		tree_sort_proxy proxy;
		proxy.setSourceModel(&m);
		proxy.set_sort_mode(tree_sort_proxy::sort_mode::tree_order);

		node *work = m.root()->children.first();
		check(work->children.size() >= 2, "a folder with several tabs");
		// Titles in the fixture: "Zebra notes", "Apple docs", ...
		QStringList before;
		for (node *c : work->children)
			before << c->title;

		// Hide everything but one of them.
		proxy.set_search_text("Apple");
		const QModelIndex pf = proxy.mapFromSource(m.index_for_node(work));
		check(pf.isValid(), "the folder is still visible while filtered");
		check(proxy.rowCount(pf) == 1,
		      QString("and shows only what matched (%1 of %2)")
		          .arg(proxy.rowCount(pf)).arg(before.size()));

		// Take a tab from elsewhere and drop it at proxy row 0 of that folder --
		// which, filtered, is a different source row from 0.
		node *loose = nullptr;
		for (node *c : m.root()->children)
			if (!c->is_folder()) loose = c;
		check(loose != nullptr, "there is a tab outside that folder to move");
		if (loose) {
			const QString moved = loose->id;
			QMimeData *md = m.mimeData({ m.index_for_node(loose) });
			// Through the *proxy*, which is what the view talks to.
			const bool dropped = proxy.dropMimeData(md, Qt::MoveAction, 0, 0, pf);
			check(dropped, "the drop is accepted through the proxy");
			delete md;

			node *landed = m.node_by_id(moved);
			check(landed && landed->parent == work,
			      "and it lands in the folder that was aimed at");
			if (landed && landed->parent == work) {
				const int at = work->children.indexOf(landed);
				// Proxy row 0 is the *matching* row -- "Apple docs" -- which sits
				// at source index 1. Landing at source 0 would mean the position
				// was passed through unmapped.
				const int apple = [&] {
					for (int i = 0; i < work->children.size(); ++i)
						if (work->children.at(i)->title.startsWith("Apple"))
							return i;
					return -1;
				}();
				check(at >= 0 && apple >= 0,
				      QString("both are placed (dropped at %1, Apple at %2)")
				          .arg(at).arg(apple));
				// The claim: it went next to what the user could actually see,
				// not to the raw row number the view happened to use.
				check(qAbs(at - apple) <= 1,
				      QString("beside the row it was dropped on, not at the "
				               "unmapped index (at %1, Apple at %2)")
				          .arg(at).arg(apple));
			}
		}
		proxy.set_search_text("");
		holds(m, "dropping while the tree is filtered");
	}

	section("who decides whether a between-rows drop means anything");
	{
		// This used to be a bool on the model that the shell set from the sort
		// combo -- two calls that had to be kept in step, so any other route to
		// changing the sort left the model believing a stale answer. The proxy
		// already encodes it in its sort role, so the question is asked rather
		// than mirrored and there is nothing to keep in sync.
		tab_tree_model m;
		m.load(path);
		tree_sort_proxy proxy;
		proxy.setSourceModel(&m);

		proxy.set_sort_mode(tree_sort_proxy::sort_mode::tree_order);
		check(proxy.in_tree_order(), "tree order says so");
		proxy.set_sort_mode(tree_sort_proxy::sort_mode::title_asc);
		check(!proxy.in_tree_order(), "sorting by title says otherwise");
		proxy.set_sort_mode(tree_sort_proxy::sort_mode::newest_created);
		check(!proxy.in_tree_order(), "and so does sorting by date");
		proxy.set_sort_mode(tree_sort_proxy::sort_mode::tree_order);
		check(proxy.in_tree_order(), "and it comes back");

		// The property the old arrangement could not have: nobody had to be
		// told. The answer follows the sort with no second call anywhere.
		proxy.set_sort_mode(tree_sort_proxy::sort_mode::recently_seen);
		check(!proxy.in_tree_order(),
		      "a sort changed by any route at all is reflected immediately, "
		      "because nothing is storing a copy of it");
		holds(m, "who decides whether a between-rows dro");
	}

	section("making a tab, which nothing could do");
	{
		// Until this existed a tab could arrive only from the tree file, a
		// duplicate, a browser mirror or the AI reorganizer. A browser that
		// cannot open a new tab is a gap worth a check of its own.
		tab_tree_model m;
		m.load(path);
		node *folder = m.root()->children.first();
		const int before = folder->children.size();

		node *t = m.add_tab(folder, QString(), QString());
		check(t != nullptr, "a tab can be made");
		check(t && t->parent == folder && folder->children.size() == before + 1,
		      "inside the folder it was asked for");
		check(t && !t->is_folder() && t->type == node_type::unopened_tab,
		      "as an unopened tab");
		check(t && !t->title.isEmpty(),
		      QString("with a label rather than a blank row (%1)").arg(t->title));
		check(t && m.node_by_id(t->id) == t, "and an id the index knows");

		// **Reversed, deliberately.** Asked for on a tab it now goes *inside*
		// it, because a tab can hold sub-tabs (sec 5.5). This used to land the new
		// node beside its target, on the grounds that "in here" named nothing
		// for a leaf -- and that redirect would now put a sub-tab somewhere
		// other than under the tab it came from, which is the one relationship
		// the feature exists to record.
		node *child = m.add_tab(t, QString(), "https://x.test/");
		check(child && child->parent == t,
		      "a tab asked for on a tab lands inside it, as a sub-tab");
		check(child && child->url == "https://x.test/", "keeping its address");

		// Ids do not collide with anything, including a second new tab.
		check(t && child && t->id != child->id, "two new tabs differ");
		QSet<QString> ids;
		std::function<void(node *)> walk = [&](node *n) {
			for (node *c : n->children) { ids.insert(c->id); walk(c); }
		};
		walk(m.root());
		int count = 0;
		std::function<void(node *)> tally = [&](node *n) {
			for (node *c : n->children) { ++count; tally(c); }
		};
		tally(m.root());
		check(ids.size() == count,
		      QString("and every id in the tree is still unique (%1 of %2)")
		          .arg(ids.size()).arg(count));

		// It survives a save, unlike a mirror.
		const QString saved = dir + "/with-new-tab.txt";
		check(m.save(saved), "the tree saves");
		tab_tree_model again;
		again.load(saved);
		check(again.node_by_id(t->id) != nullptr,
		      "and the new tab is in it -- this one is the user's, so it keeps");
		holds(m, "making a tab, which nothing could do");
	}

	section("a tab's name follows the page, unless somebody chose it");
	{
		// Two different things wearing one field. A title that arrived from the
		// page should follow the page; a title a person typed should not be
		// quietly replaced the next time that tab loads something. Before this,
		// the seam carried no title at all -- a tab wore whatever the file said
		// for ever.
		tab_tree_model m;
		m.load(path);
		node *t = m.root()->children.first()->children.first();

		check(m.set_page_title(t, "First page"), "a page title is taken");
		check(t->title == "First page", "and shows");
		check(m.set_page_title(t, "Second page"), "and is replaced on the next page");
		check(t->title == "Second page", "by the newer one");
		check(!m.set_page_title(t, "Second page"),
		      "while the same title again changes nothing, so nothing is saved");
		check(!t->renamed, "and none of that counts as being named");

		// Now a person names it.
		m.update_node(t, "My bank", t->url, t->tags);
		check(t->renamed, "typing a name marks it as chosen");
		check(!m.set_page_title(t, "Bank plc — log in"),
		      "and the page can no longer rename it");
		check(t->title == "My bank", "so the chosen name stays");

		// Opening the editor and pressing OK without touching the name must not
		// pin a title nobody chose.
		tab_tree_model m2;
		m2.load(path);
		node *u = m2.root()->children.first()->children.first();
		m2.set_page_title(u, "From the page");
		m2.update_node(u, u->title, u->url, u->tags);
		check(!u->renamed,
		      "pressing OK without changing the name does not pin it");
		check(m2.set_page_title(u, "Still following"),
		      "so it goes on following the page");

		// Clearing the name hands it back.
		m.update_node(t, QString(), t->url, t->tags);
		check(!t->renamed, "clearing the name un-chooses it");
		check(!t->title.isEmpty(),
		      QString("leaving a label rather than a blank row (%1)").arg(t->title));
		check(m.set_page_title(t, "Bank plc — log in"),
		      "and the page may name it again");
		check(t->title == "Bank plc — log in", "which it does");
		holds(m, "a tab's name follows the page, unless ");
	}

	section("being named survives a save, or it was not worth recording");
	{
		tab_tree_model m;
		m.load(path);
		node *a = m.root()->children.first()->children.first();
		node *b = m.root()->children.first()->children.last();
		m.update_node(a, "Chosen name", a->url, a->tags);
		m.set_page_title(b, "Page name");
		const QString saved = dir + "/named.txt";
		check(m.save(saved), "the tree saves");

		tab_tree_model r;
		check(r.load(saved), "and loads");
		node *ra = r.node_by_id(a->id);
		node *rb = r.node_by_id(b->id);
		check(ra && ra->renamed, "the chosen name is still chosen");
		check(rb && !rb->renamed, "and the page's name is still the page's");
		check(ra && ra->title == "Chosen name", "with the names intact");
		// The flag is only written when true, so an ordinary tree does not grow
		// a column of `named=0`.
		QFile f(saved);
		f.open(QIODevice::ReadOnly);
		const QString text = QString::fromUtf8(f.readAll());
		f.close();
		check(text.count("named=1") == 1 && !text.contains("named=0"),
		      "and only the chosen one carries a marker in the file");

		// A file written before this existed says nothing, and that must read
		// as "not chosen" rather than as a parse failure.
		const QString old = dir + "/old-format.txt";
		QFile o(old);
		o.open(QIODevice::WriteOnly | QIODevice::Truncate);
		o.write("- [z1] unopened | Old tab | https://old.test/ | "
		         "created=2026-01-01T00:00:00 | seen=2026-01-02T00:00:00\n");
		o.close();
		tab_tree_model legacy;
		check(legacy.load(old), "a tree from before the flag loads");
		node *z = legacy.node_by_id("z1");
		check(z && !z->renamed, "as not chosen");
		check(z && z->title == "Old tab" && z->url == "https://old.test/",
		      "with its title and address where they were");
		check(z && z->last_seen.isValid(),
		      "and its dates still parsed, which a new trailing key could have "
		      "broken by stopping the reader early");
		holds(m, "being named survives a save, or it was");
	}

	section("a locked node keeps its place, and a tab can hold sub-tabs");
	{
		tab_tree_model m;
		m.load(path);
		node *folder = m.root()->children.first();
		node *tab    = folder->children.first();

		// The half this feature exists for: a tab is a legal parent. The model
		// used to redirect this to the nearest folder, which would have put a
		// sub-tab beside its parent instead of under it.
		node *sub = m.add_tab(tab, "Sub", "https://sub.test/");
		check(sub && sub->parent == tab,
		      "a tab can be given a child, which is what a sub-tab is");
		check(tab->children.contains(sub), "and holds it");

		check(m.set_locked(tab, true), "a node can be locked");
		check(tab->locked, "and says so");
		check(!m.set_locked(tab, true), "locking a locked node changes nothing");

		const QModelIndex ti = m.index_for_node(tab);
		check(!(m.flags(ti) & Qt::ItemIsDragEnabled),
		      "a locked node will not lift: the drag is refused at the flags, so "
		      "nobody carries it across the tree to find out at the drop");
		check(m.flags(ti) & Qt::ItemIsDropEnabled,
		      "but still accepts children -- being pinned is not being closed");

		// And the refusal is not only in the flags. A view is not the only
		// thing that can call dropMimeData, so the move branch refuses too.
		node *elsewhere = m.add_folder(m.root(), "Elsewhere");
		QMimeData *md = m.mimeData({ ti });
		const int was = folder->children.size();
		m.dropMimeData(md, Qt::MoveAction, -1, 0, m.index_for_node(elsewhere));
		check(folder->children.size() == was && tab->parent == folder,
		      "and a move asked for directly is refused as well");
		delete md;

		// A copy is a new row rather than a move, so it is allowed -- and it
		// arrives unlocked, or the gesture hands back something that has to be
		// unpinned before it will go anywhere.
		QMimeData *cd = m.mimeData({ ti });
		check(m.dropMimeData(cd, Qt::CopyAction, -1, 0, m.index_for_node(elsewhere)),
		      "a Ctrl-drag copy of a locked node is still allowed");
		check(!elsewhere->children.isEmpty() && !elsewhere->children.last()->locked,
		      "and the copy is not locked");
		delete cd;

		// The reorganizer proposes from a serialized tree, so the lock has to
		// be enforced where the move is applied rather than trusted to survive
		// the round trip.
		QList<tree_change> moves;
		tree_change mv;
		mv.kind          = change_kind::reparented;
		mv.node_id       = tab->id;
		mv.new_parent_id = elsewhere->id;
		mv.new_order     = 0;
		mv.accepted      = true;
		moves << mv;
		m.apply_reorganization(moves);
		check(tab->parent == folder,
		      "and the AI reorganizer cannot move it either");
		// `tree_invariants.h` names "an AI reorganisation" as one of the
		// operations it exists for, and no suite checked the tree after one:
		// `test_diff` does not use the checker at all, and this was the only
		// call to `apply_reorganization` anywhere in `test_model`.
		holds(m, "after an AI reorganisation");

		// **Where the pin is kept, which nothing asserted and which is load
		// bearing.** `set_locked` writes `pin_url` into `n->url`, because the
		// pin has to survive a suspend, a restart and a reopen from the
		// outline -- all of which throw away the live view that knew which
		// page was showing.
		//
		// That makes `url` a field with two meanings: where the tab was
		// created, and, once locked, the address it is pinned to. Nothing
		// updates it from navigation, which is why the two can coexist.
		//
		// Measured 2026-09-01 with a page that redirects itself: the tree
		// records `open | SECOND | .../first.html`, a title from the second
		// page against a url from the first. The obvious repair -- make the
		// url follow the page, as the title already does -- would overwrite a
		// locked tab's pin on its next navigation and break the lock
		// silently. This is here so that repair fails loudly instead.
		node *pinned = m.add_tab(folder, "Pinned", "https://created-at.test/");
		check(m.set_locked(pinned, true, "https://pinned-to.test/"),
		      "a lock can name the address it pins to");
		check(pinned->url == "https://pinned-to.test/",
		      QString("and the pin is kept on the node, in url (%1)")
		          .arg(pinned->url));
		check(m.set_locked(pinned, false) && !pinned->locked,
		      "unlocking releases it");
		check(pinned->url == "https://pinned-to.test/",
		      "and leaves the address alone, having nothing better to put back");

		const QString saved = dir + "/locked.txt";
		check(m.save(saved), "the tree saves");
		tab_tree_model r;
		check(r.load(saved), "and loads");
		node *rt = r.node_by_id(tab->id);
		check(rt && rt->locked, "the lock survives the round trip");
		node *rs = r.node_by_id(sub->id);
		check(rs && rs->parent && rs->parent->id == tab->id,
		      "and so does the sub-tab's parent, which is the relationship");

		QFile f(saved);
		f.open(QIODevice::ReadOnly);
		const QString text = QString::fromUtf8(f.readAll());
		f.close();
		// A file that would not open reads as empty, and an empty string
		// contains no "locked=0" either. Say the outline is there first.
		check(!text.isEmpty(),
		      QString("the saved outline is there to search (%1 bytes)")
		          .arg(text.size()));
		check(!text.contains("locked=0"),
		      "with no marker on the nodes that are not locked");

		check(m.set_locked(tab, false), "and it can be unlocked again");
		check(m.flags(m.index_for_node(tab)) & Qt::ItemIsDragEnabled,
		      "which lets it move again");
		holds(m, "a locked node keeps its place, and a t");
	}

	section("reopening a subtree must not mint one id twice");
	{
		// **`remint_if_taken` walks a reopened subtree re-minting any id a
		// live node already holds, and `unused_id` only ever consults
		// `m_id_index`** -- which does not contain the ids minted earlier in
		// the same walk, because the subtree is not inserted or reindexed
		// until afterwards. So two nodes needing a new id both get the first
		// free one.
		//
		// The model's own comment says what that costs: "two nodes sharing an
		// id would share a `state/<id>.blob`, so one tab's scroll position
		// and form contents would be restored into the other". The shell also
		// keys live views, zoom and the recently-used list by id.
		//
		// `clear_mirror` does the same job three hundred lines away and
		// inserts each minted id into the index before recursing, which is
		// what makes the omission here a defect rather than a choice.
		tab_tree_model m;
		node *folder = m.add_folder(nullptr, "closed later");
		node *a = m.add_tab(folder, "a", "https://a.example/");
		node *b = m.add_tab(folder, "b", "https://b.example/");
		const QString id_a = a->id, id_b = b->id;
		check(id_a != id_b, QString("two tabs start with distinct ids (%1, %2)")
		                        .arg(id_a, id_b));

		check(m.remove_node(folder, true), "the folder closes, remembered");

		// New tabs take the ids the closed ones gave up -- `unused_id` hands
		// back the first free name, so this is the ordinary consequence of
		// closing and opening, not a contrivance.
		node *c = m.add_tab(nullptr, "c", "https://c.example/");
		node *d = m.add_tab(nullptr, "d", "https://d.example/");
		check(c->id == id_a && d->id == id_b,
		      QString("and new tabs reuse them (%1, %2)").arg(c->id, d->id));

		node *back = m.reopen_closed();
		check(back != nullptr, "the folder comes back");
		// **`tree_invariants` already names this**: "ids are unique, and
		// non-empty" is its first rule, `holds()` is called thirty-odd times
		// in this file, and three other sections reopen a closed subtree. What
		// no test did was put the two together -- reopen after something else
		// had taken the ids -- so the invariant was right and never reached
		// the state that violates it. Leading with it here is what makes a
		// future mutation inherit the check.
		holds(m, "reopening a subtree must not mint one id twice");
		if (back) {
			QStringList ids;
			std::function<void(node *)> walk = [&](node *n) {
				if (!n->id.isEmpty())
					ids << n->id;
				for (node *k : n->children)
					walk(k);
			};
			// The root is deliberately absent from `m_id_index` --
			// `index_subtree` indexes children only -- so it is not a node
			// `node_by_id` is meant to answer for. Walking from it counted
			// `"root"` as a failure, which is the test being wrong rather
			// than the model.
			for (node *k : m.root()->children)
				walk(k);
			QStringList dupes;
			for (const QString &i : ids)
				if (ids.count(i) > 1 && !dupes.contains(i))
					dupes << i;
			check(dupes.isEmpty(),
			      QString("and no id in the tree is held twice (%1 ids, "
			               "repeated: %2)")
			          .arg(ids.size())
			          .arg(dupes.isEmpty() ? "none" : dupes.join(", ")));

			// The consequence, said in the terms the shell cares about: every
			// id has to resolve to the node that holds it. A duplicate makes
			// `node_by_id` answer with whichever won the hash.
			int wrong = 0;
			std::function<void(node *)> check_lookup = [&](node *n) {
				if (!n->id.isEmpty() && m.node_by_id(n->id) != n)
					++wrong;
				for (node *k : n->children)
					check_lookup(k);
			};
			for (node *k : m.root()->children)
				check_lookup(k);
			check(wrong == 0,
			      QString("and node_by_id answers with the node that holds it "
			               "(%1 that do not)").arg(wrong));
		}
	}

	section("and a minted id must not land on one the subtree kept");
	{
		// **The collision the other way round.** Reserving only the ids this
		// walk replaces is not enough: a node whose own id is still free
		// keeps it, and a sibling minted earlier can be handed that same
		// name straight out of the live index, which does not hold the
		// subtree either.
		//
		// Built to put `unused_id`'s next answer on a kept sibling: the
		// folder holds `t-2`, which a new tab takes while it is closed, and
		// `t-7`, which nothing takes -- so re-minting `t-2` asks for the
		// first free name and that is `t-7`.
		tab_tree_model m;
		node *f = m.add_folder(nullptr, "two of them");
		node *a = m.add_tab(f, "a", "https://a.example/");
		for (int i = 0; i < 4; ++i)
			m.add_tab(nullptr, QString("filler %1").arg(i),
			           QString("https://%1.example/").arg(i));
		node *g = m.add_tab(f, "g", "https://g.example/");
		check(a->id == "t-2" && g->id == "t-7",
		      QString("the folder holds the first and the last id (%1, %2)")
		          .arg(a->id, g->id));

		check(m.remove_node(f, true), "it closes, remembered");
		node *fresh = m.add_tab(nullptr, "fresh", "https://fresh.example/");
		check(fresh->id == "t-2",
		      QString("a new tab takes the first of them back (%1)")
		          .arg(fresh->id));

		check(m.reopen_closed() != nullptr, "the folder comes back");
		holds(m, "a minted id must not land on one the subtree kept");
		QStringList ids;
		std::function<void(node *)> walk = [&](node *n) {
			if (!n->id.isEmpty())
				ids << n->id;
			for (node *k : n->children)
				walk(k);
		};
		for (node *k : m.root()->children)
			walk(k);
		QStringList dupes;
		for (const QString &i : ids)
			if (ids.count(i) > 1 && !dupes.contains(i))
				dupes << i;
		check(dupes.isEmpty(),
		      QString("and the re-minted id did not land on the kept one "
		               "(%1 ids, repeated: %2)")
		          .arg(ids.size())
		          .arg(dupes.isEmpty() ? "none" : dupes.join(", ")));
	}

	section("a duplicated folder's children keep their order");
	{
		// The same loss by the gesture most likely to meet it. `deep_copy`
		// did not carry `order`, and `duplicate_node` renumbers only the list
		// it inserts the copy into -- never the copy's own interior -- so a
		// duplicated folder's children all recorded 0 while sitting at 0, 1,
		// 2. The invariant is what says that matters: tree-order sorting
		// compares on `order`, and a tie has no defined result.
		tab_tree_model m;
		node *f = m.add_folder(nullptr, "three in here");
		for (int i = 0; i < 3; ++i)
			m.add_tab(f, QString("kid %1").arg(i),
			           QString("https://k%1.example/").arg(i));
		holds(m, "a folder with three children");

		node *copy = m.duplicate_node(f);
		check(copy != nullptr && copy->children.size() == 3,
		      QString("the folder duplicates with its children (%1)")
		          .arg(copy ? copy->children.size() : -1));
		holds(m, "a duplicated folder's children keep their order");
		if (copy && copy->children.size() == 3) {
			QStringList got;
			for (node *k : copy->children)
				got << QString::number(k->order);
			check(got == QStringList({ "0", "1", "2" }),
			      QString("and record 0, 1, 2 rather than three zeroes (%1)")
			          .arg(got.join(", ")));
		}
	}

	section("a reorganisation that is actually applied");
	{
		// **No test applied a successful plan.** `test_diff` covers the diff
		// and does not use the invariant checker at all, and `test_model`'s
		// one call to `apply_reorganization` proposes moving a *locked* node,
		// which is refused -- so the path that restructures somebody's whole
		// tree from an AI proposal had nothing asserting what it leaves
		// behind. `tree_invariants.h` names this operation as a reason it
		// exists.
		tab_tree_model m;
		node *a = m.add_tab(nullptr, "a", "https://a.example/");
		node *b = m.add_tab(nullptr, "b", "https://b.example/");
		node *c = m.add_tab(nullptr, "c", "https://c.example/");
		holds(m, "three tabs at the root");

		QList<tree_change> plan;
		tree_change mk;
		mk.kind          = change_kind::folder_new;
		mk.node_id       = "f-new";
		mk.new_title     = "Reading";
		mk.new_parent_id = "root";
		mk.new_order     = 0;
		plan << mk;
		tree_change first;
		first.kind          = change_kind::reparented;
		first.node_id       = a->id;
		first.new_parent_id = "f-new";
		first.new_order     = 0;
		plan << first;
		tree_change second;
		second.kind          = change_kind::reparented;
		second.node_id       = c->id;
		second.new_parent_id = "f-new";
		second.new_order     = 1;
		plan << second;

		const int applied = m.apply_reorganization(plan);
		check(applied == 3,
		      QString("the folder and both moves land (%1 of 3)").arg(applied));
		holds(m, "after a reorganisation that moved two tabs into a folder");

		node *folder = m.node_by_id("f-new");
		check(folder && folder->children.size() == 2,
		      QString("the invented folder holds the two named tabs (%1)")
		          .arg(folder ? folder->children.size() : -1));
		check(a->parent == folder && c->parent == folder,
		      "which are the two the plan named");
		check(b->parent == m.root(),
		      "and the one it did not name stays where it was");
		// The order the plan asked for, which is the half `apply`'s own
		// comment says it got wrong once before for an invented folder.
		if (folder && folder->children.size() == 2)
			check(folder->children.at(0) == a && folder->children.at(1) == c,
			      "in the order the plan proposed");
	}

	section("an imported history does not survive the tree file");
	{
		// **Measured, and it is a limit rather than a behaviour anybody
		// chose.** `project.md` says the mirror crossing is "the one moment
		// it can be kept", because a mirror is replaced wholesale on every
		// refresh -- and `deep_copy` does keep it. What nothing said is that
		// the tree file does not carry it, so the history survives the drag
		// and is gone at the next save and load, which is every restart.
		//
		// Confirmed by comparing `node`'s fields against `tree_outline.cpp`:
		// eleven of the twelve are mentioned there and `history` is not
		// mentioned at all. `state/<id>.history` is a different thing -- the
		// serialised WebEngine history of a live view -- so there is nowhere
		// else it is being written either.
		//
		// **This check pins the loss, it does not bless it.** Closing it is a
		// change to the on-disk format, which is the source of truth for
		// structure, human-editable, and read by other sessions -- so it is
		// the copyright holder's call and not a thing to do while reading.
		// Pinned so that whoever makes that decision flips a check that
		// states the old behaviour in words, rather than discovering this
		// measurement again from scratch.
		tab_tree_model m;
		node *t = m.add_tab(nullptr, "carried", "https://p.test/3");
		t->history.entries << history_entry{ "https://p.test/1", "First" }
		                    << history_entry{ "https://p.test/2", "Second" }
		                    << history_entry{ "https://p.test/3", "Third" };
		t->history.index = 2;
		check(t->history.back_count() == 2,
		      "a tab carries three entries and stands on the last");

		const QString path = dir + "/history-roundtrip.txt";
		check(m.save(path), "the tree saves");
		tab_tree_model m2;
		check(m2.load(path), "and loads again");
		node *back = m2.node_by_id(t->id);
		check(back != nullptr, "with the tab still in it");
		if (back) {
			check(back->title == "carried" && back->url == "https://p.test/3",
			      "keeping its title and address");
			// The limit itself. If this starts failing because the format
			// learned to carry a history, that is the fix landing and this
			// section is what should say so.
			check(back->history.entries.isEmpty() && back->history.index == -1,
			      QString("but not its imported history, which the file does "
			               "not carry (%1 entries, index %2)")
			          .arg(back->history.entries.size())
			          .arg(back->history.index));
		}
	}

	section("a reopened tab does not follow a parent id minted for somebody else");
	{
		// **A closed entry records the id of the folder its tab was in, and an
		// id is only that node's while that node exists.** `unused_id` hands
		// out the first free name, so deleting a folder frees its id for the
		// next folder created -- and the entry still naming it then reopened
		// its tab inside a folder it had never been in.
		//
		// Every step is an ordinary gesture: close a tab, delete the folder it
		// was in, make a different folder, press Reopen. Measured before the
		// fix, the tab arrived in "somewhere else entirely".
		//
		// Third instance today of one root cause -- something keyed by an id
		// whose uniqueness does not span the lifetime of the reference. The
		// other two were two nodes in one tree (`remint_if_taken`) and two
		// trees in one window (the view map).
		tab_tree_model m;
		node *home = m.add_folder(nullptr, "original home");
		node *t = m.add_tab(home, "filed here", "https://t.example/");
		const QString home_id = home->id;
		check(home_id == "f-2" && t->id == "t-2",
		      QString("a folder and a tab in it (%1, %2)").arg(home_id, t->id));

		check(m.remove_node(t, true), "the tab is closed, remembered");
		check(m.remove_node(home, false), "and then its folder is deleted");

		node *elsewhere = m.add_folder(nullptr, "somewhere else entirely");
		check(elsewhere->id == home_id,
		      QString("so the next folder is handed that id (%1)")
		          .arg(elsewhere->id));

		node *back = m.reopen_closed();
		check(back != nullptr, "the tab comes back");
		check(back && back->parent == m.root(),
		      QString("at the root, its own folder being gone -- not inside "
		               "the one that inherited the id (%1)")
		          .arg(back && back->parent ? back->parent->title
		                                     : QStringLiteral("(none)")));
		check(elsewhere->children.isEmpty(),
		      QString("which is to say the unrelated folder stays empty (%1)")
		          .arg(elsewhere->children.size()));
		holds(m, "after reopening a tab whose folder had been deleted");
	}

	section("a title ending in a bar does not eat the address beside it");
	{
		// **The outline is one line per node, fields separated by " | " and read
		// from the right**, which is what keeps "Article Title | Site Name"
		// whole. A title that ENDS with a bar defeats it from the other end: the
		// writer puts " | " after the title, so "sale |" offers the splitter a
		// separator one character early and the url comes back as
		// "| https://..." -- an address that no longer loads, in the file that is
		// the only record of it. Nothing reports it: `unparsed` counts lines that
		// did not become nodes, and this one did.
		//
		// A title is page-supplied, so any site can write one, and the rename
		// dialog puts it a keystroke away.
		struct one { const char *title; const char *url; const char *kept; };
		const QList<one> cases = {
			// Interior and leading bars are untouched -- both round-trip today,
			// and they are the control that the fix strips no more than it must.
			{ "Home | Example Ltd", "https://a.test/x", "Home | Example Ltd" },
			{ "a | b | c",          "https://b.test/y", "a | b | c"          },
			{ "| leading",          "https://c.test/z", "| leading"          },
			// A bar in the url survives: the url is the last field before the
			// metadata and cannot carry a space, so nothing splits inside it.
			{ "plain", "https://d.test/q?a=1|2", "plain" },
			// The two that mattered. "sale|" with no space happens to survive --
			// the splitter needs that space -- but the rule rests on where " | "
			// begins rather than on anything a reader could remember, so both
			// lose the trailing bar and both keep their address.
			{ "sale |", "https://e.test/1", "sale" },
			{ "sale|",  "https://e.test/2", "sale" },
		};
		tab_tree_model m;
		QStringList ids;
		for (const one &c : cases)
			ids << m.add_tab(nullptr, QString::fromUtf8(c.title),
			                  QString::fromUtf8(c.url))->id;
		// A folder has no url field to absorb the stray bar, so the casualty is
		// the next field along: measured, the lock comes back off and the folder
		// is called "archive | | locked=1". The tags survive, sitting past the
		// field the reader stops at -- so the tags line below is the limit this
		// records rather than the guard, and the lock is what discriminates.
		// (No dates: a folder line carries none, which is why none is checked.)
		node *f = m.add_folder(nullptr, "archive |");
		f->tags = QStringList{"work"};
		f->locked = true;
		const QString folder_id = f->id;

		const QString path = dir + "/bars.txt";
		check(m.save(path), "the tree saves");
		tab_tree_model back;
		check(back.load(path), "and loads again");
		check(back.last_unparsed() == 0,
		      QString("with every line parsed (%1 lost)")
		          .arg(back.last_unparsed()));

		for (int i = 0; i < cases.size(); ++i) {
			node *n = back.node_by_id(ids.at(i));
			check(n != nullptr, QString("tab %1 comes back").arg(i));
			if (!n)
				continue;
			// The address first: losing it is the fault, and losing the bar off
			// the end of a title is the price.
			check(n->url == QString::fromUtf8(cases.at(i).url),
			      QString("\"%1\" keeps its address (%2)")
			          .arg(QString::fromUtf8(cases.at(i).title), n->url));
			check(n->title == QString::fromUtf8(cases.at(i).kept),
			      QString("and reads back as \"%1\" (%2)")
			          .arg(QString::fromUtf8(cases.at(i).kept), n->title));
		}

		node *fb = back.node_by_id(folder_id);
		check(fb != nullptr, "the folder comes back");
		if (fb) {
			check(fb->title == "archive",
			      QString("without its trailing bar (%1)").arg(fb->title));
			check(fb->tags == QStringList{"work"},
			      QString("keeping its tags, which survived either way (%1)")
			          .arg(fb->tags.join(',')));
			check(fb->locked, "and the lock that sat behind them");
		}
		holds(back, "after reloading titles that carry the field separator");

		// **And the file somebody already has.** The fix above stops the damage
		// being written; it does nothing for a tree saved before it, where the
		// address is sitting on disk with a bar welded to its front. The reader
		// takes it off, which it can do without guessing: a bar is not a scheme
		// character and an encoded one is %7C, so no url starts with one.
		const QString damaged = dir + "/bars-damaged.txt";
		{
			QFile f(damaged);
			check(f.open(QIODevice::WriteOnly | QIODevice::Truncate),
			      "a tree written the way the old writer wrote it");
			f.write("- [d1] unopened | half price | | https://shop.test/sale | "
			         "created=2026-01-01T00:00:00 | seen=2026-01-01T00:00:00\n");
		}
		tab_tree_model old;
		check(old.load(damaged), "loads");
		node *d = old.node_by_id("d1");
		check(d != nullptr, "with the tab in it");
		if (d)
			check(d->url == "https://shop.test/sale",
			      QString("and its address recovered (%1)").arg(d->url));

		// **And the tab that has no address at all**, which is a blank tab --
		// `tab_tree_view` and `main_window` both make one with an empty title
		// and an empty url, and the rename dialog then lets somebody call it
		// "a | b", which is an ordinary thing to call a note. The url field is
		// written even when it is empty, so the reader still finds the title's
		// own bar in front of a field it can take as the address and the title
		// survives whole. Nothing pinned that, and skipping an empty field
		// looks like an obvious tidy-up.
		tab_tree_model blank;
		node *note = blank.add_tab(nullptr, "a | b", QString());
		const QString note_id = note->id;
		const QString npath = dir + "/bars-blank.txt";
		check(blank.save(npath), "a tree holding a blank tab saves");
		tab_tree_model nb;
		check(nb.load(npath), "and loads");
		node *nn = nb.node_by_id(note_id);
		check(nn != nullptr, "with the blank tab in it");
		if (nn) {
			check(nn->title == "a | b",
			      QString("its whole title intact (%1)").arg(nn->title));
			check(nn->url.isEmpty(),
			      QString("and no address invented for it (%1)").arg(nn->url));
		}
	}

	section("a file that uses one id twice is repaired on load, and says so");
	{
		// **An id in the outline is a key, not a label.** The shell keys live
		// views, zoom, the recently-used list and `state/<id>.blob` by it, so
		// two nodes carrying one id share a tab's scroll position and form
		// contents -- and `node_by_id` can only answer for one of them. The
		// file is meant to be readable in an editor, and a copied block of
		// lines brings its ids with it.
		//
		// Measured before the repair: the file loaded with unparsed=0 and
		// flattened=0, two nodes carried `t-2`, `node_by_id("t-2")` returned
		// the second so the first was unreachable, and
		// `tree_invariants::check` reported two violations that nothing on the
		// load path was asking for.
		const QString path2 = dir + "/dup-ids.txt";
		{
			QFile f(path2);
			check(f.open(QIODevice::WriteOnly | QIODevice::Truncate),
			      "a file with a block copied in it");
			f.write("- [f-2] folder | Work\n"
			         "  - [t-2] unopened | First | https://one.test/ | "
			         "created=2026-01-01T00:00:00 | seen=2026-01-01T00:00:00\n"
			         "- [f-2] folder | Work copy\n"
			         "  - [t-2] unopened | Second | https://two.test/ | "
			         "created=2026-01-01T00:00:00 | seen=2026-01-01T00:00:00\n");
		}
		tab_tree_model dm;
		check(dm.load(path2), "loads");
		check(dm.last_reminted() == 2,
		      QString("reporting both ids it had to mint again (%1)")
		          .arg(dm.last_reminted()));
		check(dm.last_unparsed() == 0 && dm.last_flattened() == 0,
		      "with nothing lost and nothing moved");
		check(dm.root()->children.size() == 2,
		      QString("both folders are there (%1)")
		          .arg(dm.root()->children.size()));

		// The first occurrence keeps its id: that is what makes this a repair
		// rather than a shuffle, since whatever was saved under the name
		// belongs to whichever node the file described first.
		node *first = dm.node_by_id("t-2");
		check(first && first->title == "First",
		      QString("and t-2 still names the first of them (%1)")
		          .arg(first ? first->title : QStringLiteral("(none)")));
		node *f2 = dm.node_by_id("f-2");
		check(f2 && f2->title == "Work",
		      QString("as f-2 names the first folder (%1)")
		          .arg(f2 ? f2->title : QStringLiteral("(none)")));
		// And the second of each pair is reachable under its new name.
		int found = 0;
		for (node *f : dm.root()->children)
			for (node *t : f->children)
				if (dm.node_by_id(t->id) == t)
					++found;
		check(found == 2,
		      QString("both tabs answer to their own id now (%1)").arg(found));
		holds(dm, "after loading a file that used two ids twice");
		// **The checker itself, now wired into load.** It is the instrument
		// that found this fault and it was called from four test suites and
		// nowhere in src/. Zero here says the repair above left a tree it
		// has nothing to say about; with the repair removed it reports two,
		// which is this line's control and the reason it is an assertion
		// rather than a log line.
		check(dm.last_violations() == 0,
		      QString("and the invariant checker, which load now runs, has "
		               "nothing to report (%1)").arg(dm.last_violations()));
	}

	section("a file node claiming the id \"root\" is minted again too");
	{
		// One rule covers it, because the synthetic root is called "root" and
		// the walk starts with that name taken. It matters beyond uniqueness:
		// `tree_diff` uses the same string as its sentinel for "the top
		// level", so a node holding it could answer for the tree -- measured
		// in test_diff, where a tab moved to the top level arrived inside the
		// impostor instead.
		const QString path2 = dir + "/root-id.txt";
		{
			QFile f(path2);
			check(f.open(QIODevice::WriteOnly | QIODevice::Truncate),
			      "a file whose first line claims to be the tree");
			f.write("- [root] folder | Hand edited\n"
			         "  - [t-9] unopened | Inside | https://in.test/ | "
			         "created=2026-01-01T00:00:00 | seen=2026-01-01T00:00:00\n");
		}
		tab_tree_model rm;
		check(rm.load(path2), "loads");
		check(rm.last_reminted() == 1,
		      QString("reporting the one id it replaced (%1)")
		          .arg(rm.last_reminted()));
		check(rm.root()->children.size() == 1, "the folder is still there");
		node *impostor = rm.root()->children.value(0);
		check(impostor && impostor->id != "root",
		      QString("under a new id (%1)")
		          .arg(impostor ? impostor->id : QStringLiteral("(none)")));
		check(impostor && impostor->title == "Hand edited" &&
		          impostor->children.size() == 1,
		      "keeping its title and the tab inside it");
		holds(rm, "after loading a file with a node called root");
	}

	section("a tree view's current row survives every mutation, in every sort");
	{
		// **The Fold3 crash of 2026-12-12**: SIGSEGV in
		// QSortFilterProxyModel::parent, from QTreeView::isIndexHidden under
		// currentChanged -- the view asking about the *previous* current row,
		// whose proxy mapping was gone. Every operation the menus offer,
		// interleaved at random with sort and filter changes and with the
		// current row moving, through a real QTreeView on the proxy. A stale
		// mapping is a use after free, so this is worth most under SANITIZE=1.
		// Seeded, so a failure repeats.
		QtMessageHandler prev = qInstallMessageHandler(counting_handler);
		g_warnings = 0;
		tab_tree_model sm;
		check(sm.load(path), "a fresh model for the stress run");
		{
			QAbstractItemModelTester tester(
			  &sm, QAbstractItemModelTester::FailureReportingMode::Warning);
			tree_sort_proxy proxy;
			proxy.setSourceModel(&sm);
			QAbstractItemModelTester proxy_tester(
			  &proxy, QAbstractItemModelTester::FailureReportingMode::Warning);
			QTreeView view;
			view.setModel(&proxy);
			view.resize(300, 600);
			view.expandAll();
			std::uint32_t seed = 20261214u;
			auto rnd = [&seed](int n) {
				seed = seed * 1664525u + 1013904223u;
				return n > 0 ? int((seed >> 8) % std::uint32_t(n)) : 0;
			};
			auto all_nodes = [&sm] {
				QList<node *> out;
				std::function<void(node *)> walk = [&](node *n) {
					for (node *c : n->children) {
						out << c;
						walk(c);
					}
				};
				walk(sm.root());
				return out;
			};
			auto any_node = [&]() -> node * {
				const QList<node *> ns = all_nodes();
				return ns.isEmpty() ? nullptr : ns.at(rnd(int(ns.size())));
			};
			auto any_folder = [&]() -> node * {
				QList<node *> fs;
				for (node *n : all_nodes())
					if (n->is_folder())
						fs << n;
				return fs.isEmpty() ? nullptr : fs.at(rnd(int(fs.size())));
			};
			auto proxy_rows = [&proxy] {
				QModelIndexList out;
				std::function<void(const QModelIndex &)> walk =
				  [&](const QModelIndex &p) {
					for (int r = 0; r < proxy.rowCount(p); ++r) {
						const QModelIndex i = proxy.index(r, 0, p);
						out << i;
						walk(i);
					}
				};
				walk(QModelIndex());
				return out;
			};
			const tree_snapshot start = sm.take_snapshot();
			int ops = 0, currents = 0;
			for (int step = 0; step < 4000; ++step) {
				switch (rnd(17)) {
				case 0: sm.add_tab(rnd(2) ? any_folder() : sm.root(),
				                   QString("t%1").arg(step),
				                   QString("https://s%1.example/").arg(step));
					break;
				case 1: sm.add_folder(rnd(2) ? any_folder() : sm.root(),
				                      QString("f%1").arg(step));
					break;
				case 2: if (node *n = any_node()) sm.remove_node(n, rnd(2)); break;
				case 3: { QList<node *> ns; for (int i = 0; i < 3; ++i)
				              if (node *n = any_node()) ns << n;
				          sm.remove_nodes(ns, true); } break;
				case 4: sm.undo_delete(); break;
				case 5: if (sm.closed_count()) sm.reopen_closed_at(0); break;
				case 6: if (node *n = any_node()) sm.move_sibling(n, rnd(2) ? 1 : -1); break;
				case 7: if (node *n = any_node()) sm.move_out(n); break;
				case 8: if (node *n = any_node()) sm.move_into(n, rnd(4) ? any_folder() : nullptr); break;
				case 9: if (node *f = any_folder()) sm.dissolve_folder(f); break;
				case 10: { QList<node *> ns; for (int i = 0; i < 2; ++i)
				               if (node *n = any_node()) ns << n;
				           sm.group_into_folder(ns, QString("g%1").arg(step)); } break;
				case 11: if (node *n = any_node()) sm.duplicate_node(n); break;
				case 12: if (node *n = any_node()) {
				             n->last_seen = QDateTime::fromSecsSinceEpoch(1700000000 + step);
				             sm.refresh_node(n);
				         } break;
				case 13: if (node *n = any_node()) sm.set_page_title(n, QString("p%1").arg(rnd(50))); break;
				case 14: { QHash<node *, QList<node *>> orders;
				           node *p = rnd(2) ? any_folder() : sm.root();
				           if (p) { QList<node *> c = p->children;
				               for (int i = int(c.size()) - 1; i > 0; --i)
				                   c.swapItemsAt(i, rnd(i + 1));
				               orders.insert(p, c); }
				           sm.adopt_order(orders); } break;
				case 15: proxy.set_sort_mode(static_cast<tree_sort_proxy::sort_mode>(rnd(4))); break;
				case 16: switch (rnd(4)) {
				             case 0: proxy.set_search_text(""); break;
				             case 1: proxy.set_search_text(QString("%1").arg(rnd(10))); break;
				             case 2: proxy.set_shown(static_cast<tree_sort_proxy::shown>(rnd(5))); break;
				             default: if (rnd(20) == 0) sm.restore_snapshot(start); break;
				         } break;
				}
				++ops;
				if (rnd(3) == 0)
					view.expandAll();
				// Move the current row, which is what reads the previous one.
				const QModelIndexList rows = proxy_rows();
				if (!rows.isEmpty()) {
					const QModelIndex to = rows.at(rnd(int(rows.size())));
					if (rnd(2))
						view.setCurrentIndex(to);
					else
						view.selectionModel()->setCurrentIndex(
						  to, QItemSelectionModel::ClearAndSelect);
					++currents;
				}
				// And ask the view the questions a paint and a tap ask.
				const QModelIndex cur = view.currentIndex();
				if (cur.isValid()) {
					(void)view.visualRect(cur);
					(void)cur.parent();
				}
				if (rnd(25) == 0) {
					const tree_invariants::report r = tree_invariants::check(sm.root());
					if (!r.ok) {
						check(false, QString("step %1: %2").arg(step).arg(r.summary().left(200)));
						break;
					}
				}
			}
			check(ops == 4000 && currents > 0,
			      QString("%1 operations, the current row moved %2 times").arg(ops).arg(currents));
		}
		qInstallMessageHandler(prev);
		check(g_warnings == 0,
		      QString("model, proxy and view agree throughout (%1 complaint(s))")
		          .arg(g_warnings));
		holds(sm, "the stress run");
	}

	QDir(dir).removeRecursively();
	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail == 0 ? 0 : 1;
}
