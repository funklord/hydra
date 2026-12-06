// Lists of organisations and what they own, fund or share a board with
// (project.md, #feed-ties): a list read, grown from canned Wikidata
// answers, matched against stories, and kept -- each against stories that
// must not be tied as well as ones that must.
#include "feed_filter.h"
#include "feed_ties.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <cstdio>

// From test/Makefile; a build that does not pass it (fmake's eject) finds
// the tree from test/, as test_site_app does.
#ifndef HYDRA_SRC_DIR
#define HYDRA_SRC_DIR "../src"
#endif

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const QString &w) {
	if (ok) { ++g_pass; std::printf("  ok    %s\n", qPrintable(w)); }
	else    { ++g_fail; std::printf("  FAIL  %s\n", qPrintable(w)); }
}
static void section(const char *n) { std::printf("\n== %s ==\n", n); }

static bool wait_for(const std::function<bool()> &done, int ms) {
	QElapsedTimer t;
	t.start();
	while (!done() && t.elapsed() < ms)
		QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
	return done();
}

static QJsonObject uri(const QString &q) {
	return QJsonObject{ { "type", "uri" }, { "value", "http://www.wikidata.org/entity/" + q } };
}
static QJsonObject lit(const QString &v) {
	return QJsonObject{ { "type", "literal" }, { "value", v } };
}
static QByteArray answer(const QJsonArray &rows) {
	return QJsonDocument(QJsonObject{ { "results", QJsonObject{ { "bindings", rows } } } }).toJson();
}

// Wikidata as far as this suite needs it: FundCo (Q1) holds 7.2 % of
// MediaCo (Q2), written as a percentage, and 1 % of TinyCo (Q5); MediaCo
// owns News Site (Q3); BoardCo (Q4) shares a board member, Jane Doe (Q9),
// with MediaCo; Q6 and Q7 and Q8 all give shared.example as their site.
class canned_fetch : public feed_ties_fetch {
public:
	QStringList asked;
	int refuse = 0;   // answer this many with "wait"
protected:
	void ask(const QString &query,
	         std::function<void(const QByteArray &, const QString &, int)> done) override {
		asked << query;
		QByteArray body;
		int after = -1;
		if (refuse > 0) {
			--refuse;
			after = 0;
		} else if (query.contains("GROUP_CONCAT")) {
			QJsonArray rows;
			auto item = [&](const QString &q, const QString &label, const QString &names,
			                const QString &sites, const QString &pages) {
				if (!query.contains("wd:" + q + " ") && !query.contains("wd:" + q + "}") &&
				    !query.endsWith("wd:" + q))
					if (!query.contains("wd:" + q + " }"))
						return;
				QJsonObject r{ { "item", uri(q) }, { "label", lit(label) }, { "names", lit(names) },
					           { "sites", lit(sites) }, { "pages", lit(pages) } };
				rows.append(r);
			};
			item("Q1", "FundCo", "FundCo\tFund Company", "https://www.fundco.example/", "");
			item("Q2", "MediaCo", "MediaCo", "https://www.mediaco.com/about", "MediaCo");
			item("Q3", "News Site", "News Site", "https://news.example/", "");
			item("Q4", "BoardCo", "BoardCo", "https://facebook.com/boardco", "");
			item("Q6", "Six", "Six", "https://shared.example/", "");
			item("Q7", "Seven", "Seven", "https://shared.example/", "");
			item("Q8", "Eight", "Eight", "https://shared.example/", "");
			item("Q9", "Jane Doe", "", "", "");
			body = answer(rows);
		} else {
			QJsonArray rows;
			auto edge = [&](const QString &parent, const QString &item, const QString &how,
			                const QString &share = QString(), const QString &person = QString()) {
				if (!query.contains("wd:" + parent + " ") && !query.contains("wd:" + parent + "}") &&
				    !query.contains("wd:" + parent + " }"))
					return;
				if (how == "board" && !query.contains("P3320"))
					return;
				QJsonObject r{ { "parent", uri(parent) }, { "item", uri(item) }, { "how", lit(how) } };
				if (!share.isEmpty())
					r.insert("share", lit(share));
				if (!person.isEmpty())
					r.insert("person", uri(person));
				rows.append(r);
			};
			edge("Q1", "Q2", "owned", "7.2");
			edge("Q1", "Q5", "owned", "0.01");
			edge("Q1", "Q6", "funded");
			edge("Q1", "Q7", "funded");
			edge("Q1", "Q8", "funded");
			edge("Q2", "Q3", "subsidiary");
			edge("Q2", "Q4", "board", QString(), "Q9");
			edge("Q2", "Q1", "owned");   // back to the root: no loop
			body = answer(rows);
		}
		QTimer::singleShot(0, this, [done, body, after] { done(body, QString(), after); });
	}
};

