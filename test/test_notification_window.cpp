// The notification filter's window (project.md, #notification-filter),
// driven through its own widgets on a store in a temporary directory: the
// history listed and searched, the marks from the selected row with their
// reach, and the rules edited, checked as typed, and saved.
#include "notification_filter.h"
#include "notification_window.h"
#include "still_lists.h"

#include <QApplication>
#include <QTabWidget>
#include <QTimer>
#include <QInputDialog>
#include <QPixmap>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QHeaderView>
#include <QScrollBar>
#include <QTabBar>
#include <QTest>
#include <cstdio>

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const QString &w) {
	if (ok) { ++g_pass; std::printf("  ok    %s\n", qPrintable(w)); }
	else    { ++g_fail; std::printf("  FAIL  %s\n", qPrintable(w)); }
}
static void section(const char *n) { std::printf("\n== %s ==\n", n); }

static notification_record make(const QString &pkg, const QString &title, const QString &text,
                                const QString &channel, int minutes_ago) {
	notification_record n;
	n.key = pkg + QLatin1Char('|') + title;
	n.package = pkg;
	n.title = title;
	n.text = text;
	n.channel = channel;
	n.when_ms = QDateTime::currentMSecsSinceEpoch() - qint64(minutes_ago) * 60000;
	return n;
}

// The verdict of the row whose notification text contains `what`, as the
// state column keeps it beside its icon.
static QString verdict_of(QTreeWidget *list, const QString &what) {
	for (int i = 0; i < list->topLevelItemCount(); ++i)
		if (list->topLevelItem(i)->text(3).contains(what))
			return list->topLevelItem(i)->data(0, Qt::UserRole + 1).toString();
	return QStringLiteral("(no row)");
}

static void select(QTreeWidget *list, const QString &what) {
	for (int i = 0; i < list->topLevelItemCount(); ++i)
		if (list->topLevelItem(i)->text(3).contains(what))
			list->setCurrentItem(list->topLevelItem(i));
}

