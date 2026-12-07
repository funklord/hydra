// What must be true of the tab tree, and what happens to a file that breaks it.
#include "tree_invariants.h"
#include "tree_outline.h"
#include "node.h"
#include "tree_gen.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QTextStream>
#include <cstdio>

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const QString &w) {
	if (ok) { ++g_pass; std::printf("  ok    %s\n", qPrintable(w)); }
	else    { ++g_fail; std::printf("  FAIL  %s\n", qPrintable(w)); }
}
static void note(const QString &w) { std::printf("     %s\n", qPrintable(w)); }
static void section(const char *n) { std::printf("\n== %s ==\n", n); }

// The generator is `test/tree_gen.h`, shared with `test_tree_scale`.
//
// **It was written twice**, here and there, with the same three parameters,
// the same node ids and the same docstring arguing for one generator rather
// than a pile of fixtures -- an argument both copies made while being two.
// They then drifted in the way two copies do: `order` was added to one of
// them and not the other, so this file went on generating trees whose every
// node recorded position zero. That is a shape no code path in the
// application can produce, and it hid the invariant that says so -- the
// checker could not be told to enforce `order` until the fixture obeyed it.
//
// Nothing was lost in collapsing them. The local copy took a `node_type`
// where the shared one has `leaf` and `folder`, and it titled nodes by their
// bare id where the shared one writes "Tab t0_1" -- no assertion here reads a
// title, and the violations this file provokes are all reported by id.
//
// Called qualified, the way `test_tree_scale` already calls it, so a reader
// meeting `build(200, 50, 8)` can see it is not this file's own.

