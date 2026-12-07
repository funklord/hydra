// The "something got through here" log: what it keeps and what a round trip
// through disk does to it.
#include "ad_probe.h"
#include "annoyance_log.h"
#include "filter_signals.h"
#include "request_filter.h"
#include "annoyed_dialog.h"
#include "reading_log.h"
#include "readings_dialog.h"
#include "channel_rules.h"
#include "model_tally.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QLineEdit>
#include <QTemporaryDir>
#include <QTimer>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJSEngine>
#include <QListWidget>
#include <QLabel>
#include <QPushButton>
#include <QTreeWidget>
#include <cstdio>

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const QString &w) {
	if (ok) { ++g_pass; std::printf("  ok    %s\n", qPrintable(w)); }
	else    { ++g_fail; std::printf("  FAIL  %s\n", qPrintable(w)); }
}
static void section(const char *n) { std::printf("\n== %s ==\n", n); }

static annoyance_report make(const QString &host, const QStringList &suspects) {
	annoyance_report r;
	r.host = host;
	r.page = "https://" + host + "/watch?v=1";
	r.when = QDateTime::fromString("2026-08-04T17:30:00", Qt::ISODate);
	r.suspects = suspects;
	// Carried on every made-up report, so the round trip below proves the field
	// survives disk rather than merely existing in memory.
	r.capabilities = QStringList{ "17:30:01  Camera: allow",
	                               "17:29:58  Microphone: block" };
	r.patches = QStringList{ "17:30:02  www.a.test: 10 ran (set-constant x4), "
	                          "0 failed, 2431 for other sites" };
	r.detected = QStringList{ "player: youtube player #movie_player says it is "
	                           "in an ad (ad-showing)" };
	r.refused = QStringList{ "https://static.doubleclick.net/instream/ad_status.js" };
	r.tells = QStringList{ "youtube: the \"Ad blockers are not allowed\" wall is up" };
	r.observed = 42;
	return r;
}

