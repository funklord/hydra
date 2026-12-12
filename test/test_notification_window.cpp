// The notification filter's window (project.md, #notification-filter),
// driven through its own widgets on a store in a temporary directory: the
// history listed and searched, the marks from the selected row with their
// reach, and the rules edited, checked as typed, and saved.
#include "notification_filter.h"
#include "notification_window.h"

#include <QApplication>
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

// The verdict column of the row whose notification text contains `what`.
static QString verdict_of(QTreeWidget *list, const QString &what) {
	for (int i = 0; i < list->topLevelItemCount(); ++i)
		if (list->topLevelItem(i)->text(4).contains(what))
			return list->topLevelItem(i)->text(2);
	return QStringLiteral("(no row)");
}

static void select(QTreeWidget *list, const QString &what) {
	for (int i = 0; i < list->topLevelItemCount(); ++i)
		if (list->topLevelItem(i)->text(4).contains(what))
			list->setCurrentItem(list->topLevelItem(i));
}

int main(int argc, char **argv) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	QApplication app(argc, argv);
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
		check(list->topLevelItem(0)->text(4).startsWith("Mamma"), "newest first");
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
		check(marks->count() == 2 && marks->item(1)->text() == "loud app \"com.shop\" text \"has shipped\"",
		       "the marks are listed as the rules they are");

		notification_store again(dir.path());
		check(again.load(&why) && again.filter.marks().size() == 2,
		       "and they were saved, read back by another store");

		select(list, "shipped");
		unmark->click();
		check(marks->count() == 0 && verdict_of(list, "Shoes") == "left",
		       "Unmark takes back every mark that reaches it, the app's ban included");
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

	section("what a loud one does, ticked, is the alert line");
	{
		auto *torch = w.findChild<QCheckBox *>("notification_alert_torch");
		auto *alarm = w.findChild<QCheckBox *>("notification_alert_alarm");
		auto *screen = w.findChild<QCheckBox *>("notification_alert_screen");
		check(torch && alarm && screen, "three boxes");
		if (!torch || !alarm || !screen)
			return 1;
		check(torch->isChecked() && !alarm->isChecked() && screen->isChecked() &&
		          !rules->toPlainText().contains("alert"),
		      "with no alert line, they show the default and write nothing");
		alarm->click();
		check(rules->toPlainText().endsWith("forget 90d\nalert torch alarm screen\n"),
		      QString("a click adds the line (%1)").arg(rules->toPlainText()));
		torch->click();
		screen->click();
		alarm->click();
		check(rules->toPlainText().count("alert") == 1 && rules->toPlainText().contains("alert quiet\n"),
		      "later clicks change that line rather than adding more");
		rules->setPlainText("alert alarm # at night\nhide app com.shop\n");
		check(!torch->isChecked() && alarm->isChecked() && !screen->isChecked(), "typed, the boxes follow");
		screen->click();
		check(rules->toPlainText() == "alert alarm screen\nhide app com.shop\n",
		      QString("the line written where it was (%1)").arg(rules->toPlainText()));
		check(save->isEnabled(), "and saved as any edit is");
		save->click();
		QString why;
		notification_store again(dir.path());
		check(again.load(&why) && again.filter.rules.alert == (notification_alert_alarm | notification_alert_screen),
		      "a store loaded afresh reads it");
	}

	// A picture to look at, where the caller asked for one (HYDRA_SHOTS, as
	// the live drivers take it).
	const QString shots = qEnvironmentVariable("HYDRA_SHOTS");
	if (!shots.isEmpty()) {
		search->clear();
		w.resize(1000, 560);
		w.show();
		w.grab().save(shots + QStringLiteral("/notification_window.png"));
	}

	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
