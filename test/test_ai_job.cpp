// The AI work queue and its two kinds of ending (project.md, #ai-jobs). The
// holder's answers of 2026-09-01 are what is checked: Stop lets the item in
// flight finish and then halts, Kill abandons it at once; background work
// waits its turn, one job at a time; interactive work does not wait. Then
// the feed judge, the background job there is, under both.
#include "ai_job.h"
#include "ai_jobs_dialog.h"
#include "ai_provider.h"
#include "feed_judge.h"

#include <QAbstractButton>
#include <QApplication>
#include <QEventLoop>
#include <QElapsedTimer>
#include <QTimer>
#include <cstdio>

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const QString &w) {
	if (ok) { ++g_pass; std::printf("  ok    %s\n", qPrintable(w)); }
	else    { ++g_fail; std::printf("  FAIL  %s\n", qPrintable(w)); }
}
static void section(const char *n) { std::printf("\n== %s ==\n", n); }

static void settle(int ms) {
	QEventLoop l;
	QTimer::singleShot(ms, &l, &QEventLoop::quit);
	l.exec();
}

// Until `done` holds, or `most_ms` has gone: a fixed wait for an end state
// failed under ASan on a loaded machine (2026-12-11, 120 ms read before the
// first job ended or after the second had), and the check after it is what
// says whether the state came.
template <typename F>
static void settle_until(F done, int most_ms = 5000) {
	QElapsedTimer t;
	t.start();
	while (!done() && t.elapsed() < most_ms)
		QCoreApplication::processEvents(QEventLoop::WaitForMoreEvents, 5);
}

// Three items, each taking `item_ms`, counted as they finish.
class toy_job : public ai_job {
public:
	explicit toy_job(QString name, bool interactive = false, int item_ms = 20)
	  : m_name(std::move(name)), m_interactive(interactive), m_item_ms(item_ms) {}
	QString title() const override { return m_name; }
	bool interactive() const override { return m_interactive; }
	int items_done = 0;
	int abandoned = 0;
protected:
	void begin() override {
		set_progress(0, 3);
		step();
	}
	void wind_down() override {}   // the item in flight ends it, in step()
	void abandon() override {
		++abandoned;
		m_timer.stop();
	}
private:
	void step() {
		m_timer.setSingleShot(true);
		disconnect(&m_timer, nullptr, this, nullptr);
		connect(&m_timer, &QTimer::timeout, this, [this] {
			++items_done;
			set_progress(items_done, 3);
			add_line(QStringLiteral("item %1").arg(items_done));
			if (stopping()) {
				end(QStringLiteral("stopped"));
				return;
			}
			if (items_done == 3) {
				end(QStringLiteral("done"));
				return;
			}
			step();
		});
		m_timer.start(m_item_ms);
	}
	QString m_name;
	bool    m_interactive;
	int     m_item_ms;
	QTimer  m_timer;
};

// Answers every request after `delay_ms` with the same verdict for each of
// the six stories; counts requests and cancels.
class judge_model : public ai_provider {
public:
	int sends = 0, cancels = 0, delay_ms = 30;
	QString name() const override { return QStringLiteral("judge"); }
	bool available() const override { return true; }
	bool is_external() const override { return false; }
	void send(const QString &, const QString &) override {
		++sends;
		const int mine = sends;
		QTimer::singleShot(delay_ms, this, [this, mine] {
			if (mine <= cancels_before)
				return;   // cancelled: a real provider emits nothing it was asked to drop
			emit finished(QStringLiteral(
			  "[{\"n\":1,\"hide\":false},{\"n\":2,\"hide\":false},{\"n\":3,\"hide\":true,\"why\":\"selling\"},"
			  "{\"n\":4,\"hide\":false},{\"n\":5,\"hide\":false},{\"n\":6,\"hide\":false}]"));
		});
	}
	void cancel() override {
		++cancels;
		cancels_before = sends;
	}
private:
	int cancels_before = 0;
};