int main(int argc, char **argv) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	QApplication app(argc, argv);
	still_lists::install();
	QTemporaryDir dir;
	notification_store store(dir.path());
	QString why;
	check(store.load(&why), "an empty store loads");
	store.history.add(make("com.shop", "Deals", "Shoes 40% off", "promotions", 30), 0);
	store.history.add(make("com.shop", "News", "Spring collection", "news", 20), 0);
	store.history.add(make("com.shop", "Order 1182", "Your order has shipped", "orders", 10), 0);
	store.history.add(make("com.chat", "Mamma", "Ring mig", "dm", 5), 0);

	notification_window w(&store);
	auto *list = w.findChild<QTreeWidget *>("notification_list");
	auto *search = w.findChild<QLineEdit *>("notification_search");
	auto *problems = w.findChild<QLabel *>("notification_search_problems");
	auto *reach = w.findChild<QComboBox *>("notification_reach");
	auto *words = w.findChild<QLineEdit *>("notification_reach_words");
	auto *ban = w.findChild<QPushButton *>("mark_ban");
	auto *highlight = w.findChild<QPushButton *>("mark_highlight");
	auto *unmark = w.findChild<QPushButton *>("mark_unmark");
	auto *rules = w.findChild<QPlainTextEdit *>("notification_rules_edit");
	auto *rule_problems = w.findChild<QListWidget *>("notification_rule_problems");
	auto *save = w.findChild<QPushButton *>("notification_rules_save");
	auto *marks = w.findChild<QListWidget *>("notification_marks");
	check(list && search && reach && words && ban && highlight && unmark && rules && save && marks,
	       "the window has its parts");
	if (!list || !search || !reach || !words || !ban || !highlight || !unmark || !rules || !save || !marks)
		return 1;

	section("the history, listed and searched");
	{
		check(list->topLevelItemCount() == 4, "every notification kept is a row");
		check(list->topLevelItem(0)->text(3).startsWith("Mamma"), "newest first");
		check(list->columnCount() == 5 && list->headerItem()->text(3) == "Notification",
		      "no column for the app (holder, 2026-12-13: a bold line over the text instead)");
		check(list->topLevelItem(0)->data(3, Qt::UserRole + 2).toString() == "chat",
		      QString("the app's bold line, from its package where no name came with it (%1)")
		        .arg(list->topLevelItem(0)->data(3, Qt::UserRole + 2).toString()));
		check(!ban->isEnabled(), "a mark needs a row chosen");
		search->setText("app:shop");
		check(list->topLevelItemCount() == 3, "a search narrows it as it is typed");
		search->setText("app:shop -news");
		check(list->topLevelItemCount() == 2, "and excludes");
		search->setText("is:maybe");
		check(problems && problems->isVisibleTo(&w) && problems->text().contains("is:maybe") &&
		          list->topLevelItemCount() == 0,
		       "a search that cannot be read says why and lists nothing");
		search->setText("app:nosuchappzq");
		auto *empty = list->viewport()->findChild<QLabel *>("empty_state");
		check(list->topLevelItemCount() == 0 && empty &&
		          empty->text().contains("Nothing matches"),
		       QString("a search matching nothing says so, not that nothing was kept (%1)")
		         .arg(empty ? empty->text().left(40) : QString("no label")));
		search->clear();
	}

	section("an empty history says whose notifications these are");
	{
		QTemporaryDir none;
		notification_store nothing(none.path());
		QString why_none;
		nothing.load(&why_none);
		notification_window blank(&nothing);
		auto *blank_list = blank.findChild<QTreeWidget *>("notification_list");
		auto *empty = blank_list ? blank_list->viewport()->findChild<QLabel *>("empty_state")
		                         : nullptr;
		check(empty && empty->text().contains("No notifications kept yet") &&
		          empty->text().contains("phone"),
		       QString("it says nothing is kept yet, and where they come from (%1)")
		         .arg(empty ? empty->text().left(60) : QString("no label")));
	}

	section("one type loud, the rest of the app hidden, from the buttons");
	{
		select(list, "Shoes");
		check(ban->isEnabled(), "a row chosen offers the marks");
		reach->setCurrentIndex(reach->findData("app"));
		ban->click();
		check(verdict_of(list, "Shoes") == "hidden" && verdict_of(list, "Spring") == "hidden" &&
		          verdict_of(list, "shipped") == "hidden" && verdict_of(list, "Ring mig") == "left",
		       "Ban with the whole app as its reach hides all three of the shop's, not Mamma's");
		select(list, "shipped");
		reach->setCurrentIndex(reach->findData("words"));
		check(words->isEnabled(), "choosing words opens the field for them");
		highlight->click();
		check(w.findChild<QLabel *>("notification_error")->isVisibleTo(&w),
		       "with no words given it says so rather than marking the whole app");
		words->setText("has shipped");
		highlight->click();
		check(verdict_of(list, "shipped") == "loud" && verdict_of(list, "Shoes") == "hidden",
		       "Highlight by its words: the shipping notice loud through the ban, the sale still hidden");
		check(marks->count() == 2 &&
		          marks->item(1)->data(Qt::UserRole).toString() == "loud app \"com.shop\" text \"has shipped\"" &&
		          marks->item(1)->text().startsWith("Highlighted") && marks->item(1)->text().contains("has shipped"),
		       QString("the marks are listed in words, each the rule it is (%1)").arg(marks->item(1)->text()));
		// **Taken back from the list** (the redesign, 2026-12-15).
		{
			auto *remove = w.findChild<QPushButton *>("notification_mark_remove");
			marks->setCurrentRow(1);
			check(remove && remove->isEnabled(), "a chosen mark can be removed");
			if (remove)
				remove->click();
			check(marks->count() == 1 && verdict_of(list, "shipped") == "hidden",
			      "Remove takes it back: the shipping notice is hidden by the ban again");
			highlight->click();   // as it was, for the checks after
		}

		notification_store again(dir.path());
		check(again.load(&why) && again.filter.marks().size() == 2,
		       "and they were saved, read back by another store");

		select(list, "shipped");
		unmark->click();
		check(marks->count() == 0 && verdict_of(list, "Shoes") == "left",
		       "Unmark takes back every mark that reaches it, the app's ban included");
	}

	section("what decided it is an icon, first; noise is a list of its own");
	{
		auto *which = w.findChild<QTabBar *>("notification_which");
		auto *noise = w.findChild<QPushButton *>("mark_noise");
		check(which && noise, "a switch between the lists, and a Noise button");
		if (!which || !noise)
			return 1;
		auto icon_of = [list](const QString &what) {
			for (int i = 0; i < list->topLevelItemCount(); ++i)
				if (list->topLevelItem(i)->text(3).contains(what))
					return !list->topLevelItem(i)->icon(0).isNull();
			return false;
		};
		check(!icon_of("Shoes") && !icon_of("Ring mig"), "nothing decided, no icon");
		select(list, "Shoes");
		reach->setCurrentIndex(reach->findData(QString()));
		ban->click();
		check(icon_of("Shoes") && !icon_of("Ring mig"), "a ban is an icon in the first column");
		check(which->tabText(0) == "To sort (4)" && which->tabText(1) == "Noise (0)",
		      QString("the lists say how many (%1, %2)").arg(which->tabText(0), which->tabText(1)));
		select(list, "Spring");
		reach->setCurrentIndex(reach->findData("channel"));
		noise->click();
		check(list->topLevelItemCount() == 3 && verdict_of(list, "Spring") == "(no row)" &&
		          which->tabText(1) == "Noise (1)",
		      "marked noise, it leaves the list to sort");
		which->setCurrentIndex(1);
		check(list->topLevelItemCount() == 1 && verdict_of(list, "Spring") == "left" && noise->text().contains("Not"),
		      "and is on the noise list, judged as before, the button now taking it back");
		select(list, "Spring");
		noise->click();
		check(list->topLevelItemCount() == 0 && which->tabText(0) == "To sort (4)",
		      "Not Noise puts it back");
		which->setCurrentIndex(0);
		select(list, "Shoes");
		unmark->click();
	}

	// The holder, 2026-12-13: "several notifications with variables ...
	// not being detected as such".
	section("Varies: one row for a notification whose words change");
	{
		auto *varies = w.findChild<QPushButton *>("mark_varies");
		check(varies != nullptr, "a Varies button");
		if (!varies)
			return 1;
		store.history.add(make("com.files", "film.mkv", "Copying to the card", "transfers", 4), 0);
		store.history.add(make("com.files", "song.flac", "Copying to the card", "transfers", 3), 0);
		w.refresh();
		const int before = list->topLevelItemCount();
		select(list, "song.flac");
		check(varies->isEnabled() && varies->text() == "&Varies", "it offers Varies on a row");
		reach->setCurrentIndex(reach->findData("channel"));
		varies->click();
		int rows = 0;
		QString tip;
		for (int i = 0; i < list->topLevelItemCount(); ++i)
			if (list->topLevelItem(i)->text(3).contains("Copying")) {
				++rows;
				tip = list->topLevelItem(i)->toolTip(3);
			}
		check(rows == 1 && list->topLevelItemCount() == before - 1,
		      QString("the channel's two copies are one row (%1 rows of it)").arg(rows));
		check(tip.contains("film.mkv") && tip.contains("song.flac"), "its tooltip says what each copy said");
		check(list->currentItem() && list->currentItem()->text(3).contains("Copying") &&
		          varies->text().contains("Not"),
		      "the row stays chosen, and the button takes it back");
		varies->click();
		check(list->topLevelItemCount() == before, "Not Varies parts them again, each with its own words");
	}

	// The holder, 2026-12-15: "I want to be able to highlight only certain
	// restaurants on Too Good To Go notifications. I clicked Varies and then
	// the others disappeared." They were one row, not gone.
	section("one restaurant highlighted, the others not; Varies taken back");
	{
		auto *varies = w.findChild<QPushButton *>("mark_varies");
		const char *pkg = "com.app.tgtg";
		store.history.add(make(pkg, "Bageriet Kanel", "New Surprise Bags are available", "stores", 9), 0);
		store.history.add(make(pkg, "Sushi Yama", "New Surprise Bags are available", "stores", 8), 0);
		store.history.add(make(pkg, "Cafe Lind", "New Surprise Bags are available", "stores", 7), 0);
		w.refresh();
		const int before = list->topLevelItemCount();
		select(list, "Sushi Yama");
		reach->setCurrentIndex(reach->findData("app"));
		varies->click();
		check(list->topLevelItemCount() == before - 2, "Varies over the app makes the three one row");
		select(list, "Surprise Bags");
		check(varies->text().contains("Not"), "and that row offers Not Varies");
		varies->click();
		check(list->topLevelItemCount() == before && verdict_of(list, "Bageriet") != "(no row)" &&
		          verdict_of(list, "Sushi Yama") != "(no row)" && verdict_of(list, "Cafe Lind") != "(no row)",
		      "Not Varies brings every restaurant back as its own row");
		select(list, "Sushi Yama");
		reach->setCurrentIndex(reach->findData(QString()));
		highlight->click();
		const auto act = [&store, pkg](const char *title) {
			return store.filter.judge(make(pkg, title, "New Surprise Bags are available", "stores", 0)).act;
		};
		check(act("Sushi Yama") == notification_rule::action::loud &&
		          act("Bageriet Kanel") != notification_rule::action::loud &&
		          act("Cafe Lind") != notification_rule::action::loud,
		      QString("Highlight, like this one, makes that restaurant's next one loud and no other's (%1 | %2 | %3)")
		        .arg(store.filter.judge(make(pkg, "Sushi Yama", "New Surprise Bags are available", "stores", 0)).reason,
		             store.filter.judge(make(pkg, "Bageriet Kanel", "New Surprise Bags are available", "stores", 0)).reason,
		             store.filter.marks().join(" / ")));
		select(list, "Sushi Yama");
		unmark->click();
	}

	section("long lines wrap, and a click does not move the list");
	{
		w.resize(560, 600);
		w.show();
		QApplication::processEvents();
		check(list->wordWrap() && list->horizontalScrollBarPolicy() == Qt::ScrollBarAlwaysOff,
		      "the notification wraps in the width it has rather than scrolling sideways");
		store.history.add(make("com.news", "Morning briefing",
		                       "The council met late into the evening and agreed the new bridge will open in "
		                       "spring, after a winter of works on both banks and a vote that went to midnight",
		                       "briefing", 1), 0);
		w.refresh();
		w.resize(400, 760);
		QTest::qWait(100);
		// Every row as tall as its notification and its reason need, wrapped
		// in the width their columns have.
		int short_rows = 0, wrapped = 0;
		for (int i = 0; i < list->topLevelItemCount(); ++i) {
			QTreeWidgetItem *it = list->topLevelItem(i);
			for (const int c : { 3, 4 }) {
				QRect need = list->fontMetrics().boundingRect(
				  QRect(0, 0, list->header()->sectionSize(c) - 8, 1 << 20), Qt::TextWordWrap, it->text(c));
				if (c == 3)   // and the app's bold line over it
					need.setHeight(need.height() + list->fontMetrics().lineSpacing());
				wrapped += need.height() > list->fontMetrics().lineSpacing() * 2;
				short_rows += list->visualItemRect(it).height() < need.height();
			}
		}
		check(wrapped > 0 && short_rows == 0,
		      QString("as wide as a phone, rows are as tall as their wrapped text (%1 wrap past two lines, %2 cut)")
		        .arg(wrapped).arg(short_rows));
		check(list->header()->sectionSize(3) > list->header()->sectionSize(4),
		      "and the notification keeps more of the width than the reason");
		QTreeWidget wide;
		wide.setColumnCount(3);
		for (int i = 0; i < 200; ++i)
			wide.addTopLevelItem(new QTreeWidgetItem({ QString("row %1").arg(i), QString(400, 'x'), "end" }));
		wide.header()->setStretchLastSection(false);
		wide.resizeColumnToContents(1);
		wide.resize(300, 300);
		wide.show();
		QApplication::processEvents();
		wide.horizontalScrollBar()->setValue(wide.horizontalScrollBar()->maximum());
		wide.verticalScrollBar()->setValue(50);
		const int h = wide.horizontalScrollBar()->value(), v = wide.verticalScrollBar()->value();
		const QModelIndex row = wide.indexAt(QPoint(150, wide.viewport()->height() - 3));
		QTest::mouseClick(wide.viewport(), Qt::LeftButton, {}, QPoint(150, wide.viewport()->height() - 3));
		QTest::qWait(QApplication::doubleClickInterval() + 300);
		check(row.isValid() && wide.currentIndex().row() == row.row(), "the click chose the row");
		check(wide.horizontalScrollBar()->value() == h && wide.verticalScrollBar()->value() == v,
		      QString("and the list stayed where it was (%1,%2 now %3,%4)")
		        .arg(h).arg(v).arg(wide.horizontalScrollBar()->value()).arg(wide.verticalScrollBar()->value()));
		QTest::keyClick(&wide, Qt::Key_Down);
		QTest::keyClick(&wide, Qt::Key_Down);
		check(wide.verticalScrollBar()->value() > v, "the keyboard still brings the current row into view");
		w.hide();
	}

	section("the rules, edited, checked as typed, saved");
	{
		rules->setPlainText("hide app com.shop\nshout app x\nforget 90d\n");
		check(rule_problems->count() == 1 && rule_problems->item(0)->text().startsWith("line 2:"),
		       "a line that cannot be read is named as it is typed");
		check(save->isEnabled(), "a change can be saved");
		save->click();
		check(!save->isEnabled() && verdict_of(list, "Shoes") == "hidden",
		       "saved, and the list judged by the new rules at once");
		QFile f(store.rules_path);
		check(f.open(QIODevice::ReadOnly) && f.readAll().contains("forget 90d"), "the rules file holds them");
	}

	// The holder, 2026-12-15: "What about reordering or categorizing
	// notifications under menus".
	section("groups to choose from, the order to show them in, and Group... to file one");
	{
		auto *group = w.findChild<QComboBox *>("notification_group");
		auto *order = w.findChild<QComboBox *>("notification_order");
		auto *file = w.findChild<QPushButton *>("mark_group");
		check(group && order && file, "a group chooser, an order and a Group... button");
		if (!group || !order || !file)
			return 1;
		w.refresh();
		const QString rules_before = store.rules_text;
		check(!group->isVisible() || group->count() == 1, "with no group lines, nothing to choose");
		search->clear();
		select(list, "Shoes");
		reach->setCurrentIndex(reach->findData("app"));
		QTimer::singleShot(300, [] {
			for (QWidget *top : QApplication::topLevelWidgets())
				if (auto *d = qobject_cast<QInputDialog *>(top); d && d->isVisible()) {
					d->setTextValue("Shopping");
					d->accept();
				}
		});
		file->click();
		check(store.rules_text.contains("group \"Shopping\" app \"com.shop\""),
		      QString("Group... writes a group line with the reach, and saves it (%1)").arg(store.rules_text));
		const int all = list->topLevelItemCount();
		int shopping = -1;
		for (int i = 0; i < group->count(); ++i)
			if (group->itemData(i).toString() == "Shopping")
				shopping = i;
		check(shopping > 0 && group->itemText(shopping).startsWith("Shopping (") &&
		          group->itemText(group->count() - 1).startsWith("In no group"),
		      QString("the chooser lists it with its count, and those in none (%1)").arg(group->itemText(qMax(0, shopping))));
		group->setCurrentIndex(shopping);
		w.refresh();
		bool only = list->topLevelItemCount() > 0 && list->topLevelItemCount() < all;
		for (int i = 0; only && i < list->topLevelItemCount(); ++i)
			only = list->topLevelItem(i)->text(4).startsWith("Shopping");
		check(only, QString("chosen, the list shows that group alone, its name before the reason (%1 of %2)")
		              .arg(list->topLevelItemCount()).arg(all));
		group->setCurrentIndex(0);
		order->setCurrentIndex(order->findData("loudest"));
		w.refresh();
		check(list->topLevelItemCount() == all, "all groups again");
		order->setCurrentIndex(0);
		// The rules as they were, for the sections after.
		QString why;
		store.save_rules(rules_before, &why);
		rules->setPlainText(rules_before);
		save->setEnabled(false);
		w.refresh();
	}

	section("what a highlight does, ticked, is the alert line");
	{
		auto *torch = w.findChild<QCheckBox *>("notification_alert_torch");
		auto *tone = w.findChild<QCheckBox *>("notification_alert_tone");
		auto *screen = w.findChild<QCheckBox *>("notification_alert_screen");
		auto *vibrate = w.findChild<QCheckBox *>("notification_alert_vibrate");
		auto *chime = w.findChild<QCheckBox *>("notification_alert_chime");
		auto *as_highlight = w.findChild<QPushButton *>("notification_alert_tier_highlight");
		check(torch && tone && screen && vibrate && chime && as_highlight, "five boxes and the highlight's button");
		if (!torch || !tone || !screen || !vibrate || !chime || !as_highlight)
			return 1;
		check(torch->isChecked() && tone->isChecked() && screen->isChecked() && vibrate->isChecked() &&
		          !chime->isChecked() && !rules->toPlainText().contains("alert"),
		      "with no alert line, they show the highlight's and write nothing");
		torch->click();
		check(rules->toPlainText().endsWith("forget 90d\nalert tone vibrate screen\n"),
		      QString("a click adds the line (%1)").arg(rules->toPlainText()));
		tone->click();
		screen->click();
		vibrate->click();
		check(rules->toPlainText().count("alert") == 1 && rules->toPlainText().contains("alert quiet\n"),
		      "later clicks change that line rather than adding more");
		as_highlight->click();
		check(rules->toPlainText().count("alert") == 1 && rules->toPlainText().contains("alert highlight\n") &&
		          torch->isChecked() && tone->isChecked(),
		      QString("the highlight's button puts its own back (%1)").arg(rules->toPlainText()));
		rules->setPlainText("alert tone # at night\nhide app com.shop\n");
		check(!torch->isChecked() && tone->isChecked() && !screen->isChecked(), "typed, the boxes follow");
		screen->click();
		check(rules->toPlainText() == "alert tone screen\nhide app com.shop\n",
		      QString("the line written where it was (%1)").arg(rules->toPlainText()));
		check(save->isEnabled(), "and saved as any edit is");
		save->click();
		QString why;
		notification_store again(dir.path());
		check(again.load(&why) && again.filter.rules.alert == (notification_alert_tone | notification_alert_screen),
		      "a store loaded afresh reads it");
		auto *audible = w.findChild<QPushButton *>("mark_audible");
		check(audible && !audible->toolTip().isEmpty(), "an Audible button beside Highlight");
	}

	// A picture to look at, where the caller asked for one (HYDRA_SHOTS, as
	// the live drivers take it).
	const QString shots = qEnvironmentVariable("HYDRA_SHOTS");
	if (!shots.isEmpty()) {
		search->clear();
		w.resize(1000, 560);
		w.show();
		w.grab().save(shots + QStringLiteral("/notification_window.png"));
		// And as wide as a phone held upright, where the long lines were.
		w.resize(400, 760);
		QTest::qWait(100);
		w.grab().save(shots + QStringLiteral("/notification_window_phone.png"));
		w.resize(1000, 640);
		if (auto *tabs = w.findChild<QTabWidget *>())
			tabs->setCurrentIndex(1);
		QTest::qWait(100);
		w.grab().save(shots + QStringLiteral("/notification_rules.png"));
		if (auto *tabs = w.findChild<QTabWidget *>())
			tabs->setCurrentIndex(0);
	}

	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
