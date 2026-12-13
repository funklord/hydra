// The guard that keeps two browsers out of one profile directory.
//
// **It had no test at all, and its correctness rested on a comment.**
// `single_instance` is what stops a second launch opening the same tree, state
// directory and engine profile as a running one -- a shared profile is how a
// tab tree gets written twice and read once -- and every claim about how it
// works was recorded in prose beside the code that makes it work.
//
// The load-bearing claim is about Qt rather than about this project, which is
// what makes it worth pinning: `QLockFile` decides whether a lock is stale by
// comparing the *executable* name it wrote against what the system reports for
// that pid. Were it the **application** name, "Hydra" would never match the
// `hydra` that /proc reports, every live owner would be declared stale, and
// the guard would let a second instance straight through -- silently, and
// exactly when two are running. So this suite sets an application name that
// differs from the executable's and asserts which of the two comes back.
//
// What is deliberately not tested here: taking over a lock left by a process
// that was killed. Inducing it needs either a child to kill or a lock file
// hand-written in QLockFile's own format, and a test that hard-codes another
// library's file format tests the format rather than the guard. The claim is
// recorded in `single_instance.cpp` and remains unheld.
#include "single_instance.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QString>
#include <atomic>

#include <cstdio>
#include <functional>
#include <thread>
#include <unistd.h>

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const QString &w) {
	if (ok) { ++g_pass; std::printf("  ok    %s\n", qPrintable(w)); }
	else    { ++g_fail; std::printf("  FAIL  %s\n", qPrintable(w)); }
}
static void section(const char *n) { std::printf("\n== %s ==\n", n); }

static void spin_until(const std::function<bool()> &done, int ms = 2000) {
	QElapsedTimer t;
	t.start();
	while (!done() && t.elapsed() < ms)
		QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
}