static QList<feed_item> stories(int n) {
	QList<feed_item> out;
	const QDateTime t0 = QDateTime::currentDateTimeUtc();
	for (int i = 0; i < n; ++i) {
		feed_item it;
		it.id = QStringLiteral("s%1").arg(i);
		it.author = QStringLiteral("A Friend");
		it.text = QStringLiteral("story number %1").arg(i);
		it.when = t0.addSecs(-i);
		out << it;
	}
	return out;
}

int main(int argc, char **argv) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	QApplication app(argc, argv);

	section("background work runs one job at a time, oldest first");
	{
		ai_job_queue q;
		// The second's items are long, so it is still running when the
		// first is seen to end, however late that is seen.
		toy_job a(QStringLiteral("first")), b(QStringLiteral("second"), false, 300);
		q.add(&a);
		q.add(&b);
		check(a.current() == ai_job::state::running && b.current() == ai_job::state::queued,
		       "the first runs and the second waits its turn");
		check(q.active() == 2, "both count as AI work in progress");
		settle_until([&] { return a.outcome() == "done"; });
		check(a.outcome() == "done" && b.current() == ai_job::state::running,
		       "when the first ends, the second starts");
		settle_until([&] { return b.outcome() == "done"; });
		check(b.outcome() == "done" && q.active() == 0, "and then nothing is left running");
		q.add(&a);
		check(a.current() == ai_job::state::running && q.jobs().last() == &a,
		       "a job asked for again runs again, at the end of the list");
		a.kill();
	}

	section("interactive work does not wait");
	{
		ai_job_queue q;
		toy_job bg(QStringLiteral("batch")), mine(QStringLiteral("annoyed"), true);
		q.add(&bg);
		q.add(&mine);
		check(bg.current() == ai_job::state::running && mine.current() == ai_job::state::running,
		       "started beside a running batch");
		bg.kill();
		mine.kill();
	}

	section("Stop finishes the item in flight; Kill does not");
	{
		ai_job_queue q;
		toy_job a(QStringLiteral("stopped one"), false, 40);
		q.add(&a);
		settle(10);
		a.stop();
		check(a.current() == ai_job::state::stopping, "stopping, while the item is in flight");
		settle(80);
		check(a.items_done == 1 && a.outcome() == "stopped",
		       QString("the item finished, and no other began (%1 done)").arg(a.items_done));

		toy_job k(QStringLiteral("killed one"), false, 40);
		q.add(&k);
		settle(10);
		k.kill();
		settle_until([&] { return k.outcome() == "killed"; });
		check(k.items_done == 0 && k.abandoned == 1 && k.outcome() == "killed",
		       "Kill abandons the item in flight: none finished");

		toy_job both(QStringLiteral("stopped, then killed"), false, 60);
		q.add(&both);
		settle(10);
		both.stop();
		both.kill();
		settle_until([&] { return both.outcome() == "killed"; });
		check(both.items_done == 0 && both.outcome() == "killed",
		       "Kill while stopping does not wait for the item either");

		toy_job first(QStringLiteral("running")), second(QStringLiteral("waiting"));
		q.add(&first);
		q.add(&second);
		second.stop();
		check(second.current() == ai_job::state::ended &&
		          second.outcome() == "stopped before it began",
		       "a job still waiting is taken off the queue by Stop, never started");
		first.kill();
	}

	section("a job destroyed mid-run lets the next one go");
	{
		ai_job_queue q;
		auto *gone = new toy_job(QStringLiteral("gone"));
		toy_job next(QStringLiteral("next"));
		q.add(gone);
		q.add(&next);
		delete gone;
		check(next.current() == ai_job::state::running && q.jobs().size() == 1,
		       "the queue forgets it and starts the next");
		next.kill();
	}

	section("the status-bar line, and nothing when nothing runs");
	{
		ai_job_queue q;
		check(ai_jobs_dialog::summary(&q).isEmpty(), "no AI work, no button");
		toy_job a(QStringLiteral("Judging the feed")), b(QStringLiteral("other"));
		q.add(&a);
		q.add(&b);
		settle(30);
		check(ai_jobs_dialog::summary(&q) == "AI: Judging the feed 1/3 (+1)",
		       QString("names the running job, its progress, and what waits (%1)")
		         .arg(ai_jobs_dialog::summary(&q)));
		a.kill();
		b.kill();
		check(ai_jobs_dialog::summary(&q).isEmpty(), "and is gone when they are");
		check(ai_jobs_dialog::describe(&a) == "Judging the feed -- killed, 1/3",
		       QString("an ended job's row says how it ended and how far it got (%1)")
		         .arg(ai_jobs_dialog::describe(&a)));
	}

	section("the panel lists the work and its log, and its buttons act");
	{
		ai_job_queue q;
		toy_job a(QStringLiteral("listed"), false, 40);
		ai_jobs_dialog dlg(&q);
		q.add(&a);
		settle(60);
		auto *list = dlg.findChild<QObject *>(QStringLiteral("ai_jobs_list"));
		check(list != nullptr, "the list is there");
		auto *stop = dlg.findChild<QAbstractButton *>(QStringLiteral("ai_jobs_stop"));
		check(stop && stop->isEnabled(), "Stop is offered for the running job");
		stop->click();
		settle(80);
		check(a.outcome() == "stopped" && a.items_done == 2,
		       QString("and Stop from the panel lets the item finish (%1 done)").arg(a.items_done));
	}

	section("the feed judge, a background job");
	{
		ai_job_queue q;
		judge_model model;
		feed_judge judge;
		judge.set_queue(&q);
		judge.set_ai(&model);
		judge.want(stories(18), QStringLiteral("anything selling something"));
		check(judge.current() == ai_job::state::running && judge.total() == 18,
		       QString("eighteen stories make a run of 18 (%1)").arg(judge.total()));
		settle_until([&] { return judge.current() == ai_job::state::ended; });
		check(model.sends == 3 && judge.outcome() == "asked about 18 stories" &&
		          judge.hides(QStringLiteral("anything selling something")).size() == 3,
		       QString("three requests of six, and one in each six left out (%1, %2)")
		         .arg(model.sends).arg(judge.outcome()));

		judge_model m2;
		feed_judge stopped;
		stopped.set_queue(&q);
		stopped.set_ai(&m2);
		stopped.want(stories(18), QStringLiteral("politics"));
		stopped.stop();
		settle_until([&] { return stopped.current() == ai_job::state::ended; });
		check(m2.sends == 1 && stopped.done() == 6 &&
		          stopped.outcome() == "stopped; 12 not asked about",
		       QString("Stop: the six asked about are answered and kept, the rest dropped (%1)")
		         .arg(stopped.outcome()));

		judge_model m3;
		feed_judge killed;
		killed.set_queue(&q);
		killed.set_ai(&m3);
		killed.want(stories(18), QStringLiteral("politics"));
		killed.kill();
		settle_until([&] { return killed.current() == ai_job::state::ended; });
		check(m3.cancels == 1 && killed.done() == 0 && killed.outcome() == "killed" &&
		          killed.hides(QStringLiteral("politics")).isEmpty(),
		       "Kill: the request is cancelled and nothing is kept from it");
		killed.want(stories(18), QStringLiteral("politics"));
		check(killed.current() == ai_job::state::running,
		       "the next look asks about them again");
		killed.kill();

		judge_model m4;
		feed_judge first, second;
		first.set_queue(&q);
		second.set_queue(&q);
		first.set_ai(&m4);
		second.set_ai(&m4);
		first.want(stories(6), QStringLiteral("a"));
		second.want(stories(6), QStringLiteral("b"));
		check(second.current() == ai_job::state::queued,
		       "two feeds' judging take turns on the one model");
		settle_until([&] { return second.current() == ai_job::state::ended; });
		check(first.outcome() == "asked about 6 stories" && second.outcome() == "asked about 6 stories",
		       "and both are done");
	}

	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