int main(int argc, char **argv) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	QApplication app(argc, argv);

	// **Where a finding came from**, said in it: an ad is usually served in a
	// frame of its own, and the model is told which frame, not only that the
	// top document holds one.
	section("a frame's findings say which frame they came from");
	{
		ad_probe::findings top, inner, all;
		top.frames   << "frame from ads.example at iframe, 300x250";
		inner.labels << "\"Advertisement\" shown at div.ad";
		ad_probe::add(&all, top, "news.example", true);
		ad_probe::add(&all, inner, "ads.example", false);
		check(all.frames == QStringList{ "frame from ads.example at iframe, 300x250" },
		      "the top document's findings are as they were");
		const QString named = "in a frame from ads.example: \"Advertisement\" "
		                      "shown at div.ad";
		check(all.labels == QStringList{ named },
		      QString("and a frame's are named for it (%1)").arg(all.labels.join(" | ")));
		ad_probe::findings unnamed;
		ad_probe::add(&unnamed, inner, QString(), false);
		check(unnamed.labels.value(0).startsWith("in a frame from an unnamed origin: "),
		      "a frame with no host says so rather than naming nothing");
	}

	section("filing a report");
	{
		annoyance_log log;
		check(log.is_empty(), "a fresh log has nothing in it");
		log.add(make("a.test", { "https://ads.example/x?a=1" }));
		log.add(make("b.test", {}));
		log.add(make("a.test", { "https://ads.example/y" }));
		check(log.count_for("a.test") == 2, "reports are counted per site");
		check(log.count_for("b.test") == 1, "and do not leak between sites");
		check(log.count_for("never.test") == 0, "a site nobody filed against has none");
		check(log.for_host("a.test").size() == 2, "and can be read back per site");
	}

	section("what came of it, recorded after the fact");
	{
		// The outcome is known only once a dialog has been answered, and the
		// person may dismiss it. A report filed is worth keeping either way, so
		// the outcome is set separately rather than being part of filing.
		annoyance_log log;
		log.add(make("a.test", {}));
		log.add(make("a.test", {}));
		log.set_outcome("a.test", "zapped");
		const auto rs = log.for_host("a.test");
		check(rs.size() == 2 && rs.last().outcome == "zapped",
		      "the outcome lands on the most recent report for that site");
		check(rs.first().outcome.isEmpty(),
		      "and not on the earlier one, which stands as filed");
		// **`check(true)` tested that this did not crash and nothing else.**
		// "Does nothing" has two halves and neither was asserted: that no
		// phantom record appears for a host nobody filed against, and that
		// the sites which do have records are left alone.
		const int before = log.all().size();
		log.set_outcome("nobody.test", "zapped");
		check(log.for_host("nobody.test").isEmpty(),
		      "an outcome for a site with no reports invents no record");
		check(log.all().size() == before,
		      QString("and touches nothing else (%1, was %2)")
		          .arg(log.all().size()).arg(before));
	}

	section("a round trip through disk");
	{
		const QString path = QDir::temp().filePath("hydra-annoyance-test.ini");
		QFile::remove(path);

		annoyance_log log;
		// **A URL with commas in it**, which is the case that decides whether
		// the list is stored as a list or as a string somebody joined. Real
		// analytics addresses are full of them.
		const QStringList tricky = {
			"https://ads.example/px?tag_exp=1~2~3&list=a,b,c&x=1",
			"https://beacon.example/e?d=%7B%22a%22:1%7D,%22b%22",
		};
		log.add(make("a.test", tricky));
		log.set_outcome("a.test", "evolved");
		check(log.save(path), "it saves");

		annoyance_log back;
		check(back.load(path), "and loads");
		check(back.count_for("a.test") == 1, "with the report still there");
		const annoyance_report r = back.for_host("a.test").first();
		check(r.suspects == tricky,
		      QString("and addresses with commas survive intact (%1)")
		          .arg(r.suspects.size()));
		check(r.page == "https://a.test/watch?v=1", "the page address survives");
		check(r.observed == 42, "and how much traffic the page had made");
		check(r.outcome == "evolved", "and what came of it");
		check(r.capabilities.size() == 2 &&
		        r.capabilities.first().contains("Camera: allow"),
		      "and the capability evidence survives the file — the half of a "
		      "report that explains a page insisting it has no camera");
		check(r.detected.size() == 1 &&
		        r.detected.first().contains("ad-showing"),
		      "and what the page showed when the button was pressed");
		check(r.patches.size() == 1 && r.patches.first().contains("10 ran"),
		      "and what the page patches did -- the evidence for an ad from "
		      "the site's own host");
		check(r.refused.size() == 1 && r.refused.first().contains("ad_status"),
		      "and what this browser refused on the page");
		check(r.tells.size() == 1 && r.tells.first().contains("wall is up"),
		      "and what the page could see of it");
		check(r.when.isValid(), "and when it was filed");

		// Shrinking must not leave a tail: an array rewritten shorter used to
		// be the classic way to read back a record that was deleted.
		annoyance_log fewer;
		fewer.add(make("c.test", {}));
		check(fewer.save(path), "a shorter log saves over a longer one");
		annoyance_log after;
		check(after.load(path), "and loads");
		check(after.count_for("a.test") == 0 && after.count_for("c.test") == 1,
		      "leaving no trace of the reports that were removed");

		QFile::remove(path);
	}

	// The second kind of evidence a report carries, and the one that answers a
	// complaint the network half cannot: "it says I have no camera" produces no
	// ad-shaped request at all.
	section("capabilities a page asked for");
	{
		filter_signals sig;
		sig.note_capability("meet.test", "Camera", "https://meet.test/call", "allow");
		sig.note_capability("meet.test", "Microphone", "https://meet.test/call", "allow");
		// An embedded frame asking on the page's behalf, which is the case
		// worth being able to see: the rule was written about one host and the
		// asking was done by another.
		sig.note_capability("meet.test", "Camera", "https://sdk.other.test/f", "block");

		const QStringList caps = sig.capabilities_for("meet.test");
		check(caps.size() == 3, QString("all three are kept (%1)").arg(caps.size()));
		check(caps.first().contains("Camera") && caps.first().contains("block"),
		      "most recent first, so a page asking in a loop cannot push the "
		      "interesting first attempt off the end");
		check(caps.first().contains("asked by sdk.other.test"),
		      "and a frame that is not the site is named, because being granted "
		      "a camera the page never asked for is the interesting failure");
		check(!caps.at(1).contains("asked by"),
		      "while the site asking about itself does not repeat its own name");

		check(sig.capabilities_for("elsewhere.test").isEmpty(),
		      "and it is per site, like every other signal here");

		// Clearing a site has to forget these too, or "clear" is a lie about
		// the most sensitive thing in the record.
		sig.clear_site("meet.test");
		check(sig.capabilities_for("meet.test").isEmpty(),
		      "forgetting a site forgets what it asked for");
	}

	// A snapshot of one moment, so the latest replaces the last rather than
	// piling up, and forgetting the site takes it with the rest.
	section("what a page showed is kept as the latest, and forgotten with it");
	{
		filter_signals sig;
		sig.note_detected("v.test", { "player: one" });
		sig.note_detected("v.test", { "element: two", "label: three" });
		check(sig.detected_for("v.test") ==
		          QStringList({ "element: two", "label: three" }),
		       QString("the second replaces the first (%1)")
		           .arg(sig.detected_for("v.test").join(" | ")));
		sig.note_detected("v.test", {});
		check(sig.detected_for("v.test").isEmpty(),
		       "and a clean look clears it, rather than keeping a stale ad");
		sig.note_detected("v.test", { "player: again" });
		sig.clear_site("v.test");
		check(sig.detected_for("v.test").isEmpty(),
		       "and forgetting the site forgets it");
	}

	section("forgetting, which has to work or this should not exist");
	{
		annoyance_log log;
		log.add(make("a.test", {}));
		log.add(make("b.test", {}));
		log.clear_host("a.test");
		check(log.count_for("a.test") == 0, "a site can be forgotten");
		check(log.count_for("b.test") == 1, "without taking the others with it");
		log.clear_all();
		check(log.is_empty(), "and the whole record can be dropped at once");
	}

	section("a log that was never written");
	{
		annoyance_log log;
		check(!log.load(QDir::temp().filePath("hydra-no-such-annoyance.ini")),
		      "loading a file that does not exist says so");
		check(log.is_empty(), "and leaves nothing behind");
	}

	section("collapsing a suspect list into something readable");
	{
		// **Real addresses, from the kisskh capture.** The three analytics calls
		// are the case this exists for, and they are not as similar as they look:
		// their query strings carry 41, 42 and 44 *different keys*. An earlier
		// version grouped by `site_extractor::shape_of`, which keeps query keys,
		// so it saw three shapes and collapsed nothing at all.
		const QStringList suspects = {
			"https://region1.analytics.google.com/g/collect?v=2&tid=G-R3CRN9FY5Q"
			"&gtm=45je67u0&_p=1785782589217&_gaz=1&gcd=13l3l3l2l1l1&npa=1",
			"https://region1.analytics.google.com/g/collect?v=2&tid=G-R3CRN9FY5Q"
			"&gtm=45je67u0&_p=1785782589217&gcd=13l3l3l2l1l1&npa=1&ibt=1",
			"https://region1.analytics.google.com/g/collect?v=2&tid=G-R3CRN9FY5Q"
			"&gtm=45je67u0&_p=1785782589217&gcd=13l3l3l2l1l1&npa=1&ibt=1&ngs=1",
			"https://static.cloudflareinsights.com/beacon.min.js/"
			"v4513226cdae34746b4dedf0b4dfa099e1781791509496",
			"https://www.google.se/ads/ga-audiences?v=1&t=sr&tid=G-R3CRN9FY5Q",
		};
		const auto groups = annoyed_dialog::collapse_by_shape(suspects);
		check(groups.size() == 3,
		      QString("five addresses read as three endpoints (%1)")
		          .arg(groups.size()));
		if (groups.size() == 3) {
			check(groups[0].count == 3,
			      QString("the analytics endpoint stands for its three calls (%1)")
			          .arg(groups[0].count));
			check(groups[1].count == 1 && groups[2].count == 1,
			      "and the other two stand for themselves");
			check(groups[0].url.contains("g/collect"),
			      "the row shows the first address seen, not a reconstruction");
		}

		// The path-token case, which is why the query is dropped *and*
		// `shape_of` is still asked about the rest: two beacons whose payload is
		// in the path, not the query.
		const auto beacons = annoyed_dialog::collapse_by_shape({
			"https://static.cloudflareinsights.com/beacon.min.js/"
			"v4513226cdae34746b4dedf0b4dfa099e1781791509496",
			"https://static.cloudflareinsights.com/beacon.min.js/"
			"v9922117bbcf01122a9ffe1234567890abcdef1234567890",
		});
		check(beacons.size() == 1 && beacons[0].count == 2,
		      QString("two beacons differing only by a path token fold together (%1)")
		          .arg(beacons.size()));

		// Order is first-seen, so the list does not reshuffle itself between
		// reports of the same page.
		const auto order = annoyed_dialog::collapse_by_shape(
		    { "https://b.test/two", "https://a.test/one", "https://b.test/two" });
		check(order.size() == 2 && order[0].url.contains("b.test"),
		      "groups keep the order their shapes first appeared in");

		check(annoyed_dialog::collapse_by_shape({}).isEmpty(),
		      "and nothing collapses to nothing");
	}

	// **A log that could not be read must not present itself as an empty
	// one**, and the order of the first two statements used to guarantee it
	// did. `m_reports.clear()` ran before the file was even looked for, so
	// every failure emptied the log and then said so -- and the caller,
	// dropping the answer, was left with an empty store pointed at a file it
	// had never read. The next save wrote that back.
	// **A pre-roll, as the button sees it**: no ad-shaped request, and the
	// page patches' report. The tool that can propose a page patch used to be
	// disabled here, because it needed a suspect.
	section("an ad from the site's own host can still be taken to the model");
	{
		annoyance_report r = make("www.a.test", {});
		annoyed_dialog with(r);
		auto *patches = with.findChild<QListWidget *>("patches");
		check(patches && patches->count() == 1,
		       "the patch report is shown");
		QPushButton *evo = nullptr;
		for (QPushButton *b : with.findChildren<QPushButton *>())
			if (b->text().contains("Filter Rules"))
				evo = b;
		check(evo && evo->isEnabled(),
		       "and Propose Filter Rules is offered on it alone");
		auto *sus = with.findChild<QListWidget *>("suspects");
		auto *note = sus ? sus->viewport()->findChild<QLabel *>() : nullptr;
		check(sus && sus->count() == 0 && note &&
		          note->text().contains("own host") && note->wordWrap(),
		       QString("and the empty list says what that likely means, "
		               "wrapped in the list rather than as a row (%1)")
		           .arg(note ? note->text().left(40) : "none"));

		auto *seen = with.findChild<QListWidget *>("detected");
		check(seen && seen->count() == 1 &&
		          seen->item(0)->text().startsWith("player: "),
		       "and what the page showed is listed");

		// What the page showed is evidence enough on its own: a pre-roll
		// on a page whose patches never reported is still worth asking about.
		annoyance_report only_seen = r;
		only_seen.patches.clear();
		annoyed_dialog seen_only(only_seen);
		QPushButton *offer = nullptr;
		for (QPushButton *b : seen_only.findChildren<QPushButton *>())
			if (b->text().contains("Filter Rules"))
				offer = b;
		check(offer && offer->isEnabled(),
		       "and Propose Filter Rules is offered on that alone");

		r.patches.clear();
		r.detected.clear();
		annoyed_dialog without(r);
		QPushButton *none = nullptr;
		for (QPushButton *b : without.findChildren<QPushButton *>())
			if (b->text().contains("Filter Rules"))
				none = b;
		check(!without.findChild<QListWidget *>("patches") && none &&
		          !none->isEnabled(),
		       "with neither kind of evidence there is no list and no offer");
	}

	// The Recent Readings window: what was read, after the status line.
	section("past readings are listed, newest first, with why in the tooltip");
	{
		reading_log log;
		readings_dialog empty(&log, nullptr);
		auto *list = empty.findChild<QTreeWidget *>("readings");
		auto *hint = list ? list->viewport()->findChild<QLabel *>() : nullptr;
		check(list && list->topLevelItemCount() == 0 && hint &&
		          hint->text().contains("Find Media"),
		       "with nothing read, it says how to read something, in the "
		       "list rather than as a row the Title column elides");
		auto *clear = empty.findChild<QPushButton *>("clear_readings");
		check(clear && !clear->isEnabled(),
		       "and Clear All is off with nothing to clear");

		reading_record a;
		a.when = QDateTime::currentDateTimeUtc();
		a.page = "https://www.youtube.com/watch?v=one";
		a.kind = "music";
		a.artist = "Groovix";
		a.title = "First";
		a.model = "Ollama qwen2.5-coder:14b";
		a.file_name = "first";
		a.is_set = true;
		log.add(a);
		reading_record b = a;
		b.title = "Second";
		b.file_name = "second";
		b.rejected = { "artist: \"X\" is not in the metadata" };
		log.add(b);
		readings_dialog full(&log, nullptr);
		list = full.findChild<QTreeWidget *>("readings");
		check(list && list->topLevelItemCount() == 2 &&
		          list->topLevelItem(0)->text(3) == "Second" &&
		          list->topLevelItem(1)->text(1) == "music (set)",
		       "newest first, a set marked as one");
		check(list->topLevelItem(0)->text(5) == "1 not kept" &&
		          list->topLevelItem(0)->toolTip(0).contains("saved as second") &&
		          list->topLevelItem(0)->toolTip(0).contains("is not in the metadata"),
		       "and each row says what its checks found, and why, in full");
	}

	// **A correction teaches the channel.** The holder's case: the artist is
	// in the title, and the reading took the uploader.
	section("a correction is learned as a rule for the channel");
	{
		const QString vt = "Daft Punk - Around the World (Official Video)";
		channel_rule r = channel_rules::infer("SomeUploads", vt, "SomeUploads",
		                                      "Daft Punk", "Around the World",
		                                      "music", "music");
		check(r.artist == channel_rule::artist_source::before &&
		      r.title == channel_rule::title_source::after && r.separator == " - " &&
		      r.kind.isEmpty(),
		      QString("artist before \" - \", track after it (%1)").arg(r.describe()));
		QString artist = "SomeUploads", title = "whatever", kind = "music", why;
		const bool applied = channel_rules::apply(r, "Justice - D.A.N.C.E. [HD]",
		                                          "SomeUploads", &artist, &title,
		                                          &kind, &why);
		check(applied && artist == "Justice" && title == "D.A.N.C.E.",
		      QString("and applied to the channel's next title, tags dropped (%1, %2)")
		          .arg(artist, title));
		artist = "kept";
		title  = "kept";
		const bool split = channel_rules::apply(r, "A title with no separator",
		                                        "SomeUploads", &artist, &title,
		                                        &kind, &why);
		check(!split && artist == "kept" && why.contains("\" - \""),
		      QString("a title it cannot split is read as usual, and says why (%1)")
		          .arg(why));

		const channel_rule up = channel_rules::infer("Groovix", "CLASSIC DISCO FUNK",
		                                             "Groovix", "Groovix",
		                                             "CLASSIC DISCO FUNK", "music",
		                                             "misc");
		check(up.artist == channel_rule::artist_source::uploader &&
		      up.title == channel_rule::title_source::whole && up.kind == "music",
		      QString("the uploader as artist, the whole title, and a kind (%1)")
		          .arg(up.describe()));
		check(channel_rules::infer("C", "Track - Artist", "C", "Artist", "Track",
		                           "music", "music").artist ==
		          channel_rule::artist_source::after,
		      "and an artist after the separator");

		QTemporaryDir tmp;
		channel_rules rules;
		rules.set(r);
		rules.set(up);
		check(rules.save(tmp.filePath("rules.ini")), "the rules save");
		channel_rules again;
		check(again.load(tmp.filePath("rules.ini")) && again.size() == 2 &&
		      again.find("SomeUploads") &&
		      again.find("SomeUploads")->separator == " - " &&
		      again.find("Groovix")->kind == "music",
		      "and survive a restart");

		// The window: Correct, with the rule said before it is kept.
		reading_log log;
		reading_record rec;
		rec.when        = QDateTime::currentDateTimeUtc();
		rec.page        = "https://www.youtube.com/watch?v=x";
		rec.channel     = "SomeUploads";
		rec.uploader    = "SomeUploads";
		rec.kind        = "music";
		rec.artist      = "SomeUploads";
		rec.title       = "Daft Punk - Around the World";
		rec.video_title = vt;
		rec.model       = "Ollama test";
		rec.from_model  = { "kind", "artist", "title" };
		log.add(rec);
		channel_rules kept;
		readings_dialog dlg(&log, &kept);
		auto *list = dlg.findChild<QTreeWidget *>("readings");
		list->setCurrentItem(list->topLevelItem(0));
		auto *button = dlg.findChild<QPushButton *>("correct_reading");
		check(button && button->isEnabled(), "Correct is offered on a reading");
		QString offered, before_edit;
		bool ticked_before = true;
		QTimer::singleShot(0, [&] {
			for (QWidget *t : QApplication::topLevelWidgets()) {
				if (t->objectName() != "correct_dialog" || !t->isVisible())
					continue;
				auto *remember = t->findChild<QCheckBox *>("correct_remember");
				ticked_before = remember->isChecked();
				before_edit   = remember->text();
				t->findChild<QLineEdit *>("correct_artist")->setText("Daft Punk");
				t->findChild<QLineEdit *>("correct_title")->setText("Around the World");
				offered = remember->text();
				t->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
			}
		});
		bool saved = false;
		QString counted_model;
		QStringList counted;
		QObject::connect(&dlg, &readings_dialog::corrected,
		                 [&](const QString &model, const QStringList &overruled) {
			saved         = true;
			counted_model = model;
			counted       = overruled;
		});
		button->click();
		check(!ticked_before, QString("nothing is ticked before an edit (%1)").arg(before_edit));
		check(offered.contains("Remember for SomeUploads") && offered.contains("before \" - \""),
		      QString("the rule is said while editing (%1)").arg(offered));
		check(saved && log.all().first().artist == "Daft Punk" &&
		      log.all().first().title == "Around the World" &&
		      log.all().first().rule == "your correction",
		      "the reading is corrected, and says so");
		check(kept.find("SomeUploads") &&
		      kept.find("SomeUploads")->artist == channel_rule::artist_source::before,
		      "and the channel's rule is kept");
		check(list->topLevelItem(0)->text(4).contains("your correction"),
		      "the row shows it was corrected");
		check(counted_model == "Ollama test" &&
		      counted == QStringList({ "artist", "title" }),
		      QString("the model's changed answers are counted against it, not "
		               "its unchanged kind (%1)").arg(counted.join(", ")));

		// Corrected again: those answers were already counted.
		QTimer::singleShot(0, [&] {
			for (QWidget *t : QApplication::topLevelWidgets())
				if (t->objectName() == "correct_dialog" && t->isVisible()) {
					t->findChild<QLineEdit *>("correct_artist")->setText("Daft Punk!");
					t->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
				}
		});
		list->setCurrentItem(list->topLevelItem(0));
		button->click();
		check(counted.isEmpty(), "and a second correction does not count them again");

		model_tally tally;
		for (int i = 0; i < 4; ++i)
			tally.record("m", "artist", true);
		tally.overrule("m", "artist");
		check(tally.of("m", "artist").answered == 4 &&
		      tally.of("m", "artist").rejected == 1,
		      "the tally turns a kept answer into a rejected one, adding none");
		tally.overrule("m", "nothing");
		check(tally.of("m", "nothing").answered == 0,
		      "and overrules nothing it never counted");
	}

	section("the page through UnWall");
	{
		// The holder's own address, the one unwall.app showed (2026-12-07).
		const QUrl medium("https://medium.com/@ayazalipsychologist/why-do-avoidant-people-say-"
		                  "lets-just-be-friends-when-you-wanted-so-much-more-2ba1def57852");
		check(annoyed_dialog::unwall_url(medium).toString() ==
		        "https://unwall.app/medium.com/@ayazalipsychologist/why-do-avoidant-people-say-"
		        "lets-just-be-friends-when-you-wanted-so-much-more-2ba1def57852",
		      "host and path after the service's own address: " +
		        annoyed_dialog::unwall_url(medium).toString());
		const QString encoded = QString::fromLatin1(
		  annoyed_dialog::unwall_url(QUrl("http://news.example/a%20b?id=7&x=y#top")).toEncoded());
		check(encoded == "https://unwall.app/news.example/a%20b?id=7&x=y",
		      "the query kept, the fragment not, the encoding as it was: " + encoded);
		check(!annoyed_dialog::unwall_url(QUrl("file:///home/x.html")).isValid() &&
		        !annoyed_dialog::unwall_url(QUrl("about:blank")).isValid() &&
		        !annoyed_dialog::unwall_url(QUrl()).isValid(),
		      "and nothing for a file, about:blank or no page");
		check(annoyed_dialog::name_of(annoyed_dialog::action::unwall) == "unwall",
		      "the choice is recorded by name");
	}

	section("a log that will not parse is left alone");
	{
		const QString dir = QDir::temp().filePath("hydra-annoyance-garbage");
		QDir(dir).removeRecursively();
		QDir().mkpath(dir);

		annoyance_report r;
		r.host = "example.com";
		r.page = "https://example.com/";
		annoyance_log log;
		log.add(r);
		const QString good = dir + "/good.ini";
		check(log.save(good), "a log with a report writes");
		check(log.all().size() == 1, "and holds it");

		// **Plain prose, chosen by measurement rather than by guess.** The
		// first draft used binary NULs, on the assumption that the more
		// damaged a file looked the more certainly QSettings would reject it.
		// Measured across six inputs, it is the other way round: NULs are
		// tolerated and report NoError, while ordinary text and JSON both
		// give FormatError. A test built on the first would have asserted
		// nothing, because the load would have succeeded.
		const QString bad = dir + "/bad.ini";
		{
			QFile f(bad);
			f.open(QIODevice::WriteOnly);
			f.write("this is not an ini file at all\n");
		}
		check(!log.load(bad), "a file that will not parse is refused");
		check(log.all().size() == 1,
		      QString("and the refusal left the reports alone (%1)")
		          .arg(log.all().size()));

		// The control: a path with no file must still be refused, and that
		// refusal is the ordinary first run rather than a failure.
		check(!log.load(dir + "/not-here.ini"),
		      "a path with no file is still refused");

		// And a real log round-trips, so the checks above are not passing
		// because loading never works.
		annoyance_log back;
		check(back.load(good) && back.all().size() == 1,
		      "while a log that was written reads back");

		QDir(dir).removeRecursively();
	}

	// The YouTube wall comes rarely and only for a signed-in session, so nothing
	// here can raise it. What can be checked is that a report filed with it up
	// reads each thing the cause turns on, from a page shaped like the real one.
	section("a report made with YouTube's wall up says how far recovery got");
	{
		filter_signals sig;
		request_context ctx;
		ctx.site_host    = "www.youtube.com";
		ctx.request_host = "rr4.googlevideo.com";
		ctx.url = QUrl("https://rr4.googlevideo.com/videoplayback?expire=1712345678&ip=192.0.2.7");
		request_decision d;
		d.block = true;
		d.why   = "/videoplayback/$xhr,3p";
		sig.on_request(ctx, d);
		const QString line = sig.refused_for("www.youtube.com").value(0);
		check(line.contains("expire=1712345678"), QString("a refused stream keeps its expire (%1)").arg(line));
		check(line.contains("[/videoplayback/$xhr,3p]"), "and names the rule");
		check(!line.contains("192.0.2.7"), "and leaves the rest of the query out");

		const auto tells_of = [](const QString &page) {
			QJSEngine js;
			js.evaluate("var window = this; var EventTarget = function () {};" + page);
			const QJSValue got = js.evaluate(ad_probe::tells_source());
			return ad_probe::parse_tells(got.toString());
		};
		const QString wall = R"JS(
			var location = { hostname: 'www.youtube.com' };
			var ytcfg = { data_: { LOGGED_IN: true, INNERTUBE_CONTEXT: { client: { userAgent: 'x' } } } };
			var player = {
				getPlayerResponse: function () { return {
					playabilityStatus: { status: 'ERROR', reason: 'Ad blockers are not allowed' },
					playbackTracking: { videostatsPlaybackUrl: { baseUrl: 'https://s/?a=1#reloadxhr' } },
					adSlots: [] }; },
				getStatsForNerds: function () { return { buffer_health_seconds: '0.00 s', resolution: '0x0' }; },
				getProgressState: function () { return { current: 12, duration: 300, loaded: 12 }; } };
			var document = {
				scripts: [ { textContent: 'if ("YOUTUBE_PREMIUM_LOGO" === a) b();' } ],
				querySelectorAll: function () { return []; },
				querySelector: function (q) {
					return q.indexOf('enforcement') >= 0 ? { textContent: '  Ad blockers  ' } : null; },
				getElementById: function (id) { return id === 'movie_player' ? player : null; } };
		)JS";
		const QStringList t = tells_of(wall);
		const QString all = t.join('\n');
		for (const char *want : { "wall is up", "the wall says \"Ad blockers\"",
		                          "signed in: true", "recovery script is in the page",
		                          "playability ERROR: Ad blockers are not allowed",
		                          "recovery reloaded this video",
		                          "current player response carries ads",
		                          "buffer 0.00 s, resolution 0x0",
		                          "at 12 of 300, loaded to 12" })
			check(all.contains(QLatin1String(want)), QString("the report says: %1").arg(want));

		QString bare = wall;
		bare.replace("YOUTUBE_PREMIUM_LOGO", "nothing").replace("#reloadxhr", "");
		const QString without = tells_of(bare).join('\n');
		check(without.contains("recovery script is NOT in the page"),
		      "a page without the recovery script says so");
		check(without.contains("has not reloaded this video"), "and so does a player it never reloaded");

		QString elsewhere = wall;
		elsewhere.replace("www.youtube.com", "news.example");
		check(!tells_of(elsewhere).join('\n').contains("recovery"),
		      "another site's report says nothing of it");
	}

	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
