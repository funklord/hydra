// The feed's filters (project.md, #feed-filter): every method, each against
// stories that must pass it as well as ones that must not, so a filter that
// hides everything fails as surely as one that hides nothing.
#include "feed_filter.h"
#include "message_store.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <cstdio>

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const QString &w) {
	if (ok) { ++g_pass; std::printf("  ok    %s\n", qPrintable(w)); }
	else    { ++g_fail; std::printf("  FAIL  %s\n", qPrintable(w)); }
}
static void section(const char *n) { std::printf("\n== %s ==\n", n); }

static const QDateTime k_t0(QDate(2026, 12, 3), QTime(9, 0));

static feed_item story(const QString &id, const QString &author, const QString &text,
                       int minutes = 0, const QJsonObject &extra = QJsonObject()) {
	feed_item it;
	it.id = id;
	it.author = author;
	it.text = text;
	it.extra = extra;
	it.when = k_t0.addSecs(60 * minutes);
	it.source = QStringLiteral("all");
	return it;
}

static QJsonObject link(const QString &url, const QString &title = QString()) {
	QJsonObject l{ { "url", url } };
	if (!title.isEmpty())
		l.insert("title", title);
	return QJsonObject{ { "link", l } };
}

int main(int argc, char **argv) {
	QCoreApplication app(argc, argv);

	section("folding and matching words");
	check(feed_filter::fold("  Smörgåsbord  ÉCOLE\tnaïve ") == "smorgasbord ecole naive",
	      QString("case and accents folded, spaces made one (%1)").arg(feed_filter::fold("  Smörgåsbord  ÉCOLE\tnaïve ")));
	const QString f = feed_filter::fold("Politicians argue; the POLITICAL mood. Krypto-valuta!");
	check(feed_filter::word_match(f, "politicians") && !feed_filter::word_match(f, "politic"),
	      "a word matches whole, not as the start of another");
	check(feed_filter::word_match(f, "politi*") && feed_filter::word_match(f, "Political Mood"),
	      "a star makes a stem; a phrase matches across a space, case folded");
	check(feed_filter::word_match(f, "krypto") && !feed_filter::word_match(f, "valut"),
	      "a hyphen ends a word");

	section("links, with their tracking taken off");
	check(feed_filter::canonical_link("https://www.Example.org/news/?utm_source=fb&fbclid=XYZ&id=7#top") ==
	        "example.org/news?id=7",
	      QString("utm_*, fbclid, www., a fragment and a trailing slash go (%1)")
	        .arg(feed_filter::canonical_link("https://www.Example.org/news/?utm_source=fb&fbclid=XYZ&id=7#top")));
	check(feed_filter::canonical_link("https://m.example.org/news") ==
	        feed_filter::canonical_link("http://example.org/news/"),
	      "the phone site and the plain one are one link");

	section("the person's own rules, each with its reason");
	{
		feed_filter fl;
		fl.rules.people = { "Ann Berg" };
		fl.rules.places = { "Buy Sell Swap" };
		fl.rules.sites = { "tabloid.example" };
		fl.rules.words = { "election*", "black friday" };
		const QList<feed_item> items = {
			story("1", "ann berg", "hello"),
			story("2", "Bo", "for sale", 1, QJsonObject{ { "to", "Buy Sell Swap" } }),
			story("3", "Cy", "read this", 2, link("https://news.tabloid.example/x")),
			story("4", "Di", "The ELECTIONS are close", 3),
			story("5", "Ed", "Black  Friday deals", 4),
			story("6", "Fi", "a walk by the lake", 5, link("https://example.org/lake")),
			story("7", "Gu", "electric bikes", 6),
		};
		const QHash<QString, feed_verdict> v = fl.judge(items);
		check(v["1"].hidden && v["1"].reason.contains("whom you muted"),
		      QString("a muted person, matched with case folded (%1)").arg(v["1"].reason));
		check(v["2"].hidden && v["2"].reason.contains("Buy Sell Swap"), "a muted group");
		check(v["3"].hidden && v["3"].reason.contains("news.tabloid.example"),
		      QString("a muted site, and its subdomains (%1)").arg(v["3"].reason));
		check(v["4"].hidden && v["4"].reason.contains("ELECTIONS", Qt::CaseInsensitive),
		      QString("a word by its stem, the reason quoting what matched (%1)").arg(v["4"].reason));
		check(v["5"].hidden, "a phrase across two spaces");
		check(!v["6"].hidden && !v["7"].hidden,
		      "and the stories no rule names are shown: a site not muted, a word that only starts alike");
		fl.rules.shown_ids = { "1" };
		fl.rules.hidden_ids = { "6" };
		const QHash<QString, feed_verdict> w = fl.judge(items);
		check(!w["1"].hidden && w["6"].hidden && w["6"].reason == "You hid this story.",
		      "Show anyway outranks every rule; Hide this story hides one");
	}

	section("kinds");
	{
		feed_filter fl;
		const QList<feed_item> items = {
			story("r", "A", "dance", 0, QJsonObject{ { "kind", "reel" } }),
			story("e", "B", "party", 1, QJsonObject{ { "kind", "event" } }),
			story("s", "C", "look\nShared — Di: original words", 2),
			story("l", "D", "", 3, link("https://example.org/a")),
			story("w", "E", "", 4, QJsonObject{ { "pics", QJsonArray{ QJsonObject{} } } }),
			story("p", "F", "just words", 5),
		};
		check(feed_filter::kind_of(items[0]) == "reel" && feed_filter::kind_of(items[1]) == "event" &&
		        feed_filter::kind_of(items[2]) == "share" && feed_filter::kind_of(items[3]) == "link" &&
		        feed_filter::kind_of(items[4]) == "wordless" && feed_filter::kind_of(items[5]).isEmpty(),
		      "reel, event, share, link, wordless, and a plain post");
		const QHash<QString, feed_verdict> none = fl.judge(items);
		int shown = 0;
		for (const feed_verdict &x : none)
			shown += !x.hidden;
		check(shown == 6, "with nothing chosen, all are shown");
		fl.rules.hide_reels = fl.rules.hide_events = fl.rules.hide_shares = true;
		fl.rules.hide_links = fl.rules.hide_wordless = true;
		const QHash<QString, feed_verdict> all = fl.judge(items);
		check(all["r"].hidden && all["e"].hidden && all["s"].hidden && all["l"].hidden &&
		        all["w"].hidden && !all["p"].hidden,
		      "each kind hidden when chosen, and a plain post still shown");
	}

	section("echoes: said once, shown once");
	{
		feed_filter fl;
		const QString chain = "Copy and paste this to your wall if you love your mother, "
		                      "do not share it just copy it so everyone can read it today";
		const QList<feed_item> items = {
			story("a", "Ann", "great read", 2, link("https://example.org/x?utm_source=fb")),
			story("b", "Bo", "agree", 5, link("https://www.example.org/x/?fbclid=1")),
			story("c", "Cy", "nice\nShared — Di: the long original words of the post", 3),
			story("d", "Ed", "wow\nShared — Di: the long original words of the post", 9),
			story("e", "Fi", chain, 1),
			story("g", "Gu", chain + " xx", 7),
			story("h", "Hu", "a different post entirely about bread baking and rye flour "
			                 "with a long sourdough method", 8),
		};
		const QHash<QString, feed_verdict> v = fl.judge(items);
		check(!v["a"].hidden && v["b"].hidden && v["b"].echo_of == "a" && v["a"].echoes == QStringList{ "Bo" },
		      QString("one link, the first shown, the second folded in and named (%1)").arg(v["b"].reason));
		check(!v["c"].hidden && v["d"].hidden && v["d"].echo_of == "c", "one shared post, the same");
		check(!v["e"].hidden && v["g"].hidden && v["g"].echo_of == "e",
		      "copied words, near enough, folded into the first");
		check(!v["h"].hidden, "and a different post of the same length is not");
		fl.rules.fold_echoes = false;
		check(!fl.judge(items)["b"].hidden, "turned off, every echo is shown");
	}

	section("engagement bait, named");
	{
		const bait_report a = feed_filter::bait("Type AMEN if you agree! Share this before it's deleted");
		check(a.bait && a.triggers.contains("asks for a one-word comment") && a.triggers.contains("asks to be shared"),
		      QString("a one-word comment and a share asked for (%1)").arg(a.triggers.join("; ")));
		check(feed_filter::bait("Tagga en vän som behöver höra detta").bait, "in Swedish too");
		check(feed_filter::bait("Bara 3% klarar den här! Länken i första kommentaren").bait,
		      "a challenge and a link sent to the comments");
		const bait_report shout = feed_filter::bait("THIS IS THE BEST DAY OF MY WHOLE LIFE");
		check(!shout.bait && shout.triggers.size() == 1, "capitals alone are a hint, not a verdict");
		check(!feed_filter::bait("We said no to the plan and wrote 3 letters to the council.").bait &&
		        !feed_filter::bait("Lovely walk today, the leaves are turning.").bait,
		      "ordinary words are not bait: not \"said no\", not \"wrote 3\"");
		feed_filter fl;
		const QList<feed_item> items = { story("1", "A", "Comment YES if you love dogs"),
			                             story("2", "B", "Our dog had puppies") };
		check(!fl.judge(items)["1"].hidden, "shown until chosen");
		fl.rules.hide_bait = true;
		const QHash<QString, feed_verdict> v = fl.judge(items);
		check(v["1"].hidden && v["1"].reason.startsWith("Engagement bait") && !v["2"].hidden,
		      QString("chosen, hidden with what was found (%1)").arg(v["1"].reason));
	}

	section("what the person taught it");
	{
		feed_filter fl;
		QList<feed_item> feed;
		for (int i = 0; i < 30; ++i)
			feed << story(QString("n%1").arg(i), QString("Friend %1").arg(i % 6),
			              QString("weekend hike garden coffee family photo number %1").arg(i), i);
		const feed_item quiz1 = story("q1", "Quiz Daily", "Which cartoon character are you? Take the quiz", 40);
		const feed_item quiz2 = story("q2", "Quiz Daily", "Which bread are you? Take the quiz now", 41);
		const feed_item quiz3 = story("q3", "Quiz Daily", "What your birth month says. Take the quiz", 42);
		const feed_item quiz4 = story("q4", "Quiz Daily", "Which city are you? Take the quiz today", 43);
		const feed_item friendly = story("f", "Friend 2", "garden coffee with family this weekend", 44);
		feed << quiz4 << friendly;
		check(fl.judge(feed)["q4"].less < 0, "untaught, it has no opinion");
		fl.learner.teach(quiz1, true);
		fl.learner.teach(quiz2, true);
		check(fl.judge(feed)["q4"].less < 0, "two examples are not yet enough");
		fl.learner.teach(quiz3, true);
		const QHash<QString, feed_verdict> v = fl.judge(feed);
		check(v["q4"].hidden && v["q4"].reason.contains("Quiz Daily") && v["q4"].reason.contains("quiz"),
		      QString("three, and a story like them is hidden, saying what decided (%1, %2)")
		        .arg(v["q4"].less).arg(v["q4"].reason));
		check(!v["f"].hidden && v["f"].less < 0.5,
		      QString("a friend's ordinary story is not (%1)").arg(v["f"].less));
		fl.rules.learn = false;
		check(!fl.judge(feed)["q4"].hidden, "turned off, nothing it learned hides anything");
		fl.rules.learn = true;
		// Asked for more of one, the rest of that kind stay hidden only as
		// far as they still resemble what was asked for less.
		for (int i = 0; i < 4; ++i)
			fl.learner.teach(quiz4, false);
		check(!fl.judge(feed)["q4"].hidden, "asked for more of it, it comes back");
		const feed_learner back = feed_learner::from_json(fl.learner.to_json());
		check(back.examples(true) == 3 && back.examples(false) == 4 &&
		        qAbs(back.belief(quiz1, {}, 0) - fl.learner.belief(quiz1, {}, 0)) < 1e-9,
		      "what it learned survives being kept");
	}

	section("kept sealed with the store, gone with it");
	{
		feed_rules r;
		r.people = { "Ann" };
		r.words = { "x*" };
		r.hide_bait = true;
		r.learn_threshold = 0.8;
		r.hidden_ids = { "9" };
		const feed_rules back = feed_rules::from_json(r.to_json());
		check(back.people == r.people && back.words == r.words && back.hide_bait &&
		        qAbs(back.learn_threshold - 0.8) < 1e-9 && back.hidden_ids == r.hidden_ids && back.fold_echoes,
		      "the rules read back as written, echoes folding by default");
		check(feed_rules::from_json(QJsonObject{ { "threshold", 7.0 } }).learn_threshold <= 0.999,
		      "a threshold from a file is bounded");
		message_store st;
		st.set_aux("feed", "filter", r.to_json());
		message_store reread;
		reread.from_json(st.to_json());
		check(feed_rules::from_json(reread.aux("feed", "filter")).people == r.people,
		      "through the store's file and back");
		message_store plain;
		check(!plain.to_json().contains("aux"), "a store with none writes none");
		reread.forget_site("feed");
		check(reread.aux("feed", "filter").isEmpty(), "forgetting the site forgets its filters");
	}

	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
