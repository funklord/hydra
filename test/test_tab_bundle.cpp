// One Hydra's tabs in a file and merged into another's tree (tab_bundle.h,
// project.md #tab-bundle): what goes, what is recognised the second time, and
// what a damaged file may do.
#include "document_file.h"
#include "node.h"
#include "tab_bundle.h"
#include "tab_tree_model.h"
#include "tree_invariants.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QRandomGenerator>
#include <QTemporaryDir>
#include <cstdio>
#include <memory>

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const QString &what) {
	std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", qPrintable(what));
	ok ? ++g_pass : ++g_fail;
}
static void section(const char *n) { std::printf("\n== %s ==\n", n); }

static QString shape(const node *n) {
	QStringList kids;
	for (const node *k : n->children)
		kids << k->title + (k->children.isEmpty() ? QString() : '[' + shape(k) + ']');
	return kids.join(',');
}
static node *named(node *n, const QString &title) {
	for (node *k : n->children) {
		if (k->title == title)
			return k;
		if (node *in = named(k, title))
			return in;
	}
	return nullptr;
}

int main(int argc, char **argv) {
	std::setvbuf(stdout, nullptr, _IOLBF, 0);
	QCoreApplication app(argc, argv);

	tab_tree_model phone;
	node *read = phone.add_folder(nullptr, "Reading");
	node *one  = phone.add_tab(read, "One", "https://one.example/");
	one->tags  = QStringList{ "later", "news" };
	one->history.entries = { { "https://before.example/", "Before" }, { "https://one.example/", "One" } };
	one->history.index   = 1;
	one->created = one->last_seen = QDateTime(QDate(2026, 1, 2), QTime(3, 4, 5));
	phone.add_tab(one, "Under one", "https://under.example/?a=1&b=2");
	phone.add_tab(nullptr, "Loose | with a bar", "https://loose.example/");
	phone.add_tab(nullptr, "Loose | with a bar", "https://loose.example/");
	auto *m = new node;
	m->id = "x"; m->title = "elsewhere"; m->url = "https://elsewhere.example/";
	phone.replace_mirror("firefox", "Firefox", { m });

	section("out and in");
	int count = 0;
	const QByteArray file = tab_bundle::write(phone.root(), "Fold3", &count);
	check(count == 4 && !file.contains("elsewhere"), QString("every tab, and no other browser's (%1)").arg(count));
	tab_bundle::contents got = tab_bundle::read(file);
	std::unique_ptr<node> held(got.top);
	check(got.top && got.from == "Fold3" && got.tabs == 4 && got.written.isValid(), "read back, with whose it is");

	tab_tree_model desk;
	desk.add_tab(nullptr, "Mine", "https://one.example/");   // the same page, and the desktop's own
	tab_bundle::merged done = tab_bundle::merge(&desk, got);
	check(done.added == 4 && done.known == 0 && done.folder && done.folder->title == "Tabs from Fold3", "into a folder of its own");
	check(shape(done.folder) == "Reading[One[Under one]],Loose | with a bar,Loose | with a bar", "in its shape: " + shape(done.folder));
	const node *at = named(done.folder, "One");
	check(at && at->tags == QStringList({ "later", "news" }) && at->last_seen == one->last_seen &&
	      at->history.entries.size() == 2 && at->history.index == 1 && at->type == node_type::unopened_tab,
	      "with tags, dates and where it had been, and nothing loaded");
	check(tree_invariants::check(desk.root()).ok && desk.root()->children.size() == 2, "nothing wrong with the tree, nor with what was there");

	section("again");
	done = tab_bundle::merge(&desk, got);
	check(done.added == 0 && done.known == 4 && shape(done.folder) == "Reading[One[Under one]],Loose | with a bar,Loose | with a bar",
	      QString("the same file adds nothing (%1 new, %2 known)").arg(done.added).arg(done.known));
	// Moved, renamed and filed on the desktop; more on the phone.
	done.folder->title = "Phone";
	node *mine = desk.add_folder(done.folder, "Kept");
	desk.move_into(named(done.folder, "Under one"), mine);
	named(done.folder, "One")->title = "My name for it";
	named(done.folder, "My name for it")->renamed = true;
	phone.add_tab(read, "New", "https://new.example/");
	one->title = "One, changed";
	one->last_seen = QDateTime(QDate(2026, 5, 5), QTime(5, 5));
	phone.remove_node(phone.root()->children.last());
	got = tab_bundle::read(tab_bundle::write(phone.root(), "Fold3"));
	held.reset(got.top);
	done = tab_bundle::merge(&desk, got);
	check(done.added == 1 && done.folder->title == "Phone" && named(done.folder, "New") && named(done.folder, "New")->parent->title == "Reading",
	      "found by its tag under another name, and only what is new is added");
	check(named(mine, "Under one") != nullptr && shape(done.folder).count("Under one") == 1, "a tab filed elsewhere stays there, once: " + shape(done.folder));
	check(named(done.folder, "My name for it") && named(done.folder, "My name for it")->last_seen == one->last_seen,
	      "a name given here stays, and the date moves on");
	check(shape(done.folder).count("Loose") == 2, "and what was closed on the phone is here still");
	tab_bundle::contents tablet = tab_bundle::read(tab_bundle::write(phone.root(), "Tablet"));
	held.reset(tablet.top);
	check(tab_bundle::merge(&desk, tablet).folder != done.folder, "another Hydra's get a folder of their own");
	check(tree_invariants::check(desk.root()).ok, "and the tree is sound");

	section("both ways, and by way of a third");
	{
		tab_tree_model a, b, d;
		a.add_tab(nullptr, "A", "https://a.example/");
		b.add_tab(nullptr, "B", "https://b.example/");
		b.add_tab(nullptr, "New Tab", "");
		const auto send = [](tab_tree_model &from, const QString &name, tab_tree_model &to) {
			tab_bundle::contents c = tab_bundle::read(tab_bundle::write(from.root(), name));
			std::unique_ptr<node> own(c.top);
			return tab_bundle::merge(&to, c);
		};
		for (int i = 0; i < 4; ++i) {
			send(a, "a", b);
			send(b, "b", a);
		}
		check(shape(a.root()) == "A,Tabs from b[B]" && shape(b.root()) == "B,New Tab,Tabs from a[A]",
		      "four times to and fro leaves one of each: " + shape(a.root()) + "  " + shape(b.root()));
		send(a, "a", d);
		send(b, "b", d);
		check(shape(d.root()) == "Tabs from a[A],Tabs from b[B]", "and a third has a folder for each: " + shape(d.root()));
	}

	section("what a file may hold");
	for (const char *bad : { "", "hello", "{}", "[1,2]", "{\"hydra_tabs\":2,\"nodes\":[]}", "{\"hydra_tabs\":1,\"nodes\":[]}" })
		check(!tab_bundle::read(bad).top && !tab_bundle::read(bad).error.isEmpty(), tab_bundle::read(bad).error);
	{
		QByteArray deep = "{\"hydra_tabs\":1,\"from\":\"x\",\"nodes\":[";
		for (int i = 0; i < 400; ++i)
			deep += "{\"kind\":\"folder\",\"title\":\"f\",\"children\":[";
		deep += "{\"kind\":\"tab\",\"title\":\"deep\",\"url\":\"https://deep.example/\"}";
		for (int i = 0; i < 400; ++i)
			deep += "]}";
		deep += "]}";
		tab_bundle::contents c = tab_bundle::read(deep);
		std::unique_ptr<node> own(c.top);
		tab_tree_model t;
		tab_bundle::merge(&t, c);
		check(c.tabs == 1 && named(t.root(), "deep") && tree_invariants::check(t.root()).ok, "four hundred folders deep keeps its tab, in no more than a tree allows");
	}
	{
		tab_tree_model big;
		for (int f = 0; f < 20; ++f) {
			node *in = big.add_folder(nullptr, QString("F%1").arg(f));
			for (int i = 0; i < 100; ++i)
				big.add_tab(in, QString("T%1").arg(i), QString("https://example.org/%1/%2").arg(f).arg(i));
		}
		const QByteArray b = tab_bundle::write(big.root(), "big");
		tab_bundle::contents c = tab_bundle::read(b);
		std::unique_ptr<node> own(c.top);
		tab_tree_model t;
		QElapsedTimer took;
		took.start();
		tab_bundle::merge(&t, c);
		const tab_bundle::merged twice = tab_bundle::merge(&t, c);
		check(twice.known == 2000 && twice.added == 0 && took.elapsed() < 30000, QString("two thousand, twice, in %1 ms").arg(took.elapsed()));
	}
	{
		QRandomGenerator rng(0x74616273);
		int wrong = 0;
		for (int i = 0; i < 2000; ++i) {
			QByteArray b = file;
			for (int n = 1 + int(rng.bounded(5)); n > 0 && !b.isEmpty(); --n) {
				const int p = int(rng.bounded(b.size()));
				switch (rng.bounded(3)) {
					case 0: b[p] = char(rng.bounded(32, 127)); break;
					case 1: b.remove(p, 1 + int(rng.bounded(12))); break;
					default: b.insert(p, b.mid(int(rng.bounded(b.size())), int(rng.bounded(60)))); break;
				}
			}
			tab_bundle::contents c = tab_bundle::read(b);
			std::unique_ptr<node> own(c.top);
			if (!c.top)
				continue;
			tab_tree_model t;
			tab_bundle::merge(&t, c);
			wrong += !tree_invariants::check(t.root()).ok;
		}
		check(wrong == 0, "two thousand damaged files make no tree that is wrong");
	}

	section("a file somebody chose");
	{
		QTemporaryDir dir;
		QString why;
		const QString p = dir.filePath("a");
		check(document_file::write(p, QByteArray(5000, 'a'), &why) && document_file::write(p, "short", &why), "written over by a shorter one");
		QFile f(p);
		check(f.open(QIODevice::ReadOnly) && document_file::whole(f) == "short", "which is all there is");
		check(!document_file::write(dir.filePath("none/a"), "x", &why) && !why.isEmpty(), why);
	}
	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
