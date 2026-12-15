// The Messenger window's drawing half, with no page: a conversation of
// thousands of lines as a model, what changes when screenfuls arrive, and
// how much the view measures again (project.md, #messenger-history).
#include "message_store.h"
#include "messenger_cards.h"
#include "messenger_lines.h"
#include "site_time.h"

#include <QHash>
#include <QJsonDocument>
#include <QApplication>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonObject>
#include <QListView>
#include <QScrollBar>
#include <QSignalSpy>
#include <cstdio>

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const QString &w) {
	if (ok) { ++g_pass; std::printf("  ok    %s\n", qPrintable(w)); }
	else    { ++g_fail; std::printf("  FAIL  %s\n", qPrintable(w)); }
}
static void section(const char *n) { std::printf("\n== %s ==\n", n); }

// Line `n` of a long conversation: three a day, two people taking turns in
// runs of a few, every tenth a long one that wraps.
static site_line nth(int n) {
	site_line l;
	l.id = QStringLiteral("mid.%1").arg(n, 6, 10, QLatin1Char('0'));
	l.outgoing = (n / 3) % 2;
	l.sender = l.outgoing ? QStringLiteral("You") : QStringLiteral("Ana Lind");
	l.text = n % 10 ? QStringLiteral("line %1").arg(n)
	                : QStringLiteral("a longer line that wraps over several rows of the bubble, %1 ").arg(n).repeated(4);
	l.when.when = QDateTime(QDate(2024, 1, 1).addDays(n / 3), QTime(9 + n % 3, 0));
	l.when.how = site_time::precision::minute;
	return l;
}

static QList<site_line> span(int from, int to) {
	QList<site_line> out;
	for (int i = from; i < to; ++i)
		out << nth(i);
	return out;
}