static feed_item story(const QString &id, const QString &author, const QString &link_url,
                       const QString &from_url = QString()) {
	feed_item it;
	it.id = id;
	it.author = author;
	it.text = "words";
	it.when = QDateTime(QDate(2026, 12, 5), QTime(9, 0));
	if (!link_url.isEmpty())
		it.extra.insert("link", QJsonObject{ { "url", link_url } });
	if (!from_url.isEmpty())
		it.extra.insert("from_url", from_url);
	return it;
}

static const char *k_list = R"({
  "name": "Test holdings",
  "description": "What FundCo holds.",
  "author": "A Tester",
  "roots": ["Q1", "not an item", "Q1"],
  "people": ["Some Person"],
  "sites": ["direct.example"],
  "follow": { "depth": 2, "min_share": 0.05, "boards": true }
})";

int main(int argc, char **argv) {
	QCoreApplication app(argc, argv);
	QStandardPaths::setTestModeEnabled(true);

	section("a list, read");
	QString why;
	const feed_list l = feed_list::read(k_list, "test", &why);
	check(l.name == "Test holdings" && l.author == "A Tester" && l.roots == QStringList{ "Q1" },
	      "its name, author and roots, a malformed or repeated root left out");
	check(l.depth == 2 && qFuzzyCompare(l.min_share, 0.05) && l.boards, "and how far it is followed");
	check(feed_list::read(R"({"roots": ["Q1"]})", "x", &why).name.isEmpty() && why.contains("name"),
	      QString("a list with no name is refused (%1)").arg(why));
	check(feed_list::read(R"({"name": "x"})", "x", &why).name.isEmpty() && why.contains("nothing"),
	      QString("so is one naming nothing (%1)").arg(why));
	check(feed_list::read("not json", "x", &why).name.isEmpty(), "and what is not a list");
	check(feed_list::read(R"({"name":"d","roots":["Q1"],"follow":{"depth":99}})", "x").depth == 6,
	      "a depth past six is six");

	section("grown from Wikidata's answers, one at a time");
	canned_fetch fetch;
	fetch.refuse = 1;
	std::shared_ptr<const feed_tie_index> got;
	QObject::connect(&fetch, &feed_ties_fetch::finished, [&got](std::shared_ptr<const feed_tie_index> x) { got = x; });
	QStringList lines;
	QObject::connect(&fetch, &feed_ties_fetch::progress, [&lines](const QString &s) { lines << s; });
	fetch.start(l);
	check(wait_for([&] { return got != nullptr; }, 30000), "it finishes, after being asked to wait once");
	check(lines.join('\n').contains("asked to wait"), "and says it was asked to wait");
	if (!got)
		return 1;
	const feed_tie_index &x = *got;
	check(x.ties.contains("Q2") && x.ties.contains("Q3") && x.ties.contains("Q4"),
	      "what the root holds, what that owns, and who shares its board are tied");
	check(!x.ties.contains("Q5"), "a stake under the list's least (1 % < 5 %) is not");
	check(qAbs(x.ties.value("Q2").share - 0.072) < 1e-9, "a stake written as a percentage is read as one");
	check(x.ties.value("Q3").depth == 2 && x.ties.value("Q3").via == "Q2", "two steps out, through MediaCo");
	check(x.ties.value("Q1").via.isEmpty(), "and the root stays the root, though MediaCo is said to own it");
	check(fetch.asked.size() == 4, QString("one query per step and one for names, plus the refused one (%1)")
	                                  .arg(fetch.asked.size()));
	check(x.ties.value("Q4").sites.isEmpty(), "an address on facebook.com is no site of its own");
	check(x.ties.value("Q2").sites == QStringList{ "mediaco.com" } && x.ties.value("Q2").pages == QStringList{ "mediaco" },
	      "its site and its Facebook Page");

	section("a story matched, the chain said");
	QSet<QString> off;
	QString q;
	QString r = x.match(story("a", "Someone", "https://news.mediaco.com/story"), off, &q);
	check(q == "Q2" && r.contains("A link to news.mediaco.com: MediaCo, 7.2 % owned by FundCo") &&
	        r.contains("“Test holdings” (Wikidata)"),
	      QString("a link to the site or under it (%1)").arg(r));
	r = x.match(story("b", "A Friend", "https://news.example/a"), off);
	check(r.contains("News Site, a subsidiary of MediaCo, 7.2 % owned by FundCo"),
	      QString("two steps, each said (%1)").arg(r));
	r = x.match(story("c", "BoardCo", QString()), off);
	check(r.startsWith("From BoardCo: BoardCo, sharing a board member, Jane Doe, with MediaCo"),
	      QString("a poster by its name, a board step naming who (%1)").arg(r));
	r = x.match(story("d", "Media Company Official", QString(), "https://www.facebook.com/MediaCo/"), off);
	check(r.startsWith("From Media Company Official: MediaCo"), QString("a poster by its Page's address (%1)").arg(r));
	check(x.match(story("e", "A Friend", "https://shared.example/x"), off).isEmpty(),
	      "a site three organisations give is no one's");
	check(x.match(story("f", "A Friend", "https://notmediaco.com/x"), off).isEmpty() &&
	        x.match(story("g", "MediaCorp", QString()), off).isEmpty(),
	      "a site or name that only looks alike is not tied");
	check(x.match(story("h", "Some Person", QString()), off).contains("on the list “Test holdings”") &&
	        x.match(story("i", "A Friend", "https://direct.example/"), off).contains("A link to direct.example"),
	      "the list's own names and sites, said as the list's");
	off.insert("Q2");
	check(x.match(story("j", "A Friend", "https://news.example/a"), off).isEmpty() &&
	        x.match(story("k", "A Friend", "https://mediaco.com/"), off).isEmpty(),
	      "untied, MediaCo and what was reached through it are not counted");
	off.clear();

	section("in the filter: hidden or only marked, and only when turned on");
	feed_filter fl;
	fl.tie_lists << got;
	QList<feed_item> items = { story("s1", "A Friend", "https://mediaco.com/x"), story("s2", "A Friend", "https://elsewhere.example/") };
	check(!fl.judge(items)["s1"].hidden, "off, as every list is until chosen: nothing");
	fl.rules.lists.insert("test", "hide");
	auto v = fl.judge(items);
	check(v["s1"].hidden && v["s1"].reason.contains("MediaCo") && v["s1"].tie == "Q2" && v["s1"].tie_list == "test",
	      QString("turned on: left out, saying why (%1)").arg(v["s1"].reason));
	check(!v["s2"].hidden, "and a story it does not tie is left alone");
	fl.rules.lists.insert("test", "mark");
	v = fl.judge(items);
	check(!v["s1"].hidden && v["s1"].marked.contains("MediaCo"), "set to mark: shown, and marked");
	fl.rules.ties_off.insert("Q2");
	check(fl.judge(items)["s1"].marked.isEmpty(), "Don't Count takes it back");
	const feed_rules back = feed_rules::from_json(fl.rules.to_json());
	check(back.lists.value("test") == "mark" && back.ties_off.contains("Q2"), "and both are kept");

	section("the lists shipped with Hydra read");
	{
		const QDir shipped(QString::fromUtf8(HYDRA_SRC_DIR "/../packaging/feed-lists"));
		const QStringList files = shipped.entryList({ "*.json" }, QDir::Files);
		bool all = !files.isEmpty();
		for (const QString &f : files) {
			QFile in(shipped.filePath(f));
			in.open(QIODevice::ReadOnly);
			QString why;
			const feed_list l = feed_list::read(in.readAll(), f.chopped(5), &why);
			all = all && !l.name.isEmpty() && !l.roots.isEmpty();
			if (l.name.isEmpty())
				std::printf("  %s: %s\n", qPrintable(f), qPrintable(why));
		}
		check(all, QString("every list in packaging/feed-lists reads, with roots (%1)").arg(files.join(", ")));
	}

	section("kept, and grown again only when due");
	{
		const feed_tie_index again = feed_tie_index::from_json(x.to_json());
		feed_tie_index y = again;
		y.list = l;
		y.build();
		check(y.ties.size() == x.ties.size() && y.chain("Q3") == x.chain("Q3") &&
		        !y.match(story("m", "A", "https://mediaco.com/"), {}).isEmpty(),
		      "what it grew into, written and read back, matches the same");
		QTemporaryDir own, grown;
		QFile f(QDir(own.path()).filePath("test.json"));
		f.open(QIODevice::WriteOnly);
		f.write(k_list);
		f.close();
		feed_lists lists({ own.path(), QDir(own.path()).filePath("none") }, grown.path());
		auto *canned = new canned_fetch;
		lists.set_fetcher(canned);
		check(lists.available().size() == 1 && lists.state("test") == "Not grown yet.", "a list in the folder, not grown");
		lists.want({ "test" });
		check(wait_for([&] { return lists.index("test") != nullptr; }, 30000), "turned on, it grows");
		check(QFile::exists(QDir(grown.path()).filePath("test.json")) && lists.state("test").startsWith("7 organisations"),
		      QString("is kept, and says what it holds (%1)").arg(lists.state("test")));
		const int asked = int(canned->asked.size());
		lists.want({ "test" });
		QCoreApplication::processEvents();
		check(canned->asked.size() == asked, "asked again within the week, it is not grown again");
		feed_lists later({ own.path() }, grown.path());
		auto *idle = new canned_fetch;
		later.set_fetcher(idle);
		later.want({ "test" });
		check(later.index("test") && idle->asked.isEmpty(), "a new start reads what was kept, and asks nothing");
		QString bad;
		QFile junk(QDir(grown.path()).filePath("junk.json"));
		junk.open(QIODevice::WriteOnly);
		junk.write("{}");
		junk.close();
		check(!lists.add_file(junk.fileName(), &bad) && !bad.isEmpty(), QString("a file that is not a list is refused (%1)").arg(bad));
	}

	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
