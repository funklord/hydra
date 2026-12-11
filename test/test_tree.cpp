// The tree file, which is the user's data (architecture doc sec 4.4).
//
// It is the source of truth for structure and order, it is written on every
// change, and it is read back on every launch -- so a round-trip that loses
// something loses the thing the whole application is about. Nothing tested it.
//
// The same field format is used for the AI reorganizer's payload
// (`tree_serializer`), so both are here: they share a separator and therefore
// share whatever that separator gets wrong.
#include "tree_outline.h"
#include "tree_serializer.h"
#include "node.h"

#include <QRegularExpression>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QUrl>
#include <functional>
#include <cstdio>
#include <unistd.h>   // geteuid, for the checks root cannot fail


static int g_pass = 0, g_fail = 0;
static void check(bool ok, const QString &w) {
	if (ok) { ++g_pass; std::printf("  ok    %s\n", qPrintable(w)); }
	else    { ++g_fail; std::printf("  FAIL  %s\n", qPrintable(w)); }
}
static void section(const char *n) { std::printf("\n== %s ==\n", n); }

static node *child(node *parent, int i) {
	return (parent && i < parent->children.size()) ? parent->children[i] : nullptr;
}

// The repository root, for the shipped files this suite reads. `HYDRA_SRC_DIR`
// is `src/`, set by `test/Makefile`; the search after it is for a build that
// does not set it, and an empty answer is a failure rather than a skip.
static QString repo_root() {
#ifdef HYDRA_SRC_DIR
	const QString up = QFileInfo(QStringLiteral(HYDRA_SRC_DIR)).path();
	if (QFileInfo(up + "/sample-tree.txt").isFile())
		return up;
#endif
	for (const char *guess : { ".", "..", "../.." })
		if (QFileInfo(QString::fromLatin1(guess) + "/sample-tree.txt").isFile())
			return QString::fromLatin1(guess);
	return QString();
}

static int count_nodes(node *n) {
	int total = 0;
	for (node *c : n->children)
		total += 1 + count_nodes(c);
	return total;
}

