// Which dictionaries what is typed is checked with (spelling.h). That the
// engine then marks a word and offers another is test/live/try_spelling.cpp.
#include "settings_dialog.h"
#include "spelling.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QSettings>
#include <QTemporaryDir>
#include <cstdio>

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const QString &what) {
	std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", qPrintable(what));
	ok ? ++g_pass : ++g_fail;
}
static void section(const char *n) { std::printf("\n== %s ==\n", n); }
using list = QStringList;

int main(int argc, char **argv) {
	std::setvbuf(stdout, nullptr, _IOLBF, 0);
	QCoreApplication app(argc, argv);
	QTemporaryDir dir;
	QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());

	section("following the system");
	const list many{ "en_AU", "en_GB", "en_US", "pt_BR", "pt_PT", "sv_SE" };
	check(spelling::following({ "en-US", "en-Latn-US", "en" }, many) == list{ "en_US" }, "its own region's, and once");
	check(spelling::following({ "en-GB", "en" }, many) == list{ "en_GB" }, "British English is checked as that");
	check(spelling::following({ "en" }, many) == list{ "en_US" } && spelling::following({ "pt" }, many) == list{ "pt_BR" },
	      "no region said: the usual one");
	check(spelling::following({ "en-IE" }, { "en_AU", "en_US" }) == list{ "en_US" }, "a region with none of its own: the usual one");
	check(spelling::following({ "sv-SE", "en-US" }, many) == list({ "sv_SE", "en_US" }), "two languages, both, in order");
	check(spelling::following({ "fi-FI" }, many).isEmpty() && spelling::following({ "C" }, many).isEmpty() &&
	          spelling::following({ "en-US" }, {}).isEmpty(), "none installed for it, none");
	check(spelling::following({ "es-419" }, { "es_ES" }) == list{ "es_ES" } &&
	          spelling::following({ "sr-Latn-RS" }, { "sr_RS" }) == list{ "sr_RS" }, "regions by number and scripts are read");
	check(spelling::unchecked({ "sv-SE", "en-US", "C" }, { "en_US" }) == list{ "Swedish" }, "and what is not checked is named");
	check(spelling::name_of("en_US") == "English (United States)" && spelling::name_of("xx_thing") == "xx_thing",
	      "a dictionary by its name: " + spelling::name_of("en_US"));

	section("what is installed");
	QDir().mkpath(dir.filePath("bdic"));
	for (const char *f : { "sv_SE.bdic", "en_US.bdic", "README" }) {
		QFile made(dir.filePath(QString("bdic/") + f));
		if (!made.open(QIODevice::WriteOnly))
			check(false, "could not make a dictionary");
	}
	qputenv("QTWEBENGINE_DICTIONARIES_PATH", dir.filePath("bdic").toLocal8Bit());
	check(spelling::installed() == list({ "en_US", "sv_SE" }), "the dictionaries in the engine's directory");

	section("the choice, as it is kept");
	const auto kept = [] { return QSettings(QSettings::IniFormat, QSettings::UserScope, "hydra", "hydra").contains("spelling/languages"); };
	using store = settings_store::spelling_choice;
	check(settings_store::spelling().follow && !kept(), "nothing chosen follows the system, and writes nothing");
	settings_store::set_spelling(store{ true, {} });
	check(!kept(), "nor does an OK with nothing changed");
	settings_store::set_spelling(store{ false, {} });
	check(kept() && !settings_store::spelling().follow && settings_store::spelling().languages.isEmpty(), "off is a choice, and kept");
	settings_store::set_spelling(store{ false, { "sv_SE", "en_US" } });
	check(settings_store::spelling().languages == list({ "sv_SE", "en_US" }), "two languages are two");
	settings_store::set_spelling(store{ false, { "sv_SE" } });
	check(settings_store::spelling().languages == list{ "sv_SE" }, "and one is one");
	settings_store::set_spelling(store{ true, {} });
	check(settings_store::spelling().follow && !kept(), "following again, the key is gone");

	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
