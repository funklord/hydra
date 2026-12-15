// The notification filter's core (project.md, #notification-filter): the
// reading of what a phone prints, the person's rules, and what is learned.
// The dumps are real: `cmd notification post` on an API 33 emulator, then
// `dumpsys notification --noredact` and without it (2026-12-10), cut to the
// records posted. The messaging record is listed twice in the fixture, which
// a key read once must survive.
#include "notification_filter.h"

#include <QCoreApplication>
#include <QFile>
#include <QJsonObject>
#include <QJsonDocument>
#include <QJsonArray>
#include <QDateTime>
#include <QFileInfo>
#include <QTemporaryDir>
#include <cstdio>

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const QString &w) {
	if (ok) { ++g_pass; std::printf("  ok    %s\n", qPrintable(w)); }
	else    { ++g_fail; std::printf("  FAIL  %s\n", qPrintable(w)); }
}
static void section(const char *n) { std::printf("\n== %s ==\n", n); }

// Titles that differ in words, not numbers: a number is a variable, and
// "headline 1" and "headline 2" are one entry.
static QString headline(int i) {
	return QStringLiteral("headline ") + QChar(u'a' + i % 26) + QChar(u'a' + i / 26);
}

static QString fixture(const QString &name) {
	for (const QString &d : { QStringLiteral("test/fixture/notification"),
	                          QFileInfo(QString::fromUtf8(__FILE__)).absolutePath() +
	                            QStringLiteral("/fixture/notification") }) {
		QFile f(d + QLatin1Char('/') + name);
		if (f.open(QIODevice::ReadOnly))
			return QString::fromUtf8(f.readAll());
	}
	return QString();
}

static const notification_record *by_tag(const QList<notification_record> &l, const QString &tag) {
	for (const notification_record &n : l)
		if (n.key.contains(QLatin1Char('|') + tag + QLatin1Char('|')))
			return &n;
	return nullptr;
}

using act = notification_rule::action;

static notification_record make(const QString &pkg, const QString &title, const QString &text,
                                const QString &category = QString(), const QString &channel = QString()) {
	notification_record n;
	n.key = pkg + QLatin1Char('|') + title;
	n.package = pkg;
	n.title = title;
	n.text = text;
	n.category = category;
	n.channel = channel;
	return n;
}

