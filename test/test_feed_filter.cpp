// The feed's filters (project.md, #feed-filter): every method, each against
// stories that must pass it as well as ones that must not, so a filter that
// hides everything fails as surely as one that hides nothing.
#include "ai_provider.h"
#include "feed_filter.h"
#include "feed_judge.h"
#include "message_store.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QTimer>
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

// A model that answers what it is told to, and remembers what it was asked.
class fake_model : public ai_provider {
public:
	bool external = false;
	QStringList systems, users;
	QStringList replies;   // one per request, in order; "" answers nothing usable
	QString name() const override { return QStringLiteral("fake"); }
	bool available() const override { return true; }
	bool is_external() const override { return external; }
	void send(const QString &system_prompt, const QString &user_prompt) override {
		systems << system_prompt;
		users << user_prompt;
		const QString reply = replies.isEmpty() ? QString() : replies.takeFirst();
		QTimer::singleShot(0, this, [this, reply] { emit finished(reply); });
	}
};

static void settle(int ms = 200) {
	QElapsedTimer t;
	t.start();
	while (t.elapsed() < ms)
		QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
}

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

	section("floods: so many a day from one poster, the newest");
	{
		feed_filter fl;
		QList<feed_item> items;
		for (int i = 0; i < 6; ++i)
			items << story(QString("b%1").arg(i), "Bo", QString("post %1").arg(i), 10 * i);
		items << story("g1", "Cy", "in the group", 5, QJsonObject{ { "to", "Allotments" } });
		items << story("g2", "Di", "also in the group", 6, QJsonObject{ { "to", "Allotments" } });
		items << story("y", "Bo", "yesterday", -24 * 60);
		items << story("a", "Ann", "one", 3);
		int shown = 0;
		for (const feed_verdict &v : fl.judge(items))
			shown += !v.hidden;
		check(shown == 10, "with no limit, all ten");
		fl.rules.per_day = 2;
		const QHash<QString, feed_verdict> v = fl.judge(items);
		check(!v["b5"].hidden && !v["b4"].hidden && v["b3"].hidden && v["b0"].hidden,
		      "two a day from Bo: the newest two shown, the four before them folded");
		check(v["b5"].more_that_day == 4 && v["b0"].reason.contains("6 stories from Bo"),
		      QString("the newest says how many more; each folded one says why (%1)").arg(v["b0"].reason));
		check(!v["y"].hidden, "another day is another day");
		check(!v["g1"].hidden && !v["g2"].hidden && !v["a"].hidden,
		      "a group counts as one poster, and under the limit nothing is folded");
		check(feed_rules::from_json(fl.rules.to_json()).per_day == 2, "and the limit is kept");
	}

	section("pushes: the same words from many posters, shown once");
	{
		feed_filter fl;
		QList<feed_item> items, others;
		// Five Pages saying the same thing in their own words, over two
		// days; and a sixth a fortnight later.
		const char *said[] = {
			"Today we stand with ukraine against the unprovoked invasion, says the minister.",
			"Leaders gather in Brussels. We stand with ukraine, they said, after the unprovoked invasion.",
			"Opinion: why we must stand with ukraine after the unprovoked invasion",
			"Another aid package: the unprovoked invasion continues, and so does support.",
			"Concert tonight in Malmo to stand with ukraine, tickets at the door",
		};
		for (int i = 0; i < 5; ++i)
			items << story(QString("p%1").arg(i), QString("Page %1").arg(i), said[i], 600 * i);
		items << story("late", "Page 9", "We stand with ukraine, still.", 60 * 24 * 14);
		// Friends saying different things; one Page saying it three times.
		items << story("f1", "Ann", "The garden is finally green again after the rain", 30);
		items << story("f2", "Bo", "Anyone know a good plumber in the north of town", 90);
		for (int i = 0; i < 5; ++i)
			items << story(QString("s%1").arg(i), "Same Page", "Big sale on winter tyres this week only", 100 + i);
		QHash<QString, feed_verdict> v = fl.judge(items);
		int shown = 0;
		for (const feed_verdict &x : v)
			shown += !x.hidden;
		check(shown == int(items.size()), "off, as it is until chosen: everything shown");
		fl.rules.push_posters = 4;
		v = fl.judge(items);
		check(!v["p0"].hidden && v["p0"].push == "stand with ukraine",
		      QString("on: the first to say it is shown, naming the words (%1)").arg(v["p0"].push));
		check(v["p1"].hidden && v["p2"].hidden && v["p4"].hidden,
		      "the others repeating it within three days are folded");
		check(v["p3"].hidden && v["p3"].reason.contains("unprovoked invasion"),
		      QString("one sharing only another of its points is the same push (%1)").arg(v["p3"].reason));
		check(v["p1"].reason.contains("said by 4 different posters within 3 days") && v["p1"].reason.contains("Page 0"),
		      QString("each folded one says why and whose is shown (%1)").arg(v["p1"].reason));
		check(v["p0"].push_folded == 4, QString("and the shown one how many (%1)").arg(v["p0"].push_folded));
		check(!v["late"].hidden, "a fortnight later is not the same push");
		check(!v["f1"].hidden && !v["f2"].hidden, "friends saying their own things are left alone");
		check(!v["s0"].hidden && !v["s1"].hidden && !v["s2"].hidden,
		      "one poster saying it five times is a flood, not a push");
		fl.rules.push_posters = 6;
		check(!fl.judge(items)["p1"].hidden, "fewer posters than asked for: nothing folded");
		// Counted over the other sources too.
		fl.rules.push_posters = 4;
		QList<feed_item> two = { items.at(0), items.at(1) };
		for (int i = 2; i < 5; ++i)
			others << items.at(i);
		check(!fl.judge(two)["p1"].hidden, "two in this source alone are not a push");
		const QHash<QString, feed_verdict> with = fl.judge(two, others);
		check(with["p1"].hidden && !with["p0"].hidden && !with.contains("p2"),
		      "with the other sources counted they are, and only this source's stories are judged");
		fl.rules.shown_ids.insert("p2");
		check(!fl.judge(items)["p2"].hidden, "Show Anyway beats it");
		fl.rules.push_hours = 24;
		const feed_rules back = feed_rules::from_json(fl.rules.to_json());
		check(back.push_posters == 4 && back.push_hours == 24, "and the setting is kept");
		check(feed_filter::talking_points(story("t", "x", "it is a cat")).isEmpty(),
		      "runs of common words are no talking point");
	}

	section("pressure to act, named, in either direction");
	{
		struct c { const char *text; bool pressed; const char *why; };
		const c cases[] = {
			{ "We must send more weapons now -- this unprovoked war will not stop itself.", true, "weapons and a frame" },
			{ "Ceasefire now! Call your MP today and tell them to stop the bombing.", true, "the other direction, two asks" },
			{ "Vi maste skicka fler vapen. Sta upp for Ukraina!", true, "in Swedish" },
			{ "Stand with them, as long as it takes, on the right side of history.", true, "an ask and frames" },
			{ "The petition was signed by 2,000 people, the council said on Tuesday.", false, "news of a petition asks nothing" },
			{ "Russia's invasion was unprovoked, the minister said.", false, "one frame alone is a word" },
			{ "Grandma's apple cake: two eggs, sugar and patience.", false, "a recipe" },
		};
		for (const c &x : cases) {
			const bait_report p = feed_filter::pressure(x.text);
			check(p.bait == x.pressed, QString("%1 (%2)").arg(x.why, p.triggers.join(", ")));
		}
		feed_filter fl;
		QList<feed_item> items = { story("p1", "Page", "We must send more weapons now -- this unprovoked war will not stop itself."),
		                           story("p2", "Ann", "Lovely walk today.") };
		check(!fl.judge(items)["p1"].hidden, "off, as it is until chosen");
		fl.rules.hide_pressure = true;
		const auto v = fl.judge(items);
		check(v["p1"].hidden && v["p1"].reason.startsWith("Pressure to act: tells you what must be done") && !v["p2"].hidden,
		      QString("on: left out, saying what it presses for (%1)").arg(v["p1"].reason));
		check(feed_rules::from_json(fl.rules.to_json()).hide_pressure, "and kept");
	}

	section("the model only where the others are unsure");
	{
		feed_rules r;
		feed_verdict shown, hidden, leaning, sure, marked;
		hidden.hidden = true;
		leaning.less = 0.7;
		sure.less = 0.3;
		marked.marked = "on a list";
		const feed_item plain = story("u1", "Ann", "Lovely walk today by the lake.");
		const feed_item pressing = story("u2", "Page", "Stand with them!");
		check(!feed_filter::unsure(plain, shown, r) && !feed_filter::unsure(plain, sure, r),
		      "a story nothing leans on is not asked about");
		check(feed_filter::unsure(plain, leaning, r) && feed_filter::unsure(plain, marked, r),
		      "one the learned filter leans on short of sure, or a list only marks, is");
		check(feed_filter::unsure(pressing, shown, r) && !feed_filter::unsure(pressing, hidden, r),
		      "so is one with a sign of pressure short of the bar -- unless already left out");
		r.judge_all = true;
		check(feed_rules::from_json(r.to_json()).judge_all, "asking about every story is kept as chosen");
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

	section("in the person's own words, read by a local model");
	{
		QList<feed_item> items;
		for (int i = 0; i < 8; ++i)
			items << story(QString("s%1").arg(i), QString("Friend %1").arg(i),
			               i == 6 ? QString("Vote for the party, the election is near") : QString("garden %1").arg(i), i);
		feed_judge judge;
		fake_model cloud;
		cloud.external = true;
		judge.set_ai(&cloud);
		QString why;
		check(!judge.usable(&why) && why.contains("not on this machine"),
		      QString("a model not on this machine is refused (%1)").arg(why));
		judge.want(items, "politics");
		settle();
		check(cloud.users.isEmpty(), "and it is sent nothing at all");

		fake_model local;
		// The newest six first: s7..s2, then s1, s0. Story 2 of the first
		// batch is s6.
		local.replies = { R"(Sure: [{"n":1,"hide":false,"why":""},{"n":2,"hide":true,"why":"about an election"},)"
		                  R"({"n":3,"hide":false},{"n":4,"hide":"maybe"}])",
		                  "I cannot answer that." };
		judge.set_ai(&local);
		judge.want(items, "politics");
		settle();
		check(local.users.size() == 2 && local.systems.value(0).contains("politics") &&
		        local.users.value(0).contains("Story 1. From: Friend 7") &&
		        local.users.value(0).contains("Vote for the party"),
		      QString("asked in batches of six, newest first, with the brief and the stories (%1 requests)")
		        .arg(local.users.size()));
		const QHash<QString, QString> hides = judge.hides("politics");
		check(hides.size() == 1 && hides.value("s6") == "about an election",
		      QString("what it said to leave out, with its reason (%1)").arg(hides.keys().join(",")));
		check(judge.answered() == 3,
		      QString("an answer it could not read -- \"maybe\", prose -- is not guessed (%1 kept)")
		        .arg(judge.answered()));
		judge.want(items, "politics");
		settle();
		check(local.users.size() == 3 && !local.users.last().contains("Friend 7"),
		      "asked again only about what has no answer yet");
		check(judge.hides("sport").isEmpty(), "new words make the old answers stale");
		feed_filter fl;
		fl.model_hides = judge.hides("politics");
		const QHash<QString, feed_verdict> v = fl.judge(items);
		check(v["s6"].hidden && v["s6"].reason == "By your own words: about an election." && !v["s5"].hidden,
		      QString("and the feed leaves it out, saying so (%1)").arg(v["s6"].reason));
		feed_judge back;
		back.from_json(judge.to_json());
		check(back.hides("politics") == hides, "its answers survive being kept");
		feed_rules r;
		r.criteria = "politics";
		check(feed_rules::from_json(r.to_json()).criteria == "politics", "and so does the brief");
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
