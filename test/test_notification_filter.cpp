// The notification filter's core (project.md, #notification-filter): the
// reading of what a phone prints, the person's rules, and what is learned.
// The dumps are real: `cmd notification post` on an API 33 emulator, then
// `dumpsys notification --noredact` and without it (2026-12-10), cut to the
// records posted. The messaging record is listed twice in the fixture, which
// a key read once must survive.
#include "notification_filter.h"

#include <QCoreApplication>
#include <QFile>
#include <QDateTime>
#include <QFileInfo>
#include <cstdio>

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const QString &w) {
	if (ok) { ++g_pass; std::printf("  ok    %s\n", qPrintable(w)); }
	else    { ++g_fail; std::printf("  FAIL  %s\n", qPrintable(w)); }
}
static void section(const char *n) { std::printf("\n== %s ==\n", n); }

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
		check(notification_record::from_json(big).text.size() == 4000,
		       "a text another app wrote is cut to a bound at the door");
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
		check(v.act == act::hide && v.reason.startsWith("weakened:") && v.reason.contains("com.game"),
		       QString("weakened four times, the game's promotions are hidden (%1)").arg(v.reason));
		check(f.judge(friend_msg).act == act::leave, "a friend's message is not");
		check(f.judge(friend_msg).rank > v.rank, "and ranks above it");

		for (int i = 0; i < 4; ++i)
			f.mark(make("com.game", "Your build", QString("Building finished in %1 min").arg(i + 2), "status"),
			       notification_mark::strengthen);
		const notification_verdict built = f.judge(make("com.game", "Your build", "Building finished in 9 min", "status"));
		check(built.act == act::leave && built.reason.startsWith("strengthened"),
		       QString("strengthened, one kind from that app is kept, though the app was weakened (%1)")
		         .arg(built.reason));

		notification_filter rules_win = f;
		rules_win.rules = notification_rules::parse(QStringLiteral("leave app com.game\n"));
		check(rules_win.judge(promo).act == act::leave && rules_win.judge(promo).reason.contains("line 1"),
		       "a rule that keeps it overrides a weakening");

		notification_filter again;
		again.from_json(f.to_json());
		check(again.judge(promo).act == act::hide, "what was learned survives a save");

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
		check(notification_filter::scope_of(lisa) == "app \"com.chat\" from \"Lisa\"" &&
		          notification_filter::scope_of(sale) == "app \"com.shop\" channel \"com.shop/promotions\"",
		       "the narrowest reach: the sender, else the channel");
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
		check(h.add(a, 1) && h.add(b, 2) && h.add(c, 3) && !h.add(a, 4),
		       "each kept once: the same notification again is not a second entry");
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
		check(found("after:2026-12-10") == "Deals,Lisa" && found("before:2026-12-10") == "Mamma",
		       "by the day it was posted");
		const notification_query bad = notification_query::parse("is:maybe after:yesterday");
		check(bad.problems.size() == 2, QString("what cannot be searched is said (%1)").arg(bad.problems.join(" | ")));

		notification_history back;
		back.from_json(h.to_json());
		check(back.entries().size() == 3 && back.find(h.entries().at(1).id) &&
		          back.find(h.entries().at(1).id)->record.title == "Deals",
		       "the history survives a save, each under its id");
	}

	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