int main(int argc, char **argv) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	QCoreApplication app(argc, argv);

	section("what a phone prints, read");
	{
		const QString dump = fixture(QStringLiteral("dumpsys-api33.txt"));
		check(!dump.isEmpty(), "the fixture is there");
		const QList<notification_record> got = notification_dump::parse(dump);
		check(got.size() == 4, QString("four notifications, the one listed twice read once (%1)").arg(got.size()));

		const notification_record *chat = by_tag(got, QStringLiteral("chat"));
		check(chat && chat->package == "com.android.shell" && chat->channel == "shell_cmd" &&
		          chat->importance == 3,
		       "the app, its channel and its importance, from the record's first line");
		check(chat && chat->conversation == "Family" && chat->title == "Family: Bob",
		       "a conversation's title and the notification's own");
		check(chat && chat->messages.size() == 2 && chat->messages.at(0).from == "Alice" &&
		          chat->messages.at(0).text == "Dinner at 7?" &&
		          chat->messages.at(1).text == "Yes (on my way)",
		       "each message with its sender, a bracket in the text kept");
		check(chat && chat->senders() == QStringList({ "Alice", "Bob" }), "and who it is from");
		check(chat && chat->when_ms == 1796912231937LL, "when it was posted");

		const notification_record *promo = by_tag(got, QStringLiteral("promo"));
		check(promo && promo->text == "Everything 50% off this weekend only (test)",
		       "a value runs to the last bracket of its line, not the first");
		const notification_record *multi = by_tag(got, QStringLiteral("multi"));
		check(multi && multi->text == "first line\nsecond line)",
		       QString("a line break carries the value on, its own \")\" kept (%1)")
		         .arg(multi ? multi->text : QStringLiteral("missing")));
		const notification_record *otp = by_tag(got, QStringLiteral("otp"));
		check(otp && otp->title == "Your code" && !otp->redacted && otp->big_text.isEmpty(),
		       "a null is empty, not the word null");

		const QList<notification_record> hidden =
		  notification_dump::parse(fixture(QStringLiteral("dumpsys-api33-redacted.txt")));
		check(hidden.size() == 1 && hidden.at(0).redacted && hidden.at(0).text.isEmpty(),
		       "without --noredact the text is withheld, and the record says so");

		check(notification_dump::parse(QStringLiteral("garbage\n  extras={\n}\n")).isEmpty(),
		       "text that is not a dump gives nothing");

		// **Shaped like a Fold3 on Android 15 (2026-12-10), with none of its
		// data**: a tag ending in a line break splits the header and the key
		// over two lines, and flags are names rather than hex.
		const QString fold = QStringLiteral(
		  "    NotificationRecord(0x00b52092: pkg=com.chat.app user=UserHandle{0} id=1 tag=QUJDREVGR0g=\n"
		  " importance=4 key=0|com.chat.app|1|QUJDREVGR0g=\n"
		  "|10314: Notification(channel=chats_4 shortcut=null defaults=0 flags=ONLY_ALERT_ONCE color=0xff21c063 vis=PRIVATE))\n"
		  "      uid=10314 userId=0\n"
		  "      key=0|com.chat.app|1|QUJDREVGR0g=\n"
		  "|10314\n"
		  "      notification=\n"
		  "            extras={\n"
		  "                android.title=String (Someone)\n"
		  "                android.text=String (A message)\n"
		  "            }\n"
		  "    NotificationRecord(0x01: pkg=com.music user=UserHandle{0} id=2 tag=null importance=2 "
		  "key=0|com.music|2|null|10200: Notification(channel=playback flags=ONGOING_EVENT|ONLY_ALERT_ONCE vis=PUBLIC))\n"
		  "      uid=10200 userId=0\n"
		  "      notification=\n"
		  "            extras={\n"
		  "                android.title=String (A song)\n"
		  "                android.template=String (android.app.Notification$MediaStyle)\n"
		  "            }\n"
		  "    NotificationRecord(0x02: pkg=com.mail user=UserHandle{0} id=3 tag=null importance=3 "
		  "key=0|com.mail|3|null|10201: Notification(channel=inbox flags=GROUP_SUMMARY|AUTO_CANCEL vis=PRIVATE))\n"
		  "      uid=10201 userId=0\n");
		const QList<notification_record> f15 = notification_dump::parse(fold);
		check(f15.size() == 3, QString("a header split by a line break in its tag is still read (%1 of 3)")
		                         .arg(f15.size()));
		check(f15.size() == 3 && f15.at(0).package == "com.chat.app" && f15.at(0).channel == "chats_4" &&
		          f15.at(0).title == "Someone" && f15.at(0).text == "A message" && !f15.at(0).ongoing,
		       "and its body after the broken key line");
		check(f15.size() == 3 && f15.at(1).ongoing && !f15.at(1).summary,
		       "ONGOING_EVENT by name marks it ongoing");
		check(f15.size() == 3 && f15.at(1).style == "MediaStyle" && f15.at(1).is_status(),
		       QString("its template is read: a player's is a status (%1)").arg(f15.size() == 3 ? f15.at(1).style : ""));
		check(f15.size() == 3 && f15.at(2).summary && !f15.at(2).ongoing,
		       "GROUP_SUMMARY by name marks it a summary");
	}

	section("what a listener sends, bounded");
	{
		notification_record n = make("com.chat", "Mamma", "Ring mig", "msg", "dm");
		n.messages << notification_record::message{ "Mamma", "Ring mig" };
		n.ongoing = true;
		const notification_record back = notification_record::from_json(n.to_json());
		check(back.package == "com.chat" && back.messages.size() == 1 && back.messages.at(0).from == "Mamma" &&
		          back.ongoing && back.category == "msg",
		       "a record survives the trip");
		QJsonObject big = n.to_json();
		big.insert("text", QString(100000, QLatin1Char('x')));
		check(notification_record::from_json(big).text.size() == 100000,
		       "a long text is kept whole: no limit of the history's own");
	}

	section("the rules, as written");
	{
		const notification_rules r = notification_rules::parse(QStringLiteral(
		  "# my rules\n"
		  "loud from \"Mamma\"\n"
		  "hide app com.shop.* text /\\d+ ?% off/   # sales\n"
		  "hide channel com.news/breaking\n"
		  "leave category call\n"
		  "shout app x\n"
		  "hide app\n"
		  "hide colour red\n"
		  "hide text /(unclosed/\n"
		  "hide text \"open\n"
		  "loud text #1\n"));
		check(r.rules.size() == 5, QString("five rules read (%1)").arg(r.rules.size()));
		check(r.problems.size() == 5, QString("five lines refused, each said (%1)").arg(r.problems.join(" | ")));
		check(r.problems.value(0).startsWith("line 6:") && r.problems.value(0).contains("shout"),
		       "a problem names its line and what was wrong");
		check(notification_rules::parse("leave category call app").problems.value(0) ==
		          "line 1: \"app\" has no pattern after it",
		       "a field left without its pattern is named");
		check(r.rules.value(1).tests.size() == 2 && r.rules.value(1).tests.at(1).regex,
		       "two tests on one line, the second a pattern; the comment after them dropped");
		check(r.rules.value(4).tests.value(0).text == "#1", "a \"#\" where a pattern goes is the pattern");

		notification_filter f;
		f.rules = r;
		const auto verdict = [&f](const notification_record &n) { return f.judge(n); };
		notification_record mamma = make("com.chat", "Mamma", "Ring mig", "msg");
		check(verdict(mamma).act == act::loud && verdict(mamma).reason.contains("line 2"),
		       "a message from Mamma is loud, by the rule on line 2");
		check(verdict(make("com.shop.app", "Deals", "Today 40% off shoes")).act == act::hide,
		       "a shop's sale is hidden: app glob and pattern both match");
		check(verdict(make("com.shop.app", "Order", "Your parcel has shipped")).act == act::leave,
		       "the same shop's parcel is not: every test must match");
		check(verdict(make("com.news", "x", "y", QString(), "breaking")).act == act::hide &&
		          verdict(make("com.news", "x", "y", QString(), "daily")).act == act::leave,
		       "a channel by app/channel");
		notification_record call = make("com.dialer", "Mamma", "Incoming call", "call");
		check(verdict(call).act == act::leave, "a call is left alone");
		// Two rules match a call from Mamma -- `loud from "Mamma"` on line 2,
		// `leave category call` on line 5 -- and the earlier one decides.
		notification_record mamma_call = make("com.dialer", "Missed call", "Mamma", "call");
		mamma_call.messages << notification_record::message{ "Mamma", "Missed call" };
		check(verdict(mamma_call).act == act::loud && verdict(mamma_call).reason.contains("line 2"),
		       "and when two rules match, the stronger decides");
		// **Positive wins** (holder, 2026-12-10), wherever it is written.
		notification_filter order;
		order.rules = notification_rules::parse("hide app com.shop\nleave app com.shop text parcel\n");
		check(order.judge(make("com.shop", "Order", "Your parcel has shipped")).act == act::leave &&
		          order.judge(make("com.shop", "Deals", "Shoes")).act == act::hide,
		       "a leave written after a hide still keeps the parcel, and the rest is hidden");

		notification_record sale = make("com.shop.app", "Deals", "50 % off");
		sale.ongoing = true;
		const notification_verdict ongoing = verdict(sale);
		check(ongoing.act == act::leave && ongoing.reason.contains("ongoing"),
		       "an ongoing notification is not claimed hidden, and it says why");
	}

	section("strengthened and weakened, and only when sure");
	{
		notification_filter f;
		notification_record promo = make("com.game", "Daily reward", "Claim your free gems now", "promo");
		notification_record friend_msg = make("com.chat", "Lisa", "are you coming tonight", "msg");
		check(f.judge(promo).act == act::leave && f.judge(promo).reason == "nothing says otherwise",
		       "nothing learned: left alone");
		// The background is everything seen, and on a phone that is mostly
		// other apps: a game's promotions are a share of it, not all of it.
		const QStringList apps{ "com.chat", "com.mail", "com.news", "com.bank", "com.weather" };
		const QStringList words{ "meeting moved to monday", "rain expected this evening",
			                     "your statement is ready", "new comment on your photo",
			                     "train delayed ten minutes", "lunch tomorrow with the team" };
		for (int i = 0; i < 60; ++i)
			f.observe(make(apps.at(i % apps.size()), QString("Note %1").arg(i), words.at(i % words.size())));
		for (int i = 0; i < 6; ++i) {
			f.observe(promo);
			f.observe(friend_msg);
		}
		for (int i = 0; i < 4; ++i) {
			f.mark(make("com.game", QString("Event %1").arg(i), "Claim your free gems", "promo"),
			       notification_mark::weaken);
			f.seen(make("com.chat", QString("Friend %1").arg(i), "see you soon", "msg"),
			       notification_seen::opened);
		}
		const notification_verdict v = f.judge(promo);
		// **A tier down** (holder, 2026-12-15: "build strengthen and weaken
		// stepping through the tiers"): from left, nothing deciding, hidden.
		check(v.act == act::hide && v.alert == 0 && v.reason.startsWith("weakened, so hidden") &&
		          v.reason.contains("com.game"),
		       QString("weakened four times, the game's promotions go a tier down, to hidden (%1)").arg(v.reason));
		check(f.judge(friend_msg).act == act::leave, "a friend's message is not");
		check(f.judge(friend_msg).rank > v.rank, "and ranks above it");

		for (int i = 0; i < 4; ++i)
			f.mark(make("com.game", "Your build", QString("Building finished in %1 min").arg(i + 2), "status"),
			       notification_mark::strengthen);
		const notification_verdict built = f.judge(make("com.game", "Your build", "Building finished in 9 min", "status"));
		const notification_record build9_early = make("com.game", "Your build", "Building finished in 9 min", "status");
		check(built.act == act::loud && built.alert == k_notification_alert_audible &&
		          built.reason.startsWith("strengthened, so audible"),
		       QString("strengthened, one kind from that app goes a tier up to audible, though the app was "
		               "weakened: positive wins (%1)").arg(built.reason));

		notification_filter steps_rule = f;
		steps_rule.rules = notification_rules::parse(QStringLiteral("loud audible app com.game\n"));
		check(steps_rule.judge(promo).act == act::leave && steps_rule.judge(promo).reason.contains("line 1"),
		       QString("a rule's tier is stepped too: audible, weakened, is shown silently (%1)")
		         .arg(steps_rule.judge(promo).reason));
		notification_filter hide_rule = f;
		hide_rule.rules = notification_rules::parse(QStringLiteral("hide app com.game\n"));
		const notification_verdict kept = hide_rule.judge(build9_early);
		check(kept.act == act::leave && kept.reason.startsWith("strengthened, so left silent"),
		       QString("a hide rule, strengthened, is a tier up: shown (%1)").arg(kept.reason));
		check(hide_rule.judge(promo).act == act::hide, "and the weakened kind stays hidden at the bottom");
		notification_filter mark_wins = f;
		mark_wins.mark(promo, notification_mark::audible,
		               notification_filter::scope_of(promo, notification_filter::reach::channel));
		check(mark_wins.judge(promo).act == act::loud &&
		          mark_wins.judge(promo).alert == k_notification_alert_audible,
		       "a mark of the person's own is not moved by what was learned");

		notification_filter again;
		again.from_json(f.to_json());
		check(again.judge(promo).reason.startsWith("weakened"), "what was learned survives a save");
		// A loud rule over the app gives way for the kind the person
		// weakened, and only for it.
		notification_filter loud_rule = f;
		loud_rule.rules = notification_rules::parse(QStringLiteral("loud alarm app com.game\n"));
		const notification_verdict quiet = loud_rule.judge(promo);
		check(quiet.act == act::loud && quiet.alert == k_notification_alert_audible &&
		          quiet.reason.startsWith("weakened, so audible"),
		       QString("a loud rule's alarm, weakened, is a tier down: audible, no tone (%1)").arg(quiet.reason));
		check(loud_rule.judge(make("com.game", "Raid", "Your raid starts now", "alerts")).act == act::loud,
		       "and still does for the app's other kinds");

		// The holder, 2026-12-13: "unmark doesn't seem to work". It took
		// back highlights and bans only, so a weakened one stayed hidden.
		notification_filter undone = f;
		undone.mark_noise(promo);
		undone.unmark(promo);
		const notification_verdict back = undone.judge(promo);
		check(back.act == act::leave && !back.reason.startsWith("weakened"),
		       QString("Unmark takes back a weakening (%1)").arg(back.reason));
		check(!undone.is_noise(promo), "and a noise mark");
		const notification_record build9 = make("com.game", "Your build", "Building finished in 9 min", "status");
		check(undone.judge(build9).reason.startsWith("strengthened"),
		       "but not the strengthening of another kind from the same app");
		undone.unmark(build9);
		check(!undone.judge(build9).reason.startsWith("strengthened"), "which its own Unmark takes back");

		// Swiping away is how a read one is cleared: it orders the list and
		// moves nothing a tier, however often (#notification-tiers).
		notification_filter swiper;
		for (int i = 0; i < 60; ++i)
			swiper.observe(make(apps.at(i % apps.size()), QString("Note %1").arg(i), words.at(i % words.size())));
		const notification_record news = make("com.paper", "Headline", "Parliament votes on the budget", "news");
		const double rank_before = swiper.judge(news).rank;
		for (int i = 0; i < 8; ++i)
			swiper.seen(make("com.paper", QString("Headline %1").arg(i), "Parliament votes again", "news"),
			            notification_seen::dismissed);
		check(swiper.judge(news).act == act::leave && swiper.judge(news).rank < rank_before,
		       QString("swiped away eight times: not hidden, only lower in the list (%1)")
		         .arg(swiper.judge(news).reason));
		notification_filter saved;
		saved.from_json(swiper.to_json());
		check(saved.judge(news).rank < rank_before, "and the swipes survive a save");

		const QStringList feats = notification_filter::features(make("com.bank", "Code", "Your code is 482913"));
		check(feats.contains("w:#6") && feats.contains("p:com.bank") && !feats.contains("w:is"),
		       "a code is learned by its length, and two-letter words are not features");
	}

	// The holder's case, 2026-12-10: "a specific type of message only, from
	// an app (with a loud signal), and most others should be hidden".
	section("one type from an app loud, the rest of it hidden");
	{
		notification_filter f;
		notification_record sale = make("com.shop", "Deals", "Shoes 40% off", QString(), "promotions");
		notification_record news = make("com.shop", "News", "Spring collection", QString(), "news");
		notification_record shipped = make("com.shop", "Order 1182", "Your order has shipped", QString(), "orders");
		f.mark(sale, notification_mark::ban, notification_filter::scope_of(sale, notification_filter::reach::app));
		f.mark(shipped, notification_mark::highlight,
		       notification_filter::scope_of(shipped, notification_filter::reach::words, QStringLiteral("has shipped")));
		check(f.marks() == QStringList({ "hide app \"com.shop\"", "loud app \"com.shop\" text \"has shipped\"" }),
		       QString("the marks are rules a person can read (%1)").arg(f.marks().join(" | ")));
		check(f.judge(sale).act == act::hide && f.judge(news).act == act::hide,
		       "the app's sales and news are hidden by the ban");
		const notification_verdict v = f.judge(make("com.shop", "Order 1190", "Your order has shipped", QString(), "orders"));
		check(v.act == act::loud && v.reason.startsWith("highlighted"),
		       QString("and a new shipping notice is loud, the highlight winning over the ban (%1)").arg(v.reason));
		check(f.judge(make("com.other", "x", "Your order has shipped")).act == act::leave,
		       "another app's is not touched");

		f.mark(sale, notification_mark::highlight,
		       notification_filter::scope_of(sale, notification_filter::reach::app));
		check(f.marks().size() == 2 && f.marks().first().startsWith("loud app"),
		       "marking the same reach again replaces the mark there, not beside it");
		f.unmark(shipped);
		check(f.marks().isEmpty(), "unmarking takes back every mark that reaches it");

		notification_record lisa = make("com.chat", "Lisa", "hi", "msg");
		// Like this one means this one (holder, 2026-12-15: one restaurant
		// of Too Good To Go's highlighted them all): with no sender, the
		// channel and the title; a title with a digit is the channel's.
		notification_record counted = make("com.shop", "3 new deals", "Shoes", QString(), "promotions");
		check(notification_filter::scope_of(lisa) == "app \"com.chat\" from \"Lisa\"" &&
		          notification_filter::scope_of(sale) ==
		            "app \"com.shop\" channel \"com.shop/promotions\" text \"" + sale.title + "\"" &&
		          notification_filter::scope_of(counted) == "app \"com.shop\" channel \"com.shop/promotions\"",
		       QString("the narrowest reach: the sender, else the channel and the title (%1)")
		         .arg(notification_filter::scope_of(sale)));
	}

	section("the whole history, searched");
	{
		notification_filter f;
		f.rules = notification_rules::parse("hide app com.shop\nloud from Mamma\n");
		notification_history h;
		notification_record a = make("com.chat", "Mamma", "Middag kl 7", "msg");
		a.when_ms = QDateTime(QDate(2026, 12, 9), QTime(18, 0)).toMSecsSinceEpoch();
		notification_record b = make("com.shop", "Deals", "Shoes 40% off", QString(), "promotions");
		b.when_ms = QDateTime(QDate(2026, 12, 10), QTime(9, 0)).toMSecsSinceEpoch();
		notification_record c = make("com.chat", "Lisa", "dinner at seven?", "msg");
		c.when_ms = QDateTime(QDate(2026, 12, 10), QTime(12, 0)).toMSecsSinceEpoch();
		c.ongoing = true;
		using added = notification_history::added;
		check(h.add(a, 1) == added::added && h.add(b, 2) == added::added && h.add(c, 3) == added::added,
		       "three kept");
		check(h.add(a, 4) == added::same, "the same notification again, at the same time, is not kept twice");
		notification_record b2 = b;
		b2.key = "another|key";
		b2.when_ms = QDateTime(QDate(2026, 12, 11), QTime(9, 0)).toMSecsSinceEpoch();
		check(h.add(b2, 5) == added::again && h.entries().size() == 3 &&
		          h.find(notification_history::content_id(b))->times.size() == 2,
		       "**deduplicated**: the same sale posted again is one entry with two times");
		const auto found = [&](const QString &query) {
			const notification_query q = notification_query::parse(query);
			QStringList titles;
			for (const notification_entry &e : h.entries())
				if (q.problems.isEmpty() && q.matches(e, f))
					titles << e.record.title;
			return titles.join(',');
		};
		check(found("app:chat") == "Mamma,Lisa", "by app");
		check(found("from:mamma") == "Mamma", "by sender");
		check(found("dinner") == "Lisa" && found("\"kl 7\"") == "Mamma", "by a word and by a phrase");
		check(found("app:chat -lisa") == "Mamma", "a term excluded");
		check(found("is:hidden") == "Deals" && found("is:loud") == "Mamma" && found("is:ongoing") == "Lisa",
		       "by what it is now: hidden, loud, ongoing");
		check(found("channel:promo category:msg").isEmpty() && found("channel:promo") == "Deals",
		       "every term must hold");
		check(found("after:2026-12-11") == "Deals" && found("before:2026-12-10") == "Mamma",
		       "by the day it was posted, any of its times counting for after:");
		const notification_query bad = notification_query::parse("is:maybe after:yesterday");
		check(bad.problems.size() == 2, QString("what cannot be searched is said (%1)").arg(bad.problems.join(" | ")));
	}

	section("the history's file: appended, compacted, and a cut line passed over");
	{
		QTemporaryDir dir;
		const QString path = dir.filePath("history.jsonl");
		notification_history h;
		notification_record a = make("com.chat", "Mamma", "Ring mig", "msg");
		a.when_ms = 1000;
		h.add(a, 0);
		check(h.append(path), "a new history is written");
		check(QFile(path).permissions() == (QFileDevice::ReadOwner | QFileDevice::WriteOwner |
		                                    QFileDevice::ReadUser | QFileDevice::WriteUser),
		       "readable and writable by its owner only");
		const qint64 first = QFileInfo(path).size();
		a.when_ms = 2000;
		h.add(a, 0);
		h.append(path);
		const qint64 second = QFileInfo(path).size();
		check(second > first && second - first < first, "a repost appends a short line, the entry not rewritten");
		// A crash mid-write leaves half a line.
		{
			QFile cut(path);
			cut.open(QIODevice::Append);
			cut.write("{\"add\":{\"package\":\"com.half");
		}
		notification_history back;
		check(back.load(path) && back.entries().size() == 1 && back.entries().at(0).times == QList<qint64>({ 1000, 2000 }),
		       "loaded back: one entry, both times, the cut line passed over");
		check(back.save(path) && QFile(path).open(QIODevice::ReadOnly) &&
		          !QString::fromUtf8([&] { QFile r(path); r.open(QIODevice::ReadOnly); return r.readAll(); }())
		             .contains("com.half"),
		       "and a save compacts it, the cut line gone");
	}

	section("cleaning up by the person's rules: age, size, search");
	{
		const qint64 day = 86400000LL;
		const qint64 now = 1000 * day;
		const notification_rules r = notification_rules::parse(QStringLiteral(
		  "forget 365d\n"
		  "forget 30d app:shop is:hidden\n"
		  "hide app com.shop\n"
		  "forget 3KB app:news\n"
		  "forget soon\n"
		  "forget 30d is:maybe\n"));
		check(r.forgets.size() == 3 && r.rules.size() == 1 && r.problems.size() == 2,
		       QString("three forget lines and a rule read, two bad ones named (%1)").arg(r.problems.join(" | ")));
		notification_filter f;
		f.rules = r;
		notification_history h;
		const auto at = [&](const QString &pkg, const QString &title, qint64 days_ago) {
			notification_record n = make(pkg, title, title + " text");
			n.when_ms = now - days_ago * day;
			h.add(n, now);
		};
		at("com.chat", "old chat", 400);
		at("com.chat", "recent chat", 10);
		at("com.shop", "old sale", 40);
		at("com.shop", "new sale", 5);
		for (int i = 0; i < 40; ++i)
			at("com.news", headline(i), 40 - i);
		const QStringList gone = h.to_forget(f.rules.forgets, f, now);
		QStringList titles;
		for (const QString &id : gone)
			titles << h.find(id)->record.title;
		check(titles.contains("old chat") && !titles.contains("recent chat"), "a year's age forgets the old chat only");
		check(titles.contains("old sale") && !titles.contains("new sale"),
		       "a search's own age forgets a hidden sale sooner");
		int news_kept = 0;
		qint64 news_bytes = 0;
		for (const notification_entry &e : h.entries())
			if (e.record.package == "com.news" && !gone.contains(e.id)) {
				++news_kept;
				news_bytes += e.bytes;
			}
		check(news_bytes <= 3 * 1024 && news_kept > 0 && news_kept < 40 &&
		          !titles.contains(headline(39)) && titles.contains(headline(0)),
		       QString("a size keeps the newest news that fits, the oldest going (%1 kept, %2 bytes)")
		         .arg(news_kept).arg(news_bytes));
		const int before = int(h.entries().size());
		h.forget_ids(gone);
		check(int(h.entries().size()) == before - int(gone.size()) && !h.find(gone.first()),
		       "and forgetting takes exactly those");
	}

	// One notification as the phone's listener hands it over: judged by the
	// store's rules, kept, and back from the files the next time.
	{
		QTemporaryDir dir;
		QFile rules(dir.filePath("notification-rules.txt"));
		check(rules.open(QIODevice::WriteOnly) && rules.write("hide app com.shop\n") > 0, "rules written");
		rules.close();
		notification_store s(dir.path());
		QString why;
		check(s.load(&why), "an empty store loads");
		using added = notification_history::added;
		added how = added::same;
		const notification_record sale = make("com.shop", "Deals", "50% off");
		const notification_verdict v = notification_sort(s, sale, 1000, &how);
		check(v.act == act::hide && v.reason.contains("com.shop") && how == added::added,
		      QString("sorted by the rules and kept (%1)").arg(v.reason));
		notification_sort(s, sale, 1000, &how);
		check(how == added::same && s.history.entries().size() == 1, "the same posting twice is kept once");
		bool ok = false;
		s.settle(false, &why, &ok);
		check(ok && s.save_state(&why), "and written");
		notification_store back(dir.path());
		check(back.load(&why) && back.history.entries().size() == 1, "the next load finds it");
		check(QString(notification_action_word(act::loud)) == "loud", "the verdict's word");
	}

	// A download rewrites its text with every step: one entry while it is
	// ongoing, however often it is updated, and its end an entry of its own.
	// Ordinary notifications whose text differs stay apart.
	{
		QTemporaryDir dir;
		notification_store s(dir.path());
		QString why;
		check(s.load(&why), "an empty store loads");
		using added = notification_history::added;
		added how = added::same;
		int same = 0;
		for (int step = 0; step <= 100; ++step) {
			notification_record n = make("com.files", "film.mkv", QString("%1%").arg(step));
			n.ongoing = true;
			notification_sort(s, n, 1000 + step, &how);
			same += how == added::same;
		}
		check(s.history.entries().size() == 1 && same == 100,
		      QString("an ongoing one updated 101 times is one entry (%1 entries)")
		        .arg(s.history.entries().size()));
		notification_sort(s, make("com.files", "film.mkv", "Downloaded"), 2000, &how);
		check(how == added::added && s.history.entries().size() == 2, "its end is an entry of its own");
		notification_sort(s, make("com.chat", "Mamma", "hi"), 3000);
		notification_sort(s, make("com.chat", "Mamma", "are you there"), 3001);
		check(s.history.entries().size() == 4, "two messages with different text are two entries");
	}

	// Two processes on one store -- on the phone the listener and the window
	// -- stood in for by two stores on one directory.
	{
		QTemporaryDir dir;
		QString why;
		notification_store listener(dir.path()), window(dir.path());
		check(listener.load(&why) && window.load(&why), "both load an empty store");
		const notification_record sale = make("com.shop", "Deals", "50% off");
		notification_sort(listener, sale, 1000);
		bool ok = false;
		listener.settle(false, &why, &ok);
		check(ok && listener.save_state(&why), "the listener keeps one");

		bool reloaded = false;
		check(window.refresh(&why, &reloaded) && reloaded && window.history.entries().size() == 1,
		      "the window reads it in when it next writes");
		notification_apply_mark(window.filter, window.history.entries().first().record, "ban", "app");
		check(window.save_state(&why), "and bans it");
		check(window.refresh(&why, &reloaded) && !reloaded, "its own write is not news to it");

		// The listener still holds what it loaded: written as it stands, the
		// ban would be gone.
		check(listener.filter.judge(sale).act != act::hide, "the listener has not seen the ban yet");
		check(listener.refresh(&why, &reloaded) && reloaded && listener.filter.judge(sale).act == act::hide,
		      "and sees it on refreshing");
		notification_sort(listener, make("com.shop", "More", "70% off"), 2000);
		listener.settle(false, &why, &ok);
		check(ok && listener.save_state(&why), "the listener writes again");
		notification_store fresh(dir.path());
		check(fresh.load(&why) && fresh.history.entries().size() == 2 && fresh.filter.judge(sale).act == act::hide,
		      "and the files hold both: the ban and both notifications");

		const std::unique_ptr<QLockFile> first = listener.lock(&why);
		check(first != nullptr, "one holds the lock");
		check(window.lock(&why) == nullptr && why.contains("notifications.lock"),
		      QString("the other is refused while it does (%1)").arg(why));
	}

	section("what a loud one does: a highlight's bells and whistles, or a normal notification's sound");
	{
		using a = notification_alert;
		notification_filter f;
		f.rules = notification_rules::parse(QStringLiteral(
		  "loud from Mamma\n"
		  "loud alarm torch app com.door   # the doorbell\n"
		  "loud audible app com.chat\n"
		  "loud quiet app com.bank\n"
		  "hide app com.shop\n"));
		check(f.rules.problems.isEmpty(), QString("read without a problem (%1)").arg(f.rules.problems.join(" | ")));
		check(f.rules.alert == k_notification_alert_highlight && f.rules.alert_line == 0,
		      "no alert line: the highlight's");
		check(f.judge(make("com.chat", "Mamma", "Ring mig", "msg")).alert == k_notification_alert_highlight &&
		          (k_notification_alert_highlight & a::notification_alert_vibrate) &&
		          (k_notification_alert_highlight & a::notification_alert_tone),
		      "a loud one whose rule says nothing is a highlight: the tone, the buzz, the torch, the frame");
		const notification_verdict door = f.judge(make("com.door", "Ding", "Someone is at the door"));
		check(door.act == act::loud && door.alert == (a::notification_alert_tone | a::notification_alert_torch),
		      "a rule's own words decide for it, alarm still the tone's first name, the comment dropped");
		check(f.rules.rules.value(1).tests.size() == 1 && f.rules.rules.value(1).tests.at(0).field == "app",
		      "and are not taken for a test");
		check(f.judge(make("com.chat", "Lisa", "hej")).alert ==
		          (a::notification_alert_chime | a::notification_alert_vibrate),
		      "audible: a normal notification's chime and buzz, no tone, torch or frame");
		check(f.judge(make("com.bank", "Code", "123456")).act == act::loud &&
		          f.judge(make("com.bank", "Code", "123456")).alert == 0,
		      "quiet: loud in the list, nothing on the phone");
		check(f.judge(make("com.shop", "Deals", "x")).alert == 0, "what is not loud does nothing");

		f.rules = notification_rules::parse("alert torch\nalert tone screen # night\nloud from Mamma\n");
		check(f.rules.alert == (a::notification_alert_tone | a::notification_alert_screen) && f.rules.alert_line == 2,
		      "the last alert line is the one, a comment after it dropped");
		check(f.judge(make("com.chat", "Mamma", "x", "msg")).alert == (a::notification_alert_tone | a::notification_alert_screen),
		      "and decides for a rule that says nothing");
		f.mark(make("com.mail", "Boss", "x"), notification_mark::highlight);
		check(f.judge(make("com.mail", "Boss", "y")).alert == (a::notification_alert_tone | a::notification_alert_screen),
		      "and for a highlight");
		f.mark(make("com.mail", "Boss", "x"), notification_mark::audible);
		check(f.marks().size() == 1 && f.marks().first().startsWith("loud audible ") &&
		          f.judge(make("com.mail", "Boss", "y")).alert == k_notification_alert_audible,
		      QString("an audible mark replaces the highlight at its reach (%1)").arg(f.marks().join(" | ")));
		f.mark(make("com.mail", "Boss", "x"), notification_mark::highlight);
		check(f.marks().size() == 1 && !f.marks().first().contains("audible"), "and the other way round");

		const notification_rules bad = notification_rules::parse("alert siren\nalert\nloud siren app x\n");
		check(bad.problems.size() == 3 && bad.problems.value(0).contains("siren") && bad.alert_line == 0 &&
		          bad.alert == k_notification_alert_default,
		      QString("an unknown word or none is said, and the default stands (%1)").arg(bad.problems.join(" | ")));
		int flag = -1;
		check(notification_alert_words(0) == "quiet" && notification_alert_words(7) == "tone torch screen" &&
		          notification_alert_words(k_notification_alert_highlight) == "highlight" &&
		          notification_alert_words(k_notification_alert_audible) == "audible" &&
		          notification_alert_word("Screen", &flag) && flag == a::notification_alert_screen &&
		          notification_alert_word("audible", &flag) && flag == k_notification_alert_audible,
		      QString("the words and back (%1)").arg(notification_alert_words(7)));
	}

	section("groups: a name for what a line matches, the first line deciding");
	{
		notification_filter f;
		f.rules = notification_rules::parse(QStringLiteral(
		  "group \"Deliveries\" app com.post* text shipped\n"
		  "group Shopping app com.shop\n"
		  "group Deliveries app com.dhl\n"
		  "group\n"
		  "hide app com.shop text spam\n"));
		check(f.rules.groups.size() == 3 && f.rules.rules.size() == 1 && f.rules.problems.size() == 1 &&
		          f.rules.problems.value(0).contains("name"),
		      QString("three group lines, one rule, a nameless group said (%1)").arg(f.rules.problems.join(" | ")));
		check(f.rules.group_names() == QStringList({ "Deliveries", "Shopping" }), "each name once, in the file's order");
		check(f.rules.group_of(make("com.postnord", "Parcel", "Your parcel has shipped")) == "Deliveries" &&
		          f.rules.group_of(make("com.dhl", "DHL", "On its way")) == "Deliveries" &&
		          f.rules.group_of(make("com.shop", "Deals", "Shoes")) == "Shopping" &&
		          f.rules.group_of(make("com.chat", "Lisa", "hi")).isEmpty(),
		      "filed by the first line that matches, nothing for what none does");
		check(f.judge(make("com.shop", "Deals", "Shoes")).act == act::leave &&
		          f.judge(make("com.shop", "Deals", "spam spam")).act == act::hide,
		      "a group decides nothing about loud, left or hidden");
		notification_history h;
		h.add(make("com.dhl", "DHL", "On its way"), 1000);
		h.add(make("com.chat", "Lisa", "hi"), 2000);
		const auto found = [&](const char *search) {
			int n = 0;
			const notification_query q = notification_query::parse(QString::fromUtf8(search));
			for (const notification_entry &e : h.entries())
				n += q.matches(e, f);
			return n;
		};
		check(found("group:deliveries") == 1 && found("group:none") == 1 && found("-group:none") == 1,
		      "and searched by group:NAME or group:none");
	}

	section("a number is a variable: one entry, every value kept");
	{
		QTemporaryDir dir;
		const QString path = dir.filePath("h.jsonl");
		notification_history h;
		auto charging = [](const QString &minutes, qint64 when) {
			notification_record n = make("android", "Charging", "Charging (" + minutes + " m until full)");
			n.when_ms = when;
			return n;
		};
		check(h.add(charging("12", 1000), 0) == notification_history::added::added, "the first is an entry");
		check(h.add(charging("5", 2000), 0) == notification_history::added::again &&
		          h.entries().size() == 1,
		      "another number is the same entry again, not a second one");
		check(h.add(charging("2", 2000), 0) == notification_history::added::same,
		      "the same post rewritten is no new notification");
		const notification_entry e = h.entries().first();   // a copy: adding more moves the list
		check(e.times.size() == 2 && e.values.size() == 2 && e.varies(),
		      QString("two times, each with its numbers (%1 values)").arg(e.values.size()));
		check(e.latest().text == "Charging (2 m until full)" && e.record_at(0).text == "Charging (12 m until full)",
		      QString("the newest says the newest (%1), the first its own").arg(e.latest().text));
		notification_filter f;
		check(notification_query::parse("\"12 m\"").matches(e, f) &&
		          !notification_query::parse("\"7 m\"").matches(e, f),
		      "a search finds a value any copy had, and not one none had");
		notification_record talk = make("com.chat", "Mamma", "");
		talk.messages = { { "Mamma", "at 5" } };
		h.add(talk, 0);
		talk.messages = { { "Mamma", "at 6" } };
		h.add(talk, 0);
		check(h.entries().size() == 3, "what a person says is not a variable: two messages, two entries");
		check(h.append(path), "appended");
		notification_history back;
		check(back.load(path) && back.entries().size() == 3 &&
		          back.find(e.id) && back.find(e.id)->latest().text == "Charging (2 m until full)",
		      "read back, the rewritten post's newest numbers with it");
		check(back.save(path), "written whole");
		notification_history again;
		check(again.load(path) && again.find(e.id) && again.find(e.id)->values == e.values,
		      "and read back from the compacted file the same");

		// A history kept before numbers were variables: two entries, by the
		// old ids, fold into one as it loads.
		QFile old(dir.filePath("old.jsonl"));
		old.open(QIODevice::WriteOnly);
		for (const QString &m : { QString("30"), QString("20") }) {
			notification_record r = charging(m, m.toInt());
			old.write(QJsonDocument(QJsonObject{ { "add", r.to_json() }, { "id", "old" + m },
				{ "t", QJsonArray{ double(m.toInt()) } } }).toJson(QJsonDocument::Compact) + '\n');
		}
		old.write(QJsonDocument(QJsonObject{ { "again", "old30" }, { "t", 40.0 } }).toJson(QJsonDocument::Compact) + '\n');
		old.close();
		notification_history folded;
		check(folded.load(old.fileName()) && folded.entries().size() == 1,
		      QString("an old history's near-copies fold into one (%1)").arg(folded.entries().size()));
		const notification_entry &one = folded.entries().value(0);
		check(one.times == QList<qint64>({ 20, 30, 40 }) && one.latest().text == "Charging (30 m until full)" &&
		          one.record_at(0).text == "Charging (20 m until full)",
		      "each time with the numbers its own entry had, the again line's too");
	}

	// The holder, 2026-12-13: "ones with music titles not being detected
	// as such. This is different from messages from a user for example
	// where we absolutely do want to classify them separately".
	section("a status is one notification, its whole text the variable");
	{
		auto song = [](const QString &title, const QString &artist) {
			notification_record n = make("com.music", title, artist, QString(), "playback");
			n.style = "MediaStyle";
			return n;
		};
		notification_history h;
		h.add(song("Blue Monday", "New Order"), 1000);
		h.add(song("Teardrop", "Massive Attack"), 2000);
		h.add(song("Blue Monday", "New Order"), 3000);
		check(h.entries().size() == 1, QString("three songs, one entry (%1)").arg(h.entries().size()));
		const notification_entry e = h.entries().first();
		check(e.times.size() == 3 && e.varies(), "each time kept, and it varies");
		check(e.record_at(1).title == "Teardrop" && e.record_at(1).text == "Massive Attack" &&
		          e.latest().title == "Blue Monday",
		      "each copy says its own song");
		const notification_filter f;
		check(notification_query::parse("teardrop").matches(e, f), "and a search finds any of them");

		notification_record ride = make("com.maps", "Turn left", "onto Storgatan", "navigation");
		notification_record ride2 = make("com.maps", "Keep right", "towards E4", "navigation");
		notification_record dl = make("com.files", "film.mkv", "Downloading", "progress");
		notification_record dl2 = make("com.files", "song.flac", "Downloading", "progress");
		h.add(ride, 4000);
		h.add(ride2, 5000);
		h.add(dl, 6000);
		h.add(dl2, 7000);
		check(h.entries().size() == 3, "a route's turns and a download's files are statuses too, by category");

		notification_record a = make("com.chat", "Lisa", "are you coming", "msg");
		notification_record b = make("com.chat", "Anna", "lunch?", "msg");
		notification_record c = make("com.chat", "Lisa", "on my way");
		c.messages << notification_record::message{ "Lisa", "on my way" };
		c.category = "transport";   // even claiming to be one
		h.add(a, 8000);
		h.add(b, 9000);
		h.add(c, 10000);
		check(h.entries().size() == 6 && !c.is_status(), "what a person sent is each its own, never a status");
		notification_record shop = make("com.shop", "Shoes 40% off", "today only");
		check(!shop.is_status(), "and news with no status kind is not one either");

		// Saved and read back, and a history from before folding as it loads.
		const QString dir = QDir::tempPath() + QString("/hydra-status-%1").arg(QCoreApplication::applicationPid());
		QDir().mkpath(dir);
		const QString path = dir + "/history.jsonl";
		QString why;
		check(h.save(path, &why), "saved");
		notification_history back;
		check(back.load(path, &why) && back.entries().size() == 6 && back.find(e.id) &&
		          back.find(e.id)->record_at(1).title == "Teardrop",
		      "read back, each song where it was");
		{
			QFile old(path);
			old.open(QIODevice::WriteOnly | QIODevice::Truncate);
			int k = 0;
			for (const auto &s : { song("One", "U2"), song("Two 2", "Band 4") }) {
				QJsonObject o{ { "add", s.to_json() }, { "id", QString("old%1").arg(k) },
					           { "t", QJsonArray{ double(1000 * (k + 1)) } } };
				if (k == 1)
					o.insert("v", QJsonArray{ QJsonArray{ "2", "4" } });   // numbers, as before
				old.write(QJsonDocument(o).toJson(QJsonDocument::Compact) + "\n");
				++k;
			}
			old.write(QJsonDocument(QJsonObject{ { "again", "old1" }, { "t", 5000.0 }, { "v", QJsonArray{ "2", "4" } } })
			            .toJson(QJsonDocument::Compact) + "\n");
		}
		notification_history folded;
		check(folded.load(path, &why) && folded.entries().size() == 1 && folded.entries().first().times.size() == 3,
		      QString("an old history's songs fold into one as it loads (%1)").arg(folded.entries().size()));
		check(folded.entries().size() == 1 && folded.entries().first().record_at(1).title == "Two 2" &&
		          folded.entries().first().record_at(2).title == "Two 2" &&
		          folded.entries().first().record_at(0).title == "One",
		      "its old number lists not read as titles");
		QFile::remove(path);
		check(QDir().rmdir(dir), "and nothing is left behind");
	}

	section("Varies: the person says a kind is one notification");
	{
		QTemporaryDir dir;
		notification_store store(dir.path());
		QString why;
		check(store.load(&why), "an empty store loads");
		const notification_record a = make("com.weather", "Cloudy", "light winds", QString(), "now");
		const notification_record b = make("com.weather", "Sunny", "clear skies", QString(), "now");
		const notification_record m = make("com.weather", "Lisa", "rain later?", "msg", "now");
		store.history.add(a, 1000);
		store.history.add(b, 2000);
		store.history.add(m, 3000);
		check(store.history.entries().size() == 3 && !a.is_status(), "words alone: three, none a status");
		notification_apply_mark(store.filter, a, "varies", "channel");
		check(store.save_state(&why) && store.retake_ids(&why), "marked Varies, the ids taken again");
		check(store.history.entries().size() == 2 && store.history.find(store.history.id_of(a)) &&
		          store.history.find(store.history.id_of(a))->times.size() == 2 &&
		          store.history.find(store.history.id_of(a))->record_at(1).title == "Sunny",
		      QString("the weather is one notification, each copy its words (%1 entries)")
		        .arg(store.history.entries().size()));
		check(store.history.id_of(m) == notification_history::content_id(m), "what a person sent is still its own");
		store.history.add(make("com.weather", "Fog", "low visibility", QString(), "now"), 4000);
		check(store.history.entries().size() == 2, "and a new copy joins it");
		bool ok = false;
		store.settle(false, &why, &ok);
		notification_store again(dir.path());
		check(again.load(&why) && again.history.entries().size() == 2, "another store reads it so");
		notification_apply_mark(again.filter, a, "unmark", QString());
		check(again.save_state(&why) && again.retake_ids(&why) && again.history.entries().size() == 4,
		      QString("Unmark parts it again, each copy its own (%1)").arg(again.history.entries().size()));
	}

	section("the app's name as the launcher shows it");
	{
		notification_record n = make("com.google.android.gm", "Anna", "Lunch?", "email");
		n.app = "Gmail";
		const notification_record back = notification_record::from_json(n.to_json());
		check(back.app == "Gmail", "kept with the record");
		check(notification_record::from_json(make("com.x", "a", "b").to_json()).app.isEmpty() &&
		          !make("com.x", "a", "b").to_json().contains("app"),
		      "and not written where none came");
		notification_history h;
		h.add(n, 0);
		const notification_filter f;
		check(notification_query::parse("app:gmail").matches(h.entries().first(), f) &&
		          notification_query::parse("gmail").matches(h.entries().first(), f),
		      "app: and a bare word find it by its name as well as its package");
	}

	section("noise: moved away, judged as before");
	{
		notification_filter f;
		const notification_record sale = make("com.shop", "Deals", "Shoes", "promo", "promotions");
		const notification_record order = make("com.shop", "Order", "Shipped", "status", "orders");
		notification_record player = make("com.music", "Now playing", "A song");
		player.ongoing = true;
		check(!f.is_noise(sale) && f.is_noise(player), "nothing is noise at first, but what is ongoing");
		const notification_verdict before = f.judge(sale);
		check(notification_apply_mark(f, sale, "noise", "channel"), "noise is a mark's word");
		check(f.is_noise(sale) && !f.is_noise(order), "a channel marked noise is noise; another channel not");
		check(f.judge(sale).act == before.act && f.judge(sale).reason == before.reason,
		      "and its verdict is what it was: noise classifies nothing");
		check(f.noise().size() == 1 && f.marks().isEmpty(), "it is no highlight or ban");
		notification_filter g;
		g.from_json(f.to_json());
		check(g.is_noise(sale) && g.noise() == f.noise(), "saved and read back");
		notification_entry e{ sale, "x", { 1 }, {}, 0 };
		check(notification_query::parse("is:noise").matches(e, g), "is:noise finds it");
		notification_apply_mark(g, sale, "not-noise", QString());
		check(!g.is_noise(sale) && g.noise().isEmpty(), "Not noise takes back what reaches it");
		notification_apply_mark(g, player, "not-noise", QString());
		check(g.is_noise(player), "an ongoing one stays noise");
	}

	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