int main(int argc, char **argv) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	QCoreApplication app(argc, argv);

	const QString dir = QDir::tempPath() + "/hydra-tree-test";
	QDir().mkpath(dir);
	const QString path = dir + "/tree.txt";

	section("the tree a first run is seeded with");
	{
		// **Shipped data that nothing parsed.** `sample-tree.txt` is what a
		// new profile gets: `main.cpp` copies it into the profile directory
		// when no tree file is there, from the source directory, from beside
		// the binary, or out of `:/sample-tree.txt` on Android. A line in it
		// that this loader does not recognise is skipped in silence and then
		// written out of existence by the first save -- which is the promise
		// `unparsed` exists to keep, and nothing was asking it about this
		// file.
		//
		// Read from the tree rather than rebuilt here, because a copy of the
		// fixture would test the copy.
		const QString root_dir = repo_root();
		check(!root_dir.isEmpty(),
		      QString("the repository root was found (%1)")
		        .arg(root_dir.isEmpty() ? QStringLiteral("(none)") : root_dir));

		int flattened = 0, unparsed = 0;
		node *seed = root_dir.isEmpty()
		  ? nullptr
		  : tree_outline::load(root_dir + "/sample-tree.txt", &flattened,
		                        &unparsed);
		check(seed != nullptr, "the shipped sample tree loads at all");
		check(unparsed == 0,
		      QString("with every line understood (%1 skipped)").arg(unparsed));
		check(flattened == 0,
		      QString("and nothing nested deeper than this can hold (%1 moved)")
		        .arg(flattened));

		if (seed) {
			const int n = count_nodes(seed);
			// A floor rather than a number: the seed is content and somebody
			// may add to it. What must not happen is a first run onto an
			// empty tree, which is what a file that parses to nothing looks
			// like from outside.
			check(n >= 5, QString("and it is not empty (%1 node(s))").arg(n));

			// Every field a person will see. A seed entry with no id cannot
			// be selected, and one whose url will not parse opens a tab that
			// goes nowhere -- both on somebody's very first launch, which is
			// the worst moment for either.
			int no_id = 0, bad_url = 0, no_title = 0;
			std::function<void(node *)> walk = [&](node *p) {
				for (node *c : p->children) {
					if (c->id.isEmpty())
						++no_id;
					// Nor a title that is a page's placeholder: the first tab
					// of the seed was called "about:blank", seen as such on a
					// new profile's first start once nothing loaded it
					// (2026-12-11).
					if (c->title.trimmed().isEmpty() ||
					    c->title.startsWith(QLatin1String("about:")) ||
					    c->title.contains(QLatin1String("://")))
						++no_title;
					if (!c->url.isEmpty()) {
						const QUrl u(c->url);
						if (!u.isValid() || u.scheme().isEmpty())
							++bad_url;
					}
					walk(c);
				}
			};
			walk(seed);
			check(no_id == 0, QString("every entry has an id (%1 without)")
			                    .arg(no_id));
			check(no_title == 0,
			      QString("and something to show in the row (%1 without)")
			        .arg(no_title));
			check(bad_url == 0,
			      QString("and every address parses with a scheme (%1 that "
			               "do not)").arg(bad_url));
			delete seed;
		}
	}

	section("a tree survives being written and read");
	{
		node root;
		root.id = "root";
		root.type = node_type::folder;

		auto *folder = new node;
		folder->id = "f0";
		folder->type = node_type::folder;
		folder->title = "Work";
		folder->parent = &root;
		root.children.push_back(folder);

		auto *page = new node;
		page->id = "a1";
		page->type = node_type::open_tab;
		page->title = "Jira board";
		page->url = "https://jira.example.com/board";
		page->created = QDateTime::fromString("2026-01-02T03:04:05", Qt::ISODate);
		page->last_seen = QDateTime::fromString("2026-02-03T04:05:06", Qt::ISODate);
		page->parent = folder;
		folder->children.push_back(page);

		auto *loose = new node;
		loose->id = "a2";
		loose->type = node_type::unopened_tab;
		loose->title = "Recipe";
		loose->url = "https://cook.example.com/stew";
		loose->parent = &root;
		root.children.push_back(loose);

		check(tree_outline::save(path, &root), "it saves");
		node *back = tree_outline::load(path);
		check(back != nullptr, "and loads");
		if (back) {
			check(back->children.size() == 2,
			      QString("with both top-level nodes (%1)").arg(back->children.size()));
			node *f = child(back, 0);
			check(f && f->title == "Work" && f->is_folder(), "the folder comes back");
			check(f && f->children.size() == 1, "with its child inside it");
			node *p = child(f, 0);
			check(p && p->title == "Jira board", "the page's title");
			check(p && p->url == "https://jira.example.com/board", "and its url");
			check(p && p->type == node_type::open_tab, "and its state");
			check(p && p->created.toString(Qt::ISODate) == "2026-01-02T03:04:05",
			      "created survives");
			check(p && p->last_seen.toString(Qt::ISODate) == "2026-02-03T04:05:06",
			      "and last seen");
			check(child(back, 1) && child(back, 1)->title == "Recipe",
			      "and order is kept, not sorted");
			delete back;
		}
	}

	section("a title with the field separator in it");
	{
		// **This is the case that matters**, and it is not exotic: "Article Title
		// | Site Name" is one of the commonest shapes a page title takes on the
		// web. The file's fields are separated by " | ", so a title containing
		// one used to shift every field after it -- the url became the tail of the
		// title, and the real url was left in a position nothing reads.
		node root;
		root.id = "root";
		root.type = node_type::folder;

		auto *page = new node;
		page->id = "a1";
		page->type = node_type::unopened_tab;
		page->title = "Some Article | The Daily Example";
		page->url = "https://daily.example/article";
		page->parent = &root;
		root.children.push_back(page);

		check(tree_outline::save(path, &root), "it saves");
		node *back = tree_outline::load(path);
		node *p = child(back, 0);
		check(p != nullptr, "and the node comes back");
		check(p && p->title == "Some Article | The Daily Example",
		      QString("the whole title, separator and all (%1)")
		          .arg(p ? p->title : QString()));
		check(p && p->url == "https://daily.example/article",
		      QString("and the url is the url, not the rest of the title (%1)")
		          .arg(p ? p->url : QString()));
		delete back;
	}

	section("a folder title with a separator, which has no url after it");
	{
		node root;
		root.id = "root";
		root.type = node_type::folder;
		auto *f = new node;
		f->id = "f9";
		f->type = node_type::folder;
		f->title = "Recipes | Winter";
		f->parent = &root;
		root.children.push_back(f);

		tree_outline::save(path, &root);
		node *back = tree_outline::load(path);
		node *g = child(back, 0);
		check(g && g->title == "Recipes | Winter",
		      QString("a folder keeps its whole title too (%1)")
		          .arg(g ? g->title : QString()));
		check(g && g->url.isEmpty(), "and gains no url from it");
		delete back;
	}

	section("nesting and order");
	{
		const QByteArray text =
		  "- [f0] folder | A\n"
		  "  - [f1] folder | B\n"
		  "    - [a1] unopened | deep | https://x.example/1\n"
		  "  - [a2] unopened | shallow again | https://x.example/2\n"
		  "- [f2] folder | C\n";
		QFile f(path);
		f.open(QIODevice::WriteOnly | QIODevice::Truncate);
		f.write(text);
		f.close();

		node *back = tree_outline::load(path);
		check(back && back->children.size() == 2, "two top-level folders");
		node *a = child(back, 0);
		check(a && a->children.size() == 2,
		      QString("A has two children (%1)").arg(a ? a->children.size() : -1));
		node *b = child(a, 0);
		check(b && b->children.size() == 1, "B has the deep one");
		check(child(b, 0) && child(b, 0)->title == "deep", "which is the deep one");
		check(child(a, 1) && child(a, 1)->title == "shallow again",
		      "and dedenting puts the next node back under A");
		delete back;
	}

	section("the AI payload round-trips the same way");
	{
		node root;
		root.id = "root";
		root.type = node_type::folder;
		auto *p = new node;
		p->id = "a1";
		p->type = node_type::unopened_tab;
		p->title = "Some Article | The Daily Example";
		p->url = "https://daily.example/article";
		p->tags = QStringList{"news", "later"};
		p->parent = &root;
		root.children.push_back(p);

		const QString payload = tree_serializer::to_payload(&root);
		node *back = tree_serializer::parse_proposal(payload);
		check(back != nullptr, "a payload it wrote is a payload it can read");
		node *q = child(back, 0);
		check(q && q->title == "Some Article | The Daily Example",
		      QString("with the title intact (%1)").arg(q ? q->title : QString()));
		check(q && q->url == "https://daily.example/article",
		      QString("and the url (%1)").arg(q ? q->url : QString()));
		check(q && q->tags == QStringList({"news", "later"}),
		      "and the tags, which live after the url");
		delete back;
	}

	section("a bar in a tag or at the end of a title does not take the url");
	{
		// **The payload is the same line format as the tree file, written by a
		// second writer that had none of its escaping rules.** There is no
		// escape character, so " | " anywhere in a free-form field is read as
		// a separator: a tag holding one shifted every field after it, and
		// `parse_proposal` -- which reads from the right and strips `tags=`
		// first -- then took the tag's own tail as the url. The tree file has
		// guarded tags since they were added; this writer joined them raw.
		//
		// A tag is typed by hand (the dialog splits on commas, so a comma
		// cannot reach here, and a bar can), and a title is page-supplied.
		// What the wrong url reaches is the duplicate-url advice and the diff
		// the person is asked to accept.
		node root;
		root.id = "root";
		root.type = node_type::folder;
		auto *p = new node;
		p->id = "b1";
		p->type = node_type::unopened_tab;
		p->title = "half price |";
		p->url = "https://shop.test/sale";
		p->tags = QStringList{"a | b", "plain"};
		p->parent = &root;
		root.children.push_back(p);

		// **A title is one line, whoever wrote it.** Chromium collapses a page's,
		// but a model's folder name and another browser's imported tab reach
		// this field as they came, and a line break would write a row of its own.
		{
			auto *forged = new node;
			forged->id = "b2";
			forged->type = node_type::unopened_tab;
			forged->title = "plain\n- [evil] unopened | Forged | https://evil.test/\r\nend";
			forged->url = "https://shop.test/real";
			forged->parent = &root;
			root.children.push_back(forged);
			const QString lines = tree_serializer::to_payload(&root);
			check(!lines.contains(QRegularExpression("\\n\\s*- \\[evil\\]")),
			      "a line break in a title cannot forge a row");
			root.children.removeOne(forged);
			delete forged;
			check(tree_outline::title_field("a\u2028b\tc") == "a b c",
			      "and every kind of line break is a space");
			auto *imported = new node;
			imported->id = "b3";
			imported->type = node_type::unopened_tab;
			imported->title = "imported";
			imported->url = "https://shop.test/a\n- [evil] unopened | Forged | https://evil.test/";
			imported->parent = &root;
			root.children.push_back(imported);
			check(!tree_serializer::to_payload(&root)
			         .contains(QRegularExpression("\\n\\s*- \\[evil\\]")),
			      "and nor can one in an imported address");
			root.children.removeOne(imported);
			delete imported;
		}

		const QString payload = tree_serializer::to_payload(&root);
		node *back = tree_serializer::parse_proposal(payload);
		check(back != nullptr, "the payload reads back");
		node *q = child(back, 0);
		check(q != nullptr, "with the tab in it");
		if (q) {
			// The address first: it is the field that gets taken.
			check(q->url == "https://shop.test/sale",
			      QString("keeping its address (%1)").arg(q->url));
			check(q->title == "half price",
			      QString("and its title, less the trailing bar (%1)")
			          .arg(q->title));
			// The bar inside the tag becomes a space, which is what the file
			// has always done -- `simplified`, so "a | b" is "a b" and not
			// "a  b", a double space being a different tag from its neighbour.
			check(q->tags == QStringList({"a b", "plain"}),
			      QString("and both tags, the bar inside one spaced (%1)")
			          .arg(q->tags.join(',')));
		}
		delete back;
	}

	section("the payload carries what may leave the machine and nothing else");

	// **The rule was written and unchecked.** `tree_serializer.h` says sec 9.3
	// fixes exactly what may leave this machine -- id, depth, title, url, type,
	// tags -- and the test above asserts only that those survive a round trip.
	// Nothing asserted the other half, so a field added to `write_node` in good
	// faith would have widened what is sent to a model with nothing going red.
	//
	// That is not a hypothetical shape. Reading `tree_serializer.cpp` alone,
	// `locked` and `renamed` look like fields the writer forgot -- `node.h`
	// says of `locked` that "it has to survive being written to the outline
	// file and read back", which reads as a bug until you notice the canonical
	// writer is `tree_outline`, and that this one is a different format with a
	// different job. **The obvious repair here is a privacy regression**, so it
	// is worth a check rather than a comment.
	{
		node root;
		root.type = node_type::folder;
		auto *p = new node;
		p->id       = "s1";
		p->type     = node_type::unopened_tab;
		p->title    = "A page";
		p->url      = "https://x.example/";
		p->tags     = QStringList{"keep"};
		// Everything the payload must not carry, set to something findable.
		p->locked   = true;
		p->renamed  = true;
		p->mirror   = "firefox-0";
		p->created  = QDateTime::fromSecsSinceEpoch(1700000000);
		p->last_seen = QDateTime::fromSecsSinceEpoch(1700009999);
		p->parent   = &root;
		root.children.push_back(p);

		const QString payload = tree_serializer::to_payload(&root);
		struct { const char *needle; const char *what; } banned[] = {
			{ "locked",     "the lock flag" },
			{ "renamed",    "whether a person chose the title" },
			{ "firefox-0",  "the mirror id" },
			{ "created",    "when the tab was made" },
			{ "seen",       "when it was last looked at" },
			{ "1700000000", "the creation timestamp" },
			{ "1700009999", "the last-seen timestamp" },
		};
		for (const auto &b : banned)
			check(!payload.contains(QLatin1String(b.needle)),
			       QString("the payload does not carry %1").arg(b.what));
		// And the control: it does carry what it is supposed to, so the seven
		// checks above are not passing because the payload is empty.
		check(payload.contains("https://x.example/") && payload.contains("keep"),
		       "while still carrying the url and the tags it exists to send");
	}

	section("a proposal wrapped in prose, as a model actually answers");
	{
		const QString reply =
		  "Sure! Here is the reorganised tree:\n"
		  "```\n"
		  "- [f0] folder | Reading\n"
		  "  - [a1] unopened | A page | https://x.example/\n"
		  "```\n"
		  "Let me know if you would like it different.\n";
		node *back = tree_serializer::parse_proposal(reply);
		check(back && back->children.size() == 1,
		      "the outline is taken and the prose ignored");
		check(child(back, 0) && child(back, 0)->children.size() == 1,
		      "including the nesting inside the fence");
		delete back;
		check(tree_serializer::parse_proposal("I cannot do that.") == nullptr,
		      "and an answer with no outline at all is refused, not empty");
	}

	section("a proposed folder with no name is still a folder");
	{
		// `folder | ` trims to `folder |`, which used to split as one field and
		// read as no type -- the folder became an unopened tab.
		node *back = tree_serializer::parse_proposal(
		  "- [f0] folder | \n  - [a1] unopened | A page | https://x.example/\n");
		check(child(back, 0) && child(back, 0)->is_folder(),
		      "it is read as a folder");
		check(child(back, 0) && child(back, 0)->children.size() == 1,
		      "and keeps what is in it");
		delete back;
	}

	section("saving is atomic, so an interrupted browser keeps its tree");
	{
		// The tree is written on a debounce timer while the browser runs, not
		// only on the way out, so the window between emptying the file and
		// finishing the last line is a window the process can die in. What
		// this suite can establish is the mechanism and its housekeeping --
		// that the write goes through a temporary and a rename, that it
		// reports failure, and that it leaves nothing behind. That the rename
		// itself is atomic is rename(2)'s guarantee and not something a test
		// here can add to.
		const QString adir = dir + "/atomic";
		QDir(adir).removeRecursively();
		QDir().mkpath(adir);
		const QString apath = adir + "/tree.txt";

		node root;
		root.id   = "root";
		root.type = node_type::folder;
		auto *page  = new node;
		page->id    = "a1";
		page->type  = node_type::unopened_tab;
		page->title = "A page";
		page->url   = "https://x.example/";
		page->parent = &root;
		root.children.push_back(page);

		check(tree_outline::save(apath, &root), "a save reports success");
		check(QDir(adir).entryList(QDir::Files | QDir::Hidden).size() == 1,
		      "and leaves exactly one file: no temporary is left beside it");

		// The atomic write creates a new inode, so the mode has to be carried
		// across it or a rewrite quietly republishes a private tree at
		// whatever the umask says -- 0644 here, which is the whole of
		// somebody's browsing on a shared machine.
		//
		// **Read the permissions back rather than comparing against the flags
		// that were set.** On Unix `QFile::permissions()` reports the Owner
		// bits *and* the User bits for the same three permissions, so setting
		// `ReadOwner | WriteOwner` reads back as four flags, not two. The
		// first version of this check compared against the two and failed
		// against code that was correct; measuring what QSaveFile actually
		// left on disk (`-rw-------`) is what settled it.
		QFile::setPermissions(apath, QFile::ReadOwner | QFile::WriteOwner);
		const QFileDevice::Permissions strict = QFile::permissions(apath);
		check(!strict.testFlag(QFile::ReadGroup) &&
		        !strict.testFlag(QFile::ReadOther),
		      "a tree file can be made private");
		check(tree_outline::save(apath, &root), "a second save over it succeeds");
		check(QFile::permissions(apath) == strict,
		      "and the atomic write keeps the mode, rather than the umask's");

		// The reason atomicity is worth having: what is on disk after a save
		// that cannot finish must be the tree that was there, never a stump.
		// A read-only target is the failure this suite can produce on demand.
		//
		// **Except as root, for whom the permission bits are advice.** uid 0
		// writes a 0400 file without complaint, so the save succeeds, and the
		// two assertions below then fail against code that is correct. That is
		// what CI reported: the workflow's build job runs in a `debian:trixie`
		// container, which is root, and these were red there while green on
		// every developer machine. Skipped rather than adapted, because the
		// premise genuinely does not hold and a check that cannot fail is
		// worse than one that says it did not run. CI runs the suite as an
		// ordinary user now, so this is the belt to that braces.
		if (::geteuid() == 0) {
			std::printf("  --    running as root: a read-only file is still "
			             "writable, so the failed-save checks are skipped\n");
		} else {
			const QByteArray before = [&] {
				QFile f(apath);
				f.open(QIODevice::ReadOnly);
				return f.readAll();
			}();
			QFile::setPermissions(apath, QFile::ReadOwner);

			auto *second  = new node;
			second->id    = "a2";
			second->type  = node_type::unopened_tab;
			second->title = "Another";
			second->url   = "https://y.example/";
			second->parent = &root;
			root.children.push_back(second);

			check(!tree_outline::save(apath, &root),
			      "a save onto a file it cannot write says so");
			const QByteArray after = [&] {
				QFile f(apath);
				f.open(QIODevice::ReadOnly);
				return f.readAll();
			}();
			check(after == before,
			      "and the tree that was there is still there, whole");
			check(QDir(adir).entryList(QDir::Files | QDir::Hidden).size() == 1,
			      "with no half-written temporary left in the directory");

			QFile::setPermissions(apath, QFile::ReadOwner | QFile::WriteOwner);
		}
	}

	// **A tree file that cannot be READ used to be destroyed by the next
	// save**, and this is the one file the whole application is about.
	//
	// `load` opened the file and, on failure, returned the empty root it had
	// already built -- so an unreadable tree reported success and came up as a
	// fresh install. Nothing downstream could tell that from a first run,
	// because it is indistinguishable: `tab_tree_model::load` returned true,
	// `main_window::load_tree` returned true, and `m_tree_path` was left
	// pointing at the file. The next structural change, or simply closing the
	// window, wrote the empty tree back over it.
	//
	// The write lands even though the read did not, which is the part that
	// makes this fatal rather than merely wrong: an atomic save renames a new
	// file over the old one, and `rename` needs write permission on the
	// *directory*, not on the file it replaces. Measured here as an ordinary
	// user -- a mode-000 file in a writable directory is replaced without
	// complaint.
	//
	// So the distinction `load` has to make is between "no file yet", which is
	// an ordinary first run, and "a file is there and I could not read it",
	// which must stop everything. Only the second returns nothing.
	section("a tree that cannot be read is not overwritten");
	if (geteuid() == 0) {
		std::printf("  skip  running as root, which can read anything\n");
	} else {
		const QString dir = QDir::temp().filePath("hydra-tree-unreadable");
		QDir(dir).removeRecursively();
		QDir().mkpath(dir);
		const QString path = dir + "/tree.txt";

		node root;
		root.id = "root";
		root.type = node_type::folder;
		auto *tab = new node;
		tab->id = "t1";
		tab->type = node_type::unopened_tab;
		tab->title = "something the user cares about";
		tab->url = "https://example.com/";
		root.children.push_back(tab);
		check(tree_outline::save(path, &root), "a tree with a tab is written");
		const QByteArray before = [&] {
			QFile f(path); f.open(QIODevice::ReadOnly); return f.readAll();
		}();
		check(!before.isEmpty(), "and it has content");

		QFile::setPermissions(path, QFile::Permissions());
		{
			QFile probe(path);
			check(!probe.open(QIODevice::ReadOnly),
			      "the file is genuinely unreadable now");
		}

		// **The load has to refuse.** Returning an empty tree here is what
		// made the overwrite below possible, and an empty tree is exactly
		// what a first run legitimately produces -- so the caller had no way
		// to tell a lost file from a new one.
		node *got = tree_outline::load(path);
		check(got == nullptr,
		      "loading an unreadable tree returns nothing rather than an empty "
		      "tree");
		delete got;

		// The control, and the reason the check above is about *existence*
		// rather than about failure in general: a path with no file is an
		// ordinary first run and must still give a usable empty tree.
		node *fresh = tree_outline::load(dir + "/not-here.txt");
		check(fresh != nullptr && fresh->children.isEmpty(),
		      "while a path with no file at all is still an empty tree");
		delete fresh;

		QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner);
		const QByteArray after = [&] {
			QFile f(path); f.open(QIODevice::ReadOnly); return f.readAll();
		}();
		check(after == before, "and the file on disk was never touched");
	}

	// **The likelier way this file is lost, and the one a permission test
	// cannot reach.** A tree that is perfectly readable but is not in this
	// format parses to nothing -- every line is skipped -- and used to come
	// back as an empty tree reporting success. Nothing downstream could tell
	// that from a first run, and the next save wrote the empty tree over it.
	//
	// Worth separating from the unreadable case because `QSaveFile` refuses
	// to replace a file it cannot write, so a mode-000 tree is protected by
	// the writer already. A readable, writable, unparseable one is not
	// protected by anything, and it is the shape a damaged file actually
	// takes.
	section("a tree that is readable but says nothing this understands");
	{
		const QString dir = QDir::temp().filePath("hydra-tree-garbage");
		QDir(dir).removeRecursively();
		QDir().mkpath(dir);

		const QString junk = dir + "/junk.txt";
		{
			QFile f(junk);
			f.open(QIODevice::WriteOnly | QIODevice::Text);
			f.write("{\n  \"tabs\": [ { \"url\": \"https://example.com/\" } ]\n}\n");
		}
		node *got = tree_outline::load(junk);
		check(got == nullptr,
		      "a file with content and no nodes returns nothing, not an empty "
		      "tree");
		delete got;

		// The control that keeps the check above from being "any file with
		// braces is refused": a genuinely empty file IS an empty tree, and
		// refusing it would break every first run.
		const QString blank = dir + "/blank.txt";
		{ QFile f(blank); f.open(QIODevice::WriteOnly); }
		node *empty = tree_outline::load(blank);
		check(empty != nullptr && empty->children.isEmpty(),
		      "while an empty file is still an empty tree");
		delete empty;

		// And a partial read is not refused -- refusing loses every tab to
		// save a few lines -- but it must be counted, because what gets
		// written back is what parsed.
		const QString partial = dir + "/partial.txt";
		{
			QFile f(partial);
			f.open(QIODevice::WriteOnly | QIODevice::Text);
			f.write("- [a] unopened_tab | Kept | https://example.com/\n");
			f.write("this line is not a node\n");
			f.write("- [b] unopened_tab | Also kept | https://example.org/\n");
			f.write("- [c missing bracket\n");
		}
		int flat = -1, lost = -1;
		node *some = tree_outline::load(partial, &flat, &lost);
		check(some != nullptr && some->children.size() == 2,
		      QString("a partly-readable tree keeps what parsed (%1)")
		          .arg(some ? some->children.size() : -1));
		check(lost == 2,
		      QString("and counts the lines it could not read (%1)").arg(lost));
		check(flat == 0, "with nothing flattened, which is a different loss");
		delete some;
	}

	// **Tags were typed into a dialog and thrown away by the next save.**
	// `node` carries them, the Properties dialog offers a field for them,
	// `update_node` stores them, `deep_copy` copies them, and the AI payload
	// in `tree_serializer` both writes and reads `tags=`. The tree file --
	// the one that is the user's data -- wrote them nowhere and read them
	// nowhere, so a person could tag a tab, see it take, and find it bare on
	// the next launch.
	//
	// Found by comparing `node`'s fields against what `write_node` emits.
	// Three others are absent from the file on purpose and stay that way:
	// `history` has its own file beside the tree, `mirror` must not be
	// written or it resurrects somebody else's tabs as real ones, and `order`
	// and `parent` are the line's position and indentation rather than
	// fields.
	section("tags survive the tree file");
	{
		const QString dir = QDir::temp().filePath("hydra-tree-tags");
		QDir(dir).removeRecursively();
		QDir().mkpath(dir);
		const QString path = dir + "/tree.txt";

		node root;
		root.id = "root";
		root.type = node_type::folder;

		auto *tab = new node;
		tab->id = "t1";
		tab->type = node_type::unopened_tab;
		tab->title = "An article";
		tab->url = "https://example.com/a";
		tab->tags = QStringList{ "read later", "work" };
		root.children.push_back(tab);

		auto *folder = new node;
		folder->id = "f1";
		folder->type = node_type::folder;
		folder->title = "A folder";
		folder->tags = QStringList{ "filed" };
		root.children.push_back(folder);

		check(tree_outline::save(path, &root), "a tagged tree is written");

		node *back = tree_outline::load(path);
		check(back != nullptr && back->children.size() == 2,
		      "and read back whole");
		if (back && back->children.size() == 2) {
			check(back->children[0]->tags == tab->tags,
			      QString("a tab keeps its tags (%1)")
			          .arg(back->children[0]->tags.join('/')));
			check(back->children[1]->tags == folder->tags,
			      QString("and so does a folder (%1)")
			          .arg(back->children[1]->tags.join('/')));
			// The fields either side of the new one, because appending a key
			// to a line read from the right is exactly where a url goes
			// missing.
			check(back->children[0]->url == tab->url,
			      QString("with the url still the url (%1)")
			          .arg(back->children[0]->url));
			check(back->children[0]->title == tab->title,
			      QString("and the title still the title (%1)")
			          .arg(back->children[0]->title));
		}
		delete back;

		// **A bar in a tag would split the line**, since fields are separated
		// by " | " and there is no escape in this format. Stripped on the way
		// out rather than allowed to corrupt the file -- the same fault that
		// once ate a real address when a title contained one.
		tab->tags = QStringList{ "a | b", "plain" };
		check(tree_outline::save(path, &root), "a tag containing a bar writes");
		node *bar = tree_outline::load(path);
		check(bar != nullptr && bar->children.size() == 2,
		      "and the file still has both rows in it");
		if (bar && bar->children.size() == 2) {
			check(bar->children[0]->url == tab->url,
			      QString("the url survived it (%1)")
			          .arg(bar->children[0]->url));
			check(bar->children[0]->tags == (QStringList{ "a b", "plain" }),
			      QString("and the tag lost only the bar (%1)")
			          .arg(bar->children[0]->tags.join('/')));
		}
		delete bar;

		// The control: a tree with no tags must still round-trip, and must
		// not grow an empty `tags=` on every line.
		tab->tags.clear();
		folder->tags.clear();
		check(tree_outline::save(path, &root), "an untagged tree writes");
		QFile f(path);
		f.open(QIODevice::ReadOnly);
		const QByteArray text = f.readAll();
		check(!text.contains("tags="),
		      "with no empty tags= field on any line");
	}

	// **The two flags the file carries and nothing had read back.** The tags
	// section above exists because a field was missing from the writer
	// altogether; these two are written and parsed, and no test had put them
	// through the file. They are not decoration: `node.h` says of `locked`
	// that "it has to survive being written to the outline file and read
	// back", `tree_diff::apply` refuses to move a locked node *at apply time*
	// -- so a lock that did not survive a restart would let the reorganizer
	// move pinned tabs on the next run -- and `renamed` is what stops a page
	// title overwriting the one somebody chose.
	section("the lock and a chosen title survive the tree file");
	{
		const QString dir = QDir::temp().filePath("hydra-tree-flags");
		QDir(dir).removeRecursively();
		QDir().mkpath(dir);
		const QString path = dir + "/tree.txt";

		node root;
		root.id = "root";
		root.type = node_type::folder;

		auto *pinned = new node;
		pinned->id       = "t1";
		pinned->type     = node_type::unopened_tab;
		pinned->title    = "The name I gave it";
		pinned->url      = "https://example.com/a";
		pinned->locked   = true;
		pinned->renamed  = true;
		pinned->parent   = &root;
		root.children.push_back(pinned);

		// A folder can be locked too, and the writer says why: the half of a
		// lock that pins a row beside its siblings means the same for a folder.
		auto *shelf = new node;
		shelf->id     = "f1";
		shelf->type   = node_type::folder;
		shelf->title  = "Pinned shelf";
		shelf->locked = true;
		shelf->parent = &root;
		root.children.push_back(shelf);

		// The control, in the same file: an ordinary tab must come back with
		// both flags false, or every check below passes for a reader that
		// simply defaults them to true.
		auto *ordinary = new node;
		ordinary->id     = "t2";
		ordinary->type   = node_type::unopened_tab;
		ordinary->title  = "Whatever the page called itself";
		ordinary->url    = "https://example.com/b";
		ordinary->parent = &root;
		root.children.push_back(ordinary);

		check(tree_outline::save(path, &root), "the tree saves");
		node *back = tree_outline::load(path);
		check(back != nullptr && back->children.size() == 3,
		       QString("and loads with all three rows (%1)")
		         .arg(back ? back->children.size() : -1));
		if (back && back->children.size() == 3) {
			node *t1 = back->children[0];
			check(t1->locked,
			       "the tab's lock survives, which is what the pin is");
			check(t1->renamed,
			       "and so does the fact that the title is the person's own");
			check(t1->title == "The name I gave it",
			       QString("with the title itself (%1)").arg(t1->title));
			check(back->children[1]->locked,
			       "a locked folder comes back locked as well");
			check(!back->children[2]->locked && !back->children[2]->renamed,
			       QString("and an ordinary tab comes back with neither (%1/%2)")
			         .arg(back->children[2]->locked)
			         .arg(back->children[2]->renamed));
		}
		delete back;

		// And nothing is written for the ordinary one, which is what keeps the
		// file readable -- the writer's own reason for emitting these only when
		// true.
		QFile ff(path);
		ff.open(QIODevice::ReadOnly);
		const QStringList lines =
		  QString::fromUtf8(ff.readAll()).split('\n', Qt::SkipEmptyParts);
		int flagged = 0;
		for (const QString &l : lines)
			if (l.contains("locked=") || l.contains("named="))
				++flagged;
		check(flagged == 2,
		       QString("two of the three lines carry a flag at all (%1)")
		         .arg(flagged));
		QDir(dir).removeRecursively();
	}

	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail == 0 ? 0 : 1;
}
