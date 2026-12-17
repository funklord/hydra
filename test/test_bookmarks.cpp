// A browser's bookmarks file, in and out of the tree (bookmark_file.h,
// project.md #bookmark-file). The files are as Firefox and Chromium write
// them, down to the list with no heading and the paragraph nobody closes.
#include "bookmark_file.h"
#include "node.h"
#include "tab_tree_model.h"
#include "tree_invariants.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QRandomGenerator>
#include <cstdio>
#include <memory>

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const QString &what) {
	std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", qPrintable(what));
	ok ? ++g_pass : ++g_fail;
}
static void section(const char *n) { std::printf("\n== %s ==\n", n); }

// The shape, for comparing: each node's title and address, indented.
static QString shape(const node *n, int depth = 0) {
	QString out;
	for (const node *k : n->children) {
		out += QString(depth, ' ') + k->title;
		if (!k->is_folder())
			out += " <" + k->url + '>';
		if (!k->tags.isEmpty())
			out += " [" + k->tags.join(',') + ']';
		out += '\n' + shape(k, depth + 1);
	}
	return out;
}

static const QByteArray firefox = R"file(<!DOCTYPE NETSCAPE-Bookmark-file-1>
<!-- This is an automatically generated file.
     It will be read and overwritten.
     DO NOT EDIT! <DL><A HREF="http://no.example/">no</A> -->
<META HTTP-EQUIV="Content-Type" CONTENT="text/html; charset=UTF-8">
<TITLE>Bookmarks</TITLE>
<H1>Bookmarks Menu</H1>

<DL><p>
    <DT><H3 ADD_DATE="1600000000" LAST_MODIFIED="1600000001">Recipes &amp; food</H3>
    <DL><p>
        <DT><A HREF="https://example.org/a?x=1&amp;y=2" ADD_DATE="1600000002" ICON="data:image/png;base64,AA>BB" TAGS="soup,winter">S&ouml;up &quot;one&quot; &#39;&#x1F372;</A>
        <DD>A note about it
        <DT><H3>Empty</H3>
        <DL><p>
        </DL><p>
        <DT><A HREF="place:sort=8&maxResults=10">Most Visited</A>
    </DL><p>
    <HR>    <DT><A HREF="javascript:alert(1)">A script</A>
    <DT><A HREF="http://plain.example/">   two
        lines </A>
    <DT><H3 UNFILED_BOOKMARKS_FOLDER="true">Other</H3>
    <DL><p>
        <DT><A HREF="http://untitled.example/x"></A>
    </DL>
</DL>
)file";

static const QByteArray chromium = R"file(<!DOCTYPE NETSCAPE-Bookmark-file-1>
<TITLE>Bookmarks</TITLE>
<H1>Bookmarks</H1>
<DL><p>
    <DT><H3 ADD_DATE="13370000000" PERSONAL_TOOLBAR_FOLDER="true">Bookmarks bar</H3>
    <DL><p>
        <DT><A HREF="https://one.example/" ADD_DATE="1700000000">One</A>
        <DT><A HREF="chrome://settings/">Settings</A>
    </DL><p>
    <DT><A HREF="https://two.example/" ADD_DATE="1700000000000000">Two</A>
</DL><p>
)file";