int main(int argc, char **argv) {
	QApplication app(argc, argv);

	section("a conversation as rows: days and lines");
	{
		messenger_lines m;
		check(m.set_lines(span(0, 9)) == 12 && m.rowCount() == 12,
		      QString("nine lines over three days make twelve rows (%1)").arg(m.rowCount()));
		check(m.index(0).data(messenger_cards::day_role).toBool() && m.key(0).startsWith("day:"),
		      "a day label first");
		check(m.index(1).data(messenger_cards::run_start_role).toBool() &&
		          m.index(3).data(messenger_cards::run_end_role).toBool(),
		      "a run of one sender's lines opens and closes");
		check(m.flags(m.index(0)) == Qt::NoItemFlags && m.flags(m.index(1)) != Qt::NoItemFlags,
		      "a day is not a line");
	}

	section("screenfuls change only what changed");
	{
		messenger_lines m;
		m.set_lines(span(999, 3998));
		const int rows = m.rowCount();
		check(rows == 2999 + 1000, QString("2999 lines over 1000 days (%1 rows)").arg(rows));
		QSignalSpy reset(&m, &QAbstractItemModel::modelReset);
		QSignalSpy inserted(&m, &QAbstractItemModel::rowsInserted);
		QSignalSpy changed(&m, &QAbstractItemModel::dataChanged);
		check(m.set_lines(span(999, 3998)) == 0 && inserted.isEmpty() && changed.isEmpty(),
		      "the same lines again change nothing");
		// A new line continuing the last run: inserted at the end, and the
		// row before it no longer ends the run.
		const int n = m.set_lines(span(999, 3999));
		check(reset.isEmpty() && !inserted.isEmpty() && n <= 3 && m.rowCount() == rows + 1,
		      QString("a new line is an insert at the bottom, %1 rows touched").arg(n));
		inserted.clear();
		// Older lines arriving above, as scrolling back brings them.
		const int k = m.set_lines(span(699, 3999));
		const bool at_top = !inserted.isEmpty() && inserted.first().at(1).toInt() == 0;
		check(reset.isEmpty() && at_top && m.rowCount() == rows + 1 + 300 + 100,
		      QString("older lines are an insert at the top (%1 rows touched)").arg(k));
		check(m.row_of(nth(999).id) == 400 + 1 && m.key(400 + 1) == nth(999).id,
		      QString("a line is found by its id after the insert (%1)").arg(m.row_of(nth(999).id)));
		// An edited text redraws that line only.
		QList<site_line> edited = span(699, 3999);
		edited[1500].text = QStringLiteral("changed");
		changed.clear();
		inserted.clear();
		check(m.set_lines(edited) == 1 && changed.size() == 1 && inserted.isEmpty(),
		      "an edited line is one row changed");
	}

	section("a call is drawn as one (holder: \"phonecalls look like ordinary text\")");
	{
		using messenger_cards::call_of;
		// The shapes the store holds, the page's parts run together.
		const auto c1 = call_of("Missed video call9:57 PM");
		check(c1.is && c1.missed && c1.video && c1.what == "Missed video call" && c1.detail == "9:57 PM",
		      QString("a missed video call and its clock (%1 | %2)").arg(c1.what, c1.detail));
		const auto c2 = call_of("Hans-Erik called9 mins");
		check(c2.is && !c2.missed && !c2.video && c2.what == "Hans-Erik called" && c2.detail == "9 mins",
		      QString("a call and its length (%1 | %2)").arg(c2.what, c2.detail));
		const auto c3 = call_of("Missed audio call12:04");
		check(c3.is && c3.missed && c3.detail == "12:04", "a 24-hour clock");
		const auto c4 = call_of("Missed video call5:36 PMCall again");
		check(c4.is && c4.what == "Missed video call" && c4.detail == "5:36 PM",
		      QString("the card's button is not its clock (%1)").arg(c4.detail));
		check(call_of("Missed call").is && call_of("The video call ended").is,
		      "the lines printed with neither");
		check(!call_of("call me at 5").is && !call_of("can you call me tomorrow?").is &&
		          !call_of("I called 3 times").is && !call_of("").is,
		      "an ordinary line about calling is not one");
	}

	section("one name per person, and names only in a group (holder: \"the names are weird\")");
	{
		using messenger_cards::full_name;
		check(full_name("Ana", { "Ana", "Ana Lind" }, "Ana Lind") == "Ana Lind" &&
		          full_name("Ana", { "Ana" }, "Ana Lind") == "Ana Lind" &&
		          full_name("Ben", { "Ben", "Ana Lind" }, "Ana Lind, Ben Ek") == "Ben",
		      "a first name is the whole name the conversation knows");
		check(full_name("Anders", { "Ana Lind" }, "Ana Lind") == "Anders",
		      "a name only alike is not another's");
		messenger_lines m;
		QList<site_line> one = span(0, 6);
		one[1].sender = "Ana";   // the page's first name, mid-run
		m.set_lines(one, {}, "Ana Lind");
		bool named = false, same = true;
		for (int r = 0; r < m.rowCount(); ++r) {
			const QModelIndex i = m.index(r);
			if (i.data(messenger_cards::day_role).toBool() || i.data(messenger_cards::outgoing_role).toBool())
				continue;
			named |= i.data(messenger_cards::name_shown_role).toBool();
			same &= i.data(messenger_cards::sender_role).toString() == "Ana Lind";
		}
		check(!named && same, "a one-to-one conversation shows one name, over no bubble");
		check(!m.index(2).data(messenger_cards::run_start_role).toBool(),
		      "and the first name no longer breaks the run");
		QList<site_line> two = span(0, 6);
		two[1].sender = "Ben Ek";
		m.set_lines(two, {}, "Ana Lind, Ben Ek");
		check(m.index(1).data(messenger_cards::name_shown_role).toBool(), "a group names its people");
		QList<site_line> rang = span(0, 3);
		rang[1].text = "Missed video call9:57 PM";
		m.set_lines(rang, {}, "Ana Lind");
		check(m.index(2).data(messenger_cards::call_role).toBool() &&
		          m.index(2).data(messenger_cards::run_start_role).toBool() &&
		          m.index(2).data(messenger_cards::run_end_role).toBool(),
		      "a call stands on its own, out of the run around it");
	}

	section("a sticker is drawn, not said (holder: \"the squirrel and stickers\")");
	{
		messenger_lines m;
		int asked = 0;
		m.set_art([&](const QUrl &) { ++asked; return QImage(); });
		QList<site_line> ls = span(0, 2);
		QJsonArray art;
		art.append(QJsonObject{ { "src", "https://scontent.xx.fbcdn.net/s.png" }, { "w", 240 }, { "h", 240 },
		                        { "alt", "Squirrel waving" } });
		ls[0].text = "Squirrel waving";
		ls[0].extra.insert("art", art);
		ls[1].text = "look Squirrel waving";
		ls[1].extra.insert("art", art);
		m.set_lines(ls);
		const QModelIndex sticker = m.index(1), said = m.index(2);
		check(sticker.data(messenger_cards::bare_role).toBool() &&
		          sticker.data(messenger_cards::text_role).toString().isEmpty() &&
		          sticker.data(Qt::DisplayRole).toString().contains("Squirrel waving"),
		      "a sticker alone has no words in its bubble, and its name for a reader");
		const QVariantList sizes = sticker.data(messenger_cards::art_sizes_role).toList();
		check(sizes.size() == 1 && sizes[0].toSize() == QSize(160, 160),
		      QString("drawn no taller than %1 (%2)").arg(messenger_lines::k_art_h)
		          .arg(sizes.isEmpty() ? QString() : QString("%1x%2").arg(sizes[0].toSize().width()).arg(sizes[0].toSize().height())));
		check(!said.data(messenger_cards::bare_role).toBool() &&
		          said.data(messenger_cards::text_role).toString() == "look Squirrel waving",
		      "with words of its own, they stay");
		sticker.data(messenger_cards::art_role);
		check(asked == 1, "its picture is asked for when drawn");
		QList<site_line> rx = span(0, 2);
		rx[0].extra.insert("reactions", QJsonArray{ QJsonObject{ { "e", "x" }, { "n", 2 } },
		                                            QJsonObject{ { "e", "y" }, { "n", 1 } } });
		m.set_lines(rx);
		check(m.index(1).data(messenger_cards::reactions_role).toString() == "x 2 y" &&
		          m.index(1).data(Qt::DisplayRole).toString().contains("Reactions: x 2 y"),
		      "reactions are drawn with their counts, and said to a reader");
	}

	// The holder, 2026-12-15, on Madelene's conversation: "Thumbs up sign"
	// on a message, "the 6 photos she just sent are only 4", and "we can't
	// click on photos to see full size, nor on videos to watch them".
	section("a like, the photos not drawn, and what a click can open");
	{
		messenger_lines m;
		QList<site_line> ls = span(0, 3);
		ls[0].text = "Ana Lind\nThumbs up sign";
		ls[1].text = "";
		ls[1].extra.insert("photo_count", 6);
		QJsonArray photos;
		for (int i = 0; i < 4; ++i)
			photos.append(QJsonObject{ { "file", QString("t/mid.1-%1.jpg").arg(i) }, { "n", i } });
		ls[1].extra.insert("photos", photos);
		ls[2].extra.insert("videos", QJsonArray{ QJsonObject{ { "file", "t/mid.2-v0.mp4" }, { "n", 0 } } });
		QImage tile(40, 30, QImage::Format_RGB32);
		tile.fill(Qt::red);
		m.set_lines(ls, [&tile](const QString &id) {
			return id == "mid.000001" ? QList<QImage>{ tile, tile, tile, tile } : QList<QImage>{};
		});
		const QModelIndex like = m.index(1), shots = m.index(2), film = m.index(3);
		check(like.data(messenger_cards::text_role).toString() == QString::fromUtf8("\xF0\x9F\x91\x8D"),
		      QString("the big like is the thumbs up, its name heading gone (%1)")
		        .arg(like.data(messenger_cards::text_role).toString()));
		check(like.data(messenger_cards::big_role).toBool() && !shots.data(messenger_cards::big_role).toBool(),
		      "and drawn big, as Messenger draws its like; nothing else is");
		// A picture to look at, where asked for (HYDRA_SHOTS).
		const QString shots_dir = qEnvironmentVariable("HYDRA_SHOTS");
		if (!shots_dir.isEmpty()) {
			QListView view;
			view.setModel(&m);
			view.setItemDelegate(new messenger_cards::line_delegate(&view));
			view.setUniformItemSizes(false);
			view.resize(420, 520);
			view.show();
			QApplication::processEvents();
			view.grab().save(shots_dir + "/messenger_like.png");
		}
		check(shots.data(messenger_cards::text_role).toString().contains("+2 more") &&
		          shots.data(messenger_cards::photo_files_role).toStringList().size() == 4 &&
		          shots.data(messenger_cards::line_key_role).toString() == "mid.000001",
		      QString("four of six photos: the two the page did not draw are said (%1)")
		        .arg(shots.data(messenger_cards::text_role).toString()));
		check(film.data(messenger_cards::video_files_role).toStringList() == QStringList{ "t/mid.2-v0.mp4" } &&
		          film.data(messenger_cards::text_role).toString().contains("video"),
		      QString("a kept video is said, to be played (%1)").arg(film.data(messenger_cards::text_role).toString()));
		check(messenger_cards::without_buttons("Thumbs up sign") == QString::fromUtf8("\xF0\x9F\x91\x8D") &&
		          messenger_cards::without_buttons("thumbs up signs everywhere") == "thumbs up signs everywhere",
		      "only a line that is the name alone");
	}

	section("the name over a group's message is not its words (holder: \"a name in the text\")");
	{
		using messenger_cards::without_name;
		check(without_name("AnnaHello there", "Anna", "Hello there") == "Hello there" &&
		          without_name("Laura-SophiaJa!", "Laura-Sophia", "Ja!") == "Ja!" &&
		          without_name("Anna LindHej", "Anna Lind", "Hej") == "Hej",
		      "the page's heading run into the words is taken off, as the label quotes them");
		check(without_name("Anna is here", "Anna", "Anna is here") == "Anna is here" &&
		          without_name("Anna sent a photo.", "Anna", "") == "Anna sent a photo." &&
		          without_name("Last night", "La", "") == "Last night" &&
		          without_name("hello", "You", "x") == "hello",
		      "a message that begins with the name, or a word that begins like it, keeps it");
		check(without_name("AnnaHello", "Anna") == "Hello" && without_name("Anna\U0001F43F", "Anna") == QString::fromUtf8("\U0001F43F"),
		      "with no label, a name run into a capital or a symbol is the heading");
		// The shapes measured on kept lines (2026-12-14): the first name, the
		// whole name for a reader, then the words, all run together.
		check(without_name("AnnaAnna AnderssonHello there", "Anna", "", "Anna Andersson") == "Hello there" &&
		          without_name("Anna AnderssonHello", "Anna", "", "Anna Andersson") == "Hello" &&
		          without_name("AnnaAnna Andersson Hello", "Anna", "", "Anna Andersson") == "Hello" &&
		          without_name("AnnaAnna", "Anna", "", "Anna Andersson") == "Anna",
		      QString("the short name and the whole one, both taken off (%1)")
		          .arg(without_name("AnnaAnna AnderssonHello there", "Anna", "", "Anna Andersson")));
		check(without_name("Anna Andersson is late", "Anna", "", "Anna Andersson") == "Anna Andersson is late" &&
		          without_name("Anna Andersson Hello", "Anna", "", "Anna Andersson") == "Anna Andersson Hello",
		      "but a message that opens with the whole name and a space keeps it");
		check(without_name("Annahttps://example.org/x", "Anna") == "https://example.org/x" &&
		          without_name(QString::fromUtf8("Anna\u0633\u064a\u062f\u0629"), "Anna") ==
		              QString::fromUtf8("\u0633\u064a\u062f\u0629") &&
		          without_name("Annabelle", "Anna") == "Annabelle" &&
		          without_name("Anna\"Quoted words\"", "Anna") == "\"Quoted words\"",
		      "a name run into a link, a quote or a script with no capitals goes; a longer name stays");
		{
			// A reply read before the label split it, in the shapes measured.
			using messenger_cards::split_reply;
			QString ctx;
			const QString a = split_reply("Anna replied to youOriginal message:Is it on?It starts at six", &ctx);
			check(a == "It starts at six" && ctx == "Anna replied to you: Is it on?",
			      QString("a reply's heading and quote come out of its words (%1 | %2)").arg(a, ctx));
			ctx.clear();
			const QString b = split_reply(QString::fromUtf8("You replied to AnnaOriginal message:We could go to the lake, or…Yes, the lake"), &ctx);
			check(b == "Yes, the lake" &&
			          ctx == QString::fromUtf8("You replied to Anna: We could go to the lake, or…"),
			      QString("a quote the page cut short ends at its ellipsis (%1 | %2)").arg(b, ctx));
			ctx.clear();
			const QString c = split_reply("Anna replied to youOriginal message:sure thing ok", &ctx);
			check(c == "sure thing ok" && ctx == "Anna replied to you",
			      "with no end to find, the quote and the reply stay together as the words");
			site_time::stamp epoch;
			epoch.when = QDateTime::fromSecsSinceEpoch(0);
			epoch.how = site_time::precision::minute;
			site_time::stamp lately = epoch;
			lately.when = QDateTime(QDate(2026, 12, 12), QTime(9, 0));
			check(!epoch.valid() && lately.valid(),
			      "a time in 1970, a zero read as one, is no time; one this year is");
			bool ed = false;
			check(messenger_cards::without_edited("EditedAnna AnderssonHey", &ed) == "Anna AnderssonHey" && ed &&
			          messenger_cards::without_edited("Edited by me", nullptr) == "Edited by me",
			      "the page's Edited mark comes off a kept line's front, and a sentence keeps the word");
			using messenger_cards::without_receipt;
			check(without_receipt("see you thereSent 4h ago") == "see you there" &&
			          without_receipt("ok Sent 2d ago") == "ok" &&
			          without_receipt("Sent 4h ago") == "Sent 4h ago" &&
			          without_receipt("I sent it") == "I sent it" &&
			          without_receipt("ok thanksSent") == "ok thanks" &&
			          without_receipt("It was Sent") == "It was Sent",
			      "the receipt under the last line sent is not its words");
			ctx.clear();
			const QString d = split_reply("You replied to AnnaOriginal message:we can go laterWe went", &ctx);
			check(d == "We went" && ctx == "You replied to Anna: we can go later",
			      QString("with no punctuation, a word run into a capitalised one is the seam (%1 | %2)").arg(d, ctx));
			ctx = "kept";
			check(split_reply("Anna replied to the thread", &ctx) == "Anna replied to the thread" && ctx == "kept",
			      "and a message that only mentions a reply is left alone");
		}
		{
			// The export gives the words as the window draws them; the store
			// keeps what was read (finding 4, #site-app-export).
			message_store kept;
			site_thread head;
			head.id = "77";
			head.title = "Anna Andersson";
			kept.take_threads("messenger", { head });
			site_line in;
			in.id = "m1";
			in.sender = "Anna";
			in.text = "AnnaAnna AnderssonHello there";
			site_line out;
			out.id = "m2";
			out.sender = "You";
			out.outgoing = true;
			out.text = "AnnaBelle is here";
			site_line reply;
			reply.id = "m3";
			reply.sender = "Anna";
			reply.text = "Anna replied to youOriginal message:Is it on?It starts at six";
			kept.take_lines("messenger", "77", { in, out, reply });
			message_store::export_query q;
			q.site = "messenger";
			const QByteArray raw = kept.export_lines(q);
			q.text_for.insert("messenger", &messenger_cards::exported_text);
			const QByteArray drawn = kept.export_lines(q);
			check(raw.contains("AnnaAnna AnderssonHello there") &&
			          drawn.contains("\"text\":\"Hello there\"") &&
			          drawn.contains("\"text\":\"AnnaBelle is here\""),
			      QString("the export says the words, the name taken off an incoming line "
			              "and an outgoing one left as it is (%1)")
			          .arg(QString::fromUtf8(drawn).simplified().left(160)));
			check(drawn.contains("\"text\":\"It starts at six\"") &&
			          drawn.contains("\"context\":\"Anna replied to you: Is it on?\""),
			      "and a reply's heading and quote go out as its context");
			{
				site_line changed;
				changed.id = "m4";
				changed.sender = "Anna";
				changed.text = "AnnaEditedAnna AnderssonHey you";
				kept.take_lines("messenger", "77", { in, out, reply, changed });
				const QByteArray again = kept.export_lines(q);
				check(again.contains("\"text\":\"Hey you\"") && again.contains("\"edited\":true"),
				      "an edited kept line goes out with its words and edited, not \"Edited\" in them");
				messenger_lines drawn;
				drawn.set_lines(kept.lines("messenger", "77"), {}, "Anna Andersson");
				bool shown = false;
				for (int r = 0; r < drawn.rowCount(); ++r) {
					const QString all = drawn.index(r, 0).data(Qt::DisplayRole).toString();
					shown |= all.contains("Hey you") && all.contains("Edited") && !all.contains("EditedAnna");
				}
				check(shown, "and the window says Edited by its time, the words without it");
			}
			{
				// **The trial of 0.72-018**, its shapes with the words
				// replaced: the page's photo buttons, a name heading on a
				// line of its own, and calls as text.
				site_thread call_head;
				call_head.id = "78";
				call_head.title = "Anna Andersson";
				message_store t;
				t.take_threads("messenger", { call_head });
				const auto mk = [](const char *id, bool out, const char *text) {
					site_line l;
					l.id = id;
					l.outgoing = out;
					l.sender = out ? "You" : "Anna";
					l.text = QString::fromUtf8(text);
					return l;
				};
				t.take_lines("messenger", "78", {
					mk("c1", false, "Anna sent 7 photos\nOpen photo\nOpen photo\nOpen photo\nOpen photo"),
					mk("c2", false, "Anna\nWords of the line"),
					mk("c3", false, "Anna Andersson\nAnna deleted a message"),
					mk("c4", true, "Missed audio call\n10:42 AM\nCall again"),
					mk("c5", false, "Anna\nAudio call\n1 hr 29 mins\nCall back"),
					mk("c6", true, "Open photo"),
					mk("c7", false, "Anna") });
				message_store::export_query cq;
				cq.site = "messenger";
				cq.thread = "78";
				cq.text_for.insert("messenger", &messenger_cards::exported_text);
				QHash<QString, QJsonObject> row;
				for (const QByteArray &r : t.export_lines(cq).split('\n'))
					if (!r.isEmpty()) {
						const QJsonObject o = QJsonDocument::fromJson(r).object();
						row.insert(o.value("id").toString(), o);
					}
				const auto text = [&](const char *id) { return row.value(id).value("text").toString(); };
				const auto extra = [&](const char *id) { return row.value(id).value("extra").toObject(); };
				check(text("c1") == "Anna sent 7 photos" && extra("c1").value("photo_count").toInt() == 7 &&
				          text("c6").isEmpty(),
				      QString("the photo buttons are not words, and the count is said (%1)").arg(text("c1")));
				check(text("c2") == "Words of the line" && text("c3") == "Anna deleted a message" &&
				          text("c7").isEmpty(),
				      QString("a name heading on its own line is not the words (%1 / %2)")
				          .arg(text("c2"), text("c3")));
				const QJsonObject missed = extra("c4").value("call").toObject();
				const QJsonObject held = extra("c5").value("call").toObject();
				check(text("c4") == "Missed audio call" && missed.value("missed").toBool() &&
				          missed.value("kind").toString() == "audio" && !missed.contains("seconds"),
				      QString("a missed call is fields, its clock and button gone (%1)").arg(text("c4")));
				// **And the window says the same** (holder, 2026-12-14: "weird
				// 'Open photo' rows" -- the window cleaned its words apart from
				// the export, and had not learned these).
				{
					messenger_lines shown_lines;
					shown_lines.set_lines(t.lines("messenger", "78"), {}, "Anna Andersson");
					QStringList said;
					for (int r = 0; r < shown_lines.rowCount(); ++r)
						said << shown_lines.index(r, 0).data(Qt::DisplayRole).toString();
					const QString all = said.join("\n--\n");
					check(!all.contains("Open photo") && all.contains("Anna sent 7 photos") &&
					          all.contains("Words of the line") && !all.contains("Anna\nWords"),
					      QString("the window shows no photo button and no name line in the words"));
				}
				// **Links in the words** (holder, 2026-12-14): a video
				// linked in a message was not to be opened at all.
				const QList<QUrl> found = messenger_cards::links_in(
				  "see https://www.facebook.com/reel/123456/, and www.example.org/a?b=1.\n"
				  "also (https://fb.watch/abc) twice https://fb.watch/abc");
				check(found.size() == 3 && found.at(0).toString() == "https://www.facebook.com/reel/123456/" &&
				          found.at(1).host() == "www.example.org" && found.at(1).query() == "b=1" &&
				          found.at(2).toString() == "https://fb.watch/abc",
				      QString("a line's links found, sentence punctuation off, each once (%1)").arg(found.size()));
				check(messenger_cards::facebook_video(found.at(0)) && messenger_cards::facebook_video(found.at(2)) &&
				          messenger_cards::facebook_video(QUrl("https://www.facebook.com/watch/?v=42")) &&
				          messenger_cards::facebook_video(QUrl("https://www.facebook.com/ana/videos/42/")) &&
				          !messenger_cards::facebook_video(found.at(1)) &&
				          !messenger_cards::facebook_video(QUrl("https://www.facebook.com/photo.php?fbid=1")),
				      "and a Facebook video's page told from other links");
				check(text("c5") == "Audio call" && !held.value("missed").toBool() &&
				          held.value("seconds").toInt() == 5340,
				      QString("and a call held says how long (%1, %2 s)").arg(text("c5"))
				          .arg(held.value("seconds").toInt()));
			}
			check(kept.lines("messenger", "77").value(0).text == "AnnaAnna AnderssonHello there",
			      "and the store still holds what was read");
		}
		messenger_lines m;
		QList<site_line> ls = span(0, 1);
		ls[0].text = "Ana LindHej";
		m.set_lines(ls);
		check(m.index(1).data(messenger_cards::text_role).toString() == "Hej",
		      QString("a line stored before is drawn without it (%1)").arg(m.index(1).data(messenger_cards::text_role).toString()));
	}

	section("emoji are found, to be drawn in colour");
	{
		using messenger_cards::emoji_spans;
		const QString text = QString::fromUtf8("great \u2764\uFE0F ok \U0001F606 \U0001F44D\U0001F3FD and \u2764 plain");
		const auto spans = emoji_spans(text);
		QStringList found;
		for (const auto &sp : spans)
			found << text.mid(sp.first, sp.second);
		check(spans.size() == 3 && found.value(0) == QString::fromUtf8("\u2764\uFE0F") &&
		          found.value(1) == QString::fromUtf8("\U0001F606") &&
		          found.value(2) == QString::fromUtf8("\U0001F44D\U0001F3FD"),
		      QString("a heart with its selector, a face, a thumb with its tone; a bare text heart is text (%1)")
		          .arg(found.join('|')));
	}

	section("a kept line break is drawn as one (2026-12-14)");
	{
		QListView view;
		messenger_lines m;
		view.setModel(&m);
		messenger_cards::line_delegate delegate;
		QList<site_line> ls = span(0, 2);
		ls[0].text = "first line second";
		ls[1].text = "first line\nsecond";
		ls[1].outgoing = ls[0].outgoing;
		ls[1].sender = ls[0].sender;
		m.set_lines(ls);
		QStyleOptionViewItem option;
		option.initFrom(&view);
		option.rect = QRect(0, 0, 600, 0);
		int one = 0, two = 0;
		for (int r = 0; r < m.rowCount(); ++r) {
			const QModelIndex i = m.index(r, 0);
			if (i.data(messenger_cards::text_role).toString() == "first line second")
				one = delegate.sizeHint(option, i).height();
			if (i.data(messenger_cards::text_role).toString() == "first line\nsecond")
				two = delegate.sizeHint(option, i).height();
		}
		check(one > 0 && two > one,
		      QString("two lines are taller than the same words on one (%1 against %2)").arg(two).arg(one));
	}

	section("a long conversation is measured once per width");
	{
		QListView view;
		messenger_lines m;
		view.setModel(&m);
		view.setUniformItemSizes(false);
		view.setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
		view.setResizeMode(QListView::Adjust);
		view.setItemDelegate(new messenger_cards::line_delegate(&view));
		view.resize(640, 480);
		view.show();
		QElapsedTimer t;
		t.start();
		m.set_lines(span(0, 5000));
		view.doItemsLayout();
		view.scrollToBottom();
		QApplication::processEvents();
		const qint64 first = t.elapsed();
		const int measured = m.take_measured();
		check(measured >= m.rowCount() && measured <= 2 * m.rowCount(),
		      QString("5000 lines laid out, each row measured about once (%1 of %2 rows, %3 ms)")
		          .arg(measured).arg(m.rowCount()).arg(first));
		check(view.verticalScrollBar()->value() == view.verticalScrollBar()->maximum() &&
		          view.verticalScrollBar()->maximum() > 100000,
		      QString("and scrolled to the newest (%1)").arg(view.verticalScrollBar()->maximum()));
		t.restart();
		m.set_lines(span(0, 5001));
		const qint64 rows_ms = t.elapsed();
		view.doItemsLayout();
		QApplication::processEvents();
		const int again = m.take_measured();
		check(again <= 4, QString("a new line measures only what is new (%1 rows; %2 ms making rows, %3 ms in all)")
		                      .arg(again).arg(rows_ms).arg(t.elapsed()));
		t.restart();
		m.set_lines(span(0, 5001));
		view.doItemsLayout();
		check(m.take_measured() == 0, QString("a relayout at the same width measures nothing (%1 ms)")
		                                  .arg(t.elapsed()));
	}

	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