int main(int argc, char **argv) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	QCoreApplication app(argc, argv);

	section("a tree that is fine");
	{
		node *root = tree_gen::build(3, 4, 2);
		const auto r = tree_invariants::check(root);
		check(r.ok, QString("passes (%1)").arg(r.summary()));
		check(r.nodes == 2 + 3 + 12,
		      QString("and counts every node (%1)").arg(r.nodes));
		check(r.depth == 4, QString("and reports the deepest level (%1)").arg(r.depth));
		delete root;
	}

	section("each violation, one at a time");
	{
		node *root = tree_gen::build(1, 1, 0);
		tree_gen::folder("f0", root);   // duplicate of the generated f0
		const auto r = tree_invariants::check(root);
		check(!r.ok && r.summary().contains("used more than once"),
		      "a repeated id is caught");
		delete root;
	}
	{
		node *root = tree_gen::build(1, 1, 0);
		node *stray = new node;
		stray->id = "x";
		stray->type = node_type::unopened_tab;
		stray->parent = nullptr;               // listed here, points nowhere
		root->children.first()->children.append(stray);
		const auto r = tree_invariants::check(root);
		check(!r.ok && r.summary().contains("parent points elsewhere"),
		      "a child whose parent pointer disagrees is caught");
		delete root;
	}
	{
		node *root = tree_gen::build(1, 1, 0);
		node *f = root->children.first();
		f->children.append(f);                 // its own child
		const auto r = tree_invariants::check(root);
		check(!r.ok && r.summary().contains("more than once"),
		      "a cycle is caught rather than hung on");
		// Broken before the tree is deleted: `~node` deletes its children, and
		// a cycle would take the same node twice.
		f->children.removeAll(f);
		delete root;
	}
	{
		// A sibling whose recorded order disagrees with where it actually sits.
		// This is what a mutation forgetting to renumber leaves behind, and the
		// damage is not that the number is wrong -- it is that two siblings can
		// then hold the *same* number, and tree-order sorting compares on it.
		// Rows that compare equal are not in the wrong order, they have no
		// order at all, and the reorganizer's diff reads the tie as a move
		// nobody made.
		node *root = tree_gen::build(1, 3, 0);
		node *f = root->children.first();
		f->children.at(2)->order = 1;          // now a duplicate of its sibling
		const auto r = tree_invariants::check(root);
		check(!r.ok && r.summary().contains("records order"),
		      "a sibling whose order disagrees with its position is caught");
		delete root;
	}
	{
		node *root = tree_gen::build(0, 0, tree_limits::max_depth + 3);
		const auto r = tree_invariants::check(root);
		check(!r.ok && r.summary().contains("past the limit"),
		      QString("nesting past %1 is caught").arg(tree_limits::max_depth));
		delete root;
	}
	{
		node *root = tree_gen::build(1, 1, 0);
		node *tab = root->children.first()->children.first();
		tree_gen::leaf("under_a_tab", tab);
		const auto r = tree_invariants::check(root);
		// **This assertion was the opposite one**, and it was wrong on its own
		// terms: it required a tab with children to be reported, "since the
		// file cannot hold it". The file always could -- `write_node` recurses
		// into any node's children and the reader nests by indentation without
		// consulting the type -- so the rule was enforcing a model restriction
		// while citing a format limit that did not exist. Sub-tabs (sec 5.5)
		// removed the restriction, and a tab with a child below it is now the
		// shape the feature produces rather than a violation.
		check(r.ok,
		      "a tab with children is well formed: that is what a sub-tab is");
		delete root;
	}
	{
		node *root = tree_gen::build(1, 1, 0);
		node *f = root->children.first();
		f->mirror = "firefox";                 // the child is left unmarked
		const auto r = tree_invariants::check(root);
		check(!r.ok && r.summary().contains("not marked as mirrored"),
		      "half a mirror is caught, which is the half that reaches the file");
		delete root;
	}
	{
		// **The other half, which is the one that cost a tab.** A row dragged
		// out of a mirror with a plain drag was moved without the mark being
		// cleared: it sat in the user's own folder still belonging to Firefox,
		// looked filed, and was dropped by the writer for being somebody
		// else's. Nothing reported it -- the tree on screen and the tree on
		// disk simply disagreed, and only one of them survived a restart.
		node *root = tree_gen::build(1, 1, 0);
		node *f = root->children.first();
		f->children.first()->mirror = "firefox";   // the parent is not mirrored
		const auto r = tree_invariants::check(root);
		check(!r.ok && r.summary().contains("not mirrored"),
		      "a mirrored row inside the user's tree is caught too");

		// And the shape that is legal, so the rule above is known to be
		// discriminating rather than merely loud: a mirror folder hangs off
		// the root, which is never itself mirrored.
		node *ok_root = tree_gen::build(1, 1, 0);
		node *top = ok_root->children.first();
		top->mirror = "firefox";
		for (node *c : top->children)
			c->mirror = "firefox";
		const auto r2 = tree_invariants::check(ok_root);
		check(r2.ok,
		      QString("while a whole mirror at the top is legal (%1)")
		          .arg(r2.ok ? QString("no problems") : r2.summary()));
		delete ok_root;
		delete root;
	}

	section("a file nested past the limit is flattened, not refused");
	{
		const QString path = QDir::temp().filePath("hydra-deep-test.txt");
		QFile f(path);
		f.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate);
		QTextStream out(&f);
		const int too_deep = tree_limits::max_depth + 40;
		for (int i = 0; i < too_deep; ++i)
			out << QString(i * 2, ' ') << "- [f" << i << "] folder | L" << i << "\n";
		f.close();

		int flattened = -1;
		node *root = tree_outline::load(path, &flattened);
		check(flattened == 40,
		      QString("it says how many it moved up (%1)").arg(flattened));
		const auto r = tree_invariants::check(root);
		check(r.ok, QString("and the result is a legal tree (%1)").arg(r.summary()));
		check(r.nodes == too_deep,
		      QString("with every node kept -- nesting is lost, tabs are not (%1)")
		          .arg(r.nodes));
		check(r.depth == tree_limits::max_depth,
		      QString("and nothing past the limit (%1)").arg(r.depth));
		delete root;
		QFile::remove(path);
	}

	section("scale, bounded so this stays a unit test");
	{
		// Deliberately modest. The shapes that hurt are covered by the extreme
		// suite, which is opt-in and memory-capped; what matters here is that
		// the invariants hold on a tree far larger than anyone files by hand,
		// and that checking one is cheap enough to do after every mutation.
		QElapsedTimer t; t.start();
		node *root = tree_gen::build(200, 50, 8);     // 10,208 nodes
		const qint64 built = t.elapsed();
		t.restart();
		const auto r = tree_invariants::check(root);
		const qint64 checked = t.elapsed();
		check(r.ok, QString("%1 nodes pass (%2)").arg(r.nodes).arg(r.summary().left(48)));
		note(QString("built in %1 ms, checked in %2 ms").arg(built).arg(checked));
		check(checked < 2000,
		      QString("and checking is cheap enough to do constantly (%1 ms)")
		          .arg(checked));

		// A round trip through the file must not change the shape.
		const QString path = QDir::temp().filePath("hydra-scale-test.txt");
		check(tree_outline::save(path, root), "it saves");
		int flattened = -1;
		node *back = tree_outline::load(path, &flattened);
		const auto r2 = tree_invariants::check(back);
		check(flattened == 0, "loading it back flattens nothing");
		check(r2.ok, "and the reloaded tree is legal");
		check(r2.nodes == r.nodes && r2.depth == r.depth,
		      QString("with the same shape (%1/%2 nodes, %3/%4 deep)")
		          .arg(r2.nodes).arg(r.nodes).arg(r2.depth).arg(r.depth));
		delete back;
		delete root;
		QFile::remove(path);
	}

	section("what one save writes, the next writes again");
	{
		// Each line below once came back different from how it was written,
		// found by test_fuzz's round trip. The first lost a folder: a folder
		// with no name was read back as an unopened tab.
		const QString in   = QDir::temp().filePath("hydra-trip-in.txt");
		const QString once = QDir::temp().filePath("hydra-trip-once.txt");
		const QString twice = QDir::temp().filePath("hydra-trip-twice.txt");
		{
			QFile f(in);
			f.open(QIODevice::WriteOnly | QIODevice::Truncate);
			f.write("- [f0] folder | \n"
			        "  - [a1] open | \x0eLeading | https://a.example/ | created=2026-01-01T00:00:00 | seen=2026-01-01T00:00:00\n"
			        "- [f1] folder | Notes | tags=x\n"
			        "- [a2] open | Bars | https://b.example/ | | created=2026-01-01T00:00:00 | seen=2026-01-01T00:00:00\n"
			        "- [a3] open | Key | |tags=a | created=2026-01-01T00:00:00 | seen=2026-01-01T00:00:00\n");
		}
		node *root = tree_outline::load(in);
		check(root && root->children.size() >= 1 &&
		      root->children.first()->is_folder(),
		      "a folder with no name loads as a folder");
		check(root && tree_outline::save(once, root), "it saves");
		node *back = tree_outline::load(once);
		check(back && tree_outline::save(twice, back), "and saves again");
		QFile a(once), b(twice);
		a.open(QIODevice::ReadOnly);
		b.open(QIODevice::ReadOnly);
		const QByteArray first = a.readAll(), second = b.readAll();
		check(!first.isEmpty() && first == second,
		      "the second file is the first, byte for byte");
		check(back && back->children.size() == root->children.size(),
		      QString("with the same top level (%1 of %2)")
		        .arg(back ? back->children.size() : -1).arg(root ? root->children.size() : -1));
		delete back;
		delete root;
		QFile::remove(in);
		QFile::remove(once);
		QFile::remove(twice);
	}

	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