int main(int argc, char **argv) {
	std::setvbuf(stdout, nullptr, _IOLBF, 0);
	QCoreApplication app(argc, argv);

	section("read");
	bookmark_file::result got = bookmark_file::read(firefox, "From Firefox");
	std::unique_ptr<node> top(got.top);
	check(got.top && got.top->title == "From Firefox" && got.top->is_folder(), "a folder of the name given");
	if (!got.top)
		return 1;
	const QString want = QString::fromUtf8(
	  "Recipes & food\n"
	  " S&ouml;up \"one\" '\xF0\x9F\x8D\xB2 <https://example.org/a?x=1&y=2> [soup,winter]\n"
	  " Empty\n"
	  "two lines <http://plain.example/>\n"
	  "Other\n"
	  " http://untitled.example/x <http://untitled.example/x>\n");
	check(shape(got.top) == want, "the folders, names, addresses and tags");
	if (shape(got.top) != want)
		std::printf("%s", qPrintable(shape(got.top)));
	check(got.tabs == 3 && got.folders == 3 && got.left_out == 2, "counted, with a script and a query left out");
	check(got.top->children[0]->created.toSecsSinceEpoch() == 1600000000 &&
	      got.top->children[0]->children[0]->created.toSecsSinceEpoch() == 1600000002, "each with its date");

	got = bookmark_file::read(chromium, "c");
	std::unique_ptr<node> other(got.top);
	check(got.top && shape(got.top) == "Bookmarks bar\n One <https://one.example/>\nTwo <https://two.example/>\n" &&
	      got.left_out == 1, "Chromium's, without its own pages");
	check(got.top && got.top->children[1]->created.toSecsSinceEpoch() == 1700000000, "a date in microseconds");

	section("not a bookmarks file");
	check(!bookmark_file::read("", "x").top && !bookmark_file::read("<html><a href=x>y</a>", "x").top,
	      "nothing, and a page");
	got = bookmark_file::read("<DL><DT><A HREF=\"javascript:1\">x</A></DL>", "x");
	check(!got.top && !got.error.isEmpty() && got.left_out == 1, "only scripts, and it says so");

	section("into the tree");
	{
		tab_tree_model model;
		model.add_tab(nullptr, "mine", "https://mine.example/");
		int said = 0;
		QObject::connect(&model, &tab_tree_model::structure_changed, &model, [&said] { ++said; });
		node *in = model.adopt_subtree(bookmark_file::read(firefox, "From Firefox").top);
		check(in && in->parent == model.root() && model.root()->children.last() == in && said == 1,
		      "last in it, and the tree is saved once");
		check(tree_invariants::check(model.root()).ok, "nothing wrong with the tree");
		check(model.node_by_id(in->children[0]->children[0]->id) == in->children[0]->children[0],
		      "a tab in it is found by its id");
		node *again = model.adopt_subtree(bookmark_file::read(firefox, "From Firefox").top);
		check(tree_invariants::check(model.root()).ok && again->id != in->id, "nor when it is read twice");
	}

	section("out, and in again");
	{
		tab_tree_model model;
		node *in = model.adopt_subtree(bookmark_file::read(firefox, "From Firefox").top);
		node *mirror = new node;
		mirror->id = "x"; mirror->title = "elsewhere"; mirror->url = "https://elsewhere.example/";
		model.replace_mirror("firefox", "Firefox", { mirror });
		int count = 0;
		QByteArray html = bookmark_file::write(model.root(), &count);
		check(count == 3 && !html.contains("elsewhere"), "every address, and no other browser's tabs");
		got = bookmark_file::read(html, "x");
		std::unique_ptr<node> back(got.top);
		check(got.top && got.top->children.size() == 1 && shape(got.top->children[0]) == shape(in), "the same tree comes back");
		check(got.top && got.top->children[0]->children[0]->children[0]->created ==
		                   in->children[0]->children[0]->created, "with its dates");

		node *tab = in->children[1];
		model.add_tab(tab, "under <it>", "https://sub.example/?q=\"a\"&b='c'");
		html = bookmark_file::write(model.root(), &count);
		got = bookmark_file::read(html, "x");
		back.reset(got.top);
		const node *held = got.top ? got.top->children[0]->children[1] : nullptr;
		check(count == 4 && held && held->is_folder() && held->title == "two lines" && held->children.size() == 2 &&
		      held->children[0]->url == "http://plain.example/" && held->children[1]->title == "under <it>" &&
		      held->children[1]->url == "https://sub.example/?q=%22a%22&b='c'",
		      "a tab with one under it is a folder that begins with itself");
	}

	section("what a file may hold");
	{
		QByteArray deep = "<!DOCTYPE NETSCAPE-Bookmark-file-1><DL><p>";
		for (int i = 0; i < 5000; ++i)
			deep += "<DT><H3>f</H3><DL><p>";
		deep += "<DT><A HREF=\"https://deep.example/\">deep</A>";
		tab_tree_model model;
		got = bookmark_file::read(deep, "deep");
		check(got.tabs == 1 && got.top, "five thousand folders deep keeps its one address");
		model.adopt_subtree(got.top);
		check(tree_invariants::check(model.root()).ok, "in no more of them than the tree allows");

		QByteArray many = "<DL><p>";
		for (int i = 0; i < 50000; ++i)
			many += "<DT><A HREF=\"https://example.org/" + QByteArray::number(i) + "\" ICON=\"" + QByteArray(800, 'A') + "\">n &</A>\n";
		QElapsedTimer t;
		t.start();
		model.adopt_subtree(bookmark_file::read(many, "many").top);
		check(t.elapsed() < 20000, QString("fifty thousand are read and taken in %1 ms").arg(t.elapsed()));
	}
	{
		QRandomGenerator rng(0x626f6f6b);
		int bad = 0;
		for (int i = 0; i < 3000; ++i) {
			QByteArray f = i % 2 ? firefox : chromium;
			for (int n = 1 + int(rng.bounded(6)); n > 0 && !f.isEmpty(); --n) {
				const int at = int(rng.bounded(f.size()));
				switch (rng.bounded(4)) {
					case 0: f[at] = char(rng.bounded(256)); break;
					case 1: f.truncate(at); break;
					case 2: f.insert(at, f.mid(int(rng.bounded(f.size())), int(rng.bounded(200)))); break;
					default: f.remove(at, 1 + int(rng.bounded(40))); break;
				}
			}
			const bookmark_file::result r = bookmark_file::read(f, "x");
			if (!r.top)
				continue;
			tab_tree_model model;
			model.adopt_subtree(r.top);
			bad += !tree_invariants::check(model.root()).ok;
		}
		check(bad == 0, "three thousand damaged files make no tree that is wrong");
	}

	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
