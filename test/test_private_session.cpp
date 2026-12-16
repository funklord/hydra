// A private window's directory (private_session.h): what comes along, what is
// changed in the copy, that it goes, and that nothing else does. That a real
// one leaves no trace is test/live/private_window.py.
#include "data_dirs.h"
#include "private_session.h"
#include "settings_dialog.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLockFile>
#include <QSettings>
#include <QTemporaryDir>
#include <cstdio>
#include <unistd.h>
#include <utime.h>

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const QString &what) {
	std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", qPrintable(what));
	ok ? ++g_pass : ++g_fail;
}
static void section(const char *n) { std::printf("\n== %s ==\n", n); }
static void put(const QString &path, const QByteArray &text) {
	QDir().mkpath(QFileInfo(path).path());
	QFile f(path);
	if (!f.open(QIODevice::WriteOnly) || f.write(text) != text.size())
		std::printf("  (could not write %s)\n", qPrintable(path));
}
static QByteArray get(const QString &path) {
	QFile f(path);
	return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray("(none)");
}

int main(int argc, char **argv) {
	std::setvbuf(stdout, nullptr, _IOLBF, 0);
	QTemporaryDir scratch;
	const QDir at(scratch.path());
	const QString run = at.filePath("run"), theirs = at.filePath("data"), tree = at.filePath("trees");
	QDir().mkpath(run);
	QFile::setPermissions(run, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
	qputenv("XDG_RUNTIME_DIR", run.toLocal8Bit());
	QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, at.filePath("config"));
	QCoreApplication app(argc, argv);
	app.setApplicationName("Hydra");
	const auto left = [&] { return QDir(run).entryList({ "hydra-private-*" }, QDir::Dirs); };

	put(theirs + "/yt-dlp/yt-dlp", "the program");
	put(theirs + "/extractors.json", "{}");
	put(tree + "/policy.ini", "[policy]\n");
	put(tree + "/filters-subscribed/a/list.txt", "! list");
	put(tree + "/tree.txt", "where I have been");
	put(tree + "/readings.ini", "what I looked up");
	put(tree + "/state/ab.blob", "a tab's past");
	{
		QSettings s(QSettings::IniFormat, QSettings::UserScope, "hydra", "hydra");
		s.setValue("ui/appearance", "dark");
		s.setValue("phoneLink/host", "key");
		s.setValue("sites/pushMessages", true);
	}

	section("what cannot come along");
	QString why;
	if (geteuid() == 0) {
		std::printf("  SKIPPED: root reads every file, so an unreadable one was NOT tested\n");
	} else {
		QFile::setPermissions(tree + "/policy.ini", QFile::Permissions());
		{
			private_session s;
			const bool opened = s.begin(theirs, tree, &why);
			check(!opened && why.contains("policy.ini"), "site rules that cannot be read: no window, " + why);
			check(!private_session::active() && data_dirs::data() != s.directory() + "/data", "and nothing is moved");
		}
		check(left().isEmpty(), "nor left");
		QFile::setPermissions(tree + "/policy.ini", QFile::ReadOwner | QFile::WriteOwner);
	}

	section("what one of them left");
	const QString dead = run + "/hydra-private-dead", held = run + "/hydra-private-held",
	              fresh = run + "/hydra-private-new", old = run + "/hydra-private-old";
	put(dead + "/data/tree.txt", "x");
	put(dead + "/lock", "");
	put(held + "/data/tree.txt", "x");
	put(fresh + "/data/tree.txt", "x");
	put(old + "/data/tree.txt", "x");
	QFile::link(theirs + "/yt-dlp", dead + "/data/yt-dlp");
	const utimbuf hour{ time(nullptr) - 3600, time(nullptr) - 3600 };
	utime(old.toLocal8Bit().constData(), &hour);
	// A pid no process has, as a killed one's lock holds.
	put(dead + "/lock", "4194304\nhydra\n" + QSysInfo::machineHostName().toUtf8() + "\n");
	QLockFile holding(held + "/lock");
	holding.setStaleLockTime(0);
	check(holding.tryLock(0), "(a window is open in one)");
	utime((held + "/lock").toLocal8Bit().constData(), &hour);
	check(private_session::sweep() == 2, "two are removed");
	check(!QFileInfo::exists(dead) && !QFileInfo::exists(old), "the killed one's, and one that never got its lock");
	check(QFileInfo::exists(held), "not an open window's, however long it has been open");
	check(QFileInfo::exists(fresh), "nor one being made this moment");
	check(get(theirs + "/yt-dlp/yt-dlp") == "the program", "and what it linked to is untouched");
	holding.unlock();
	QDir(held).removeRecursively();
	QDir(fresh).removeRecursively();

	section("a private window");
	{
		private_session s;
		why.clear();
		const bool opened = s.begin(theirs, tree, &why);
		check(opened, "opens" + why);
		check(private_session::active() && data_dirs::data() == s.directory() + "/data" &&
		          data_dirs::cache().startsWith(s.directory()), "everything is kept in its directory");
		const QDir d(data_dirs::data());
		check(get(d.filePath("policy.ini")) == "[policy]\n" && get(d.filePath("filters-subscribed/a/list.txt")) == "! list" &&
		          get(d.filePath("extractors.json")) == "{}", "the site rules and the filter lists came along");
		check(!d.exists("tree.txt") && !d.exists("readings.ini") && !d.exists("state"), "and where they have been did not");
		check(get(d.filePath("yt-dlp/yt-dlp")) == "the program", "the updated yt-dlp is reached");
		QSettings in(QSettings::IniFormat, QSettings::UserScope, "hydra", "hydra");
		check(in.value("ui/appearance") == "dark" && in.fileName().startsWith(s.directory()), "the settings are a copy");
		check(!in.contains("phoneLink/host"), "without the phone");
		check(!settings_store::messenger_background() && !settings_store::push_messages() &&
		          !settings_store::ytdlp_auto_update(), "and what works by itself is off, as Hydra reads it");
		in.setValue("ui/appearance", "light");
		in.sync();
	}
	check(left().isEmpty(), "closed, its directory is gone");
	check(get(theirs + "/yt-dlp/yt-dlp") == "the program", "and the yt-dlp it used is not");
	check(get(at.filePath("config/hydra/hydra.ini")).contains("appearance=dark"), "the person's settings are as they were");

	section("the address it is handed");
	qputenv("HYDRA_PRIVATE_OPEN", "https://example.com/");
	check(private_session::take_open() == "https://example.com/" && !qEnvironmentVariableIsSet("HYDRA_PRIVATE_OPEN"),
	      "is taken once, and not passed on to what is started from here");

	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