int main(int argc, char **argv) {
	QCoreApplication app(argc, argv);
	// **Deliberately not the executable name.** The assertion below turns on
	// the two being different; with them equal every check here would pass
	// whichever name Qt wrote.
	QCoreApplication::setApplicationName("Hydra");

	const QString root = QDir::tempPath() + "/hydra-instance-test";
	QDir(root).removeRecursively();
	QDir().mkpath(root + "/one");
	QDir().mkpath(root + "/two");

	section("one process may hold a directory");
	{
		single_instance first(root + "/one");
		check(first.acquire(), "the first instance takes it");
		check(first.owner().isEmpty(),
		      "and has nobody to name, having been refused by nobody");

		single_instance second(root + "/one");
		check(!second.acquire(), "a second instance pointed at it is refused");
		check(!second.owner().isEmpty(),
		      QString("and is told who has it (%1)").arg(second.owner()));

		// **The Qt claim, pinned.** `owner()` is built from
		// `QLockFile::getLockInfo`, whose name field is what the staleness
		// check compares against /proc. It must be the executable, because
		// the application name would never match.
		check(second.owner().contains("test_instance"),
		      QString("named by the executable, which is what the staleness "
		               "check compares (%1)").arg(second.owner()));
		check(!second.owner().contains("Hydra"),
		      "and not by the application name, which would never match "
		      "/proc and would make every live owner look stale");
		check(second.owner().contains(QString::number(::getpid())),
		      QString("with the pid holding it (%1)").arg(second.owner()));
	}

	section("a lock that cannot be made is not a lock somebody holds");
	{
		// `tryLock` answers false for both, and the caller could not tell them
		// apart -- so an app-data directory that is not writable was reported
		// as "hydra is already running (an instance that left <path> behind)",
		// naming a lock file that had never been created and sending somebody
		// to quit a browser that was not running.
		//
		// **The error values were measured rather than read off the
		// documentation**, and the first guess would have been dead code: a
		// directory `mkpath` cannot create gives `UnknownError`, not
		// `PermissionError`. Both shapes are exercised here for that reason.
		if (geteuid() == 0) {
			std::printf("  skip  running as root, which can write anywhere\n");
		} else {
			const QString ro = root + "/read-only";
			QDir().mkpath(ro);
			QFile::setPermissions(ro, QFile::ReadOwner | QFile::ExeOwner);

			single_instance shut_out(ro + "/data");
			check(!shut_out.acquire(),
			       "a directory it cannot write is not acquired");
			check(shut_out.locked_out(),
			       "and says the lock could not be made");
			check(shut_out.owner().isEmpty(),
			       QString("naming nobody, because there is nobody (%1)")
			         .arg(shut_out.owner().isEmpty() ? QString("empty")
			                                          : shut_out.owner()));
			check(!shut_out.lock_path().isEmpty() &&
			          shut_out.lock_path().startsWith(ro),
			       QString("with the path it tried (%1)")
			         .arg(shut_out.lock_path()));

			single_instance shut_out_2(ro);
			check(!shut_out_2.acquire() && shut_out_2.locked_out(),
			       "and the same for a directory that exists and is read-only, "
			       "which Qt reports as a different error");

			QFile::setPermissions(ro, QFile::ReadOwner | QFile::WriteOwner |
			                           QFile::ExeOwner);

			// The control, and the whole point of the section: a lock that IS
			// held must still report an owner rather than this.
			single_instance holder(root + "/held");
			check(holder.acquire(), "a writable directory is acquired");
			single_instance refused(root + "/held");
			check(!refused.acquire(), "a second instance is refused");
			check(!refused.locked_out(),
			       "and does NOT say the lock could not be made, which is what "
			       "separates the two answers");
			check(!refused.owner().isEmpty(),
			       QString("it names the holder instead (%1)")
			         .arg(refused.owner()));
		}
	}

	section("a different directory is a different application");
	{
		// The whole reason everything is keyed on the directory rather than on
		// a fixed name: two runs pointed at different profiles are two
		// applications, which is what makes an isolated test run possible.
		single_instance one(root + "/one");
		single_instance two(root + "/two");
		check(one.acquire(), "one profile is taken");
		check(two.acquire(), "and the other is taken as well, not refused");
	}

	section("the directory is released when its holder goes");
	{
		{
			single_instance held(root + "/one");
			check(held.acquire(), "held once");
		}
		single_instance again(root + "/one");
		check(again.acquire(),
		      "and taken again after the holder was destroyed, rather than "
		      "leaving a lock nothing can clear");
	}

	section("a refused instance hands its argument over");
	{
		single_instance holder(root + "/one");
		check(holder.acquire(), "the holder has the directory");

		QString got;
		bool arrived = false;
		holder.on_message([&](const QString &m) { got = m; arrived = true; });

		single_instance late(root + "/one");
		check(!late.acquire(), "a later instance is refused");
		check(late.hand_over("https://example.test/page"),
		      "and hands its argument to the one holding it");
		spin_until([&] { return arrived; });
		check(arrived, "which arrives");
		check(got == "https://example.test/page",
		      QString("whole, rather than truncated or empty (%1)").arg(got));

		// An empty message is the "launched again with nothing to open" case,
		// which must still be delivered -- it is a request to come to the
		// front, and dropping it makes a second launch do nothing at all.
		arrived = false;
		got = "unset";
		check(late.hand_over(QString()), "an empty message is handed over too");
		spin_until([&] { return arrived; });
		check(arrived && got.isEmpty(),
		      QString("and delivered as empty rather than dropped (%1)")
		          .arg(arrived ? "arrived" : "never arrived"));
	}

	// **A command's question, and the holder's answer** (#site-app-export):
	// `hydra --messages` asks the running copy to save. The question is not a
	// hand-over -- it must never be opened as an address -- and the answer
	// comes back on the same connection. Asked from another thread, since
	// the asker waits and the holder answers from its event loop.
	section("a request is answered, and is not handed over as an address");
	{
		single_instance holder(root + "/four");
		check(holder.acquire(), "the holder has the directory");
		QString handed = "none";
		holder.on_message([&](const QString &m) { handed = m; });
		holder.on_request([](const QString &r) {
			return r == QLatin1String("save-site-apps") ? QStringLiteral("saved")
			                                            : QStringLiteral("unknown request");
		});
		QString reply;
		bool answered = false;
		std::atomic<bool> finished{ false };
		std::thread asker([&] {
			single_instance late(root + "/four");
			answered = late.ask(QStringLiteral("save-site-apps"), &reply, 3000);
			finished = true;
		});
		spin_until([&] { return finished.load(); }, 5000);
		asker.join();
		check(answered && reply == "saved", QString("the answer comes back (%1)").arg(reply));
		QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
		check(handed == "none", QString("and nothing was opened (%1)").arg(handed));

		QDir().mkpath(root + "/five");
		single_instance nobody(root + "/five");
		QElapsedTimer clock;
		clock.start();
		check(!nobody.ask(QStringLiteral("save-site-apps"), &reply, 3000) && clock.elapsed() < 2000,
		      QString("with nobody running, no answer, and no long wait (%1 ms)").arg(clock.elapsed()));
	}

	section("with nobody holding it there is nobody to hand to");
	{
		// The control for the section above: `hand_over` must be able to fail,
		// or "it handed over" says nothing.
		QDir().mkpath(root + "/three");
		single_instance alone(root + "/three");
		check(!alone.hand_over("anything"),
		      "handing over to an empty directory fails rather than "
		      "reporting a delivery nobody received");
	}

	QDir(root).removeRecursively();
	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
