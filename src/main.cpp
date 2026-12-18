/*! @file
 * @target hydra
 *
 * Without this the program is called `src`: fmake names a program after the
 * file that defines main(), or after the containing directory when that file
 * is main.cpp. Naming it here rather than in a build file keeps the fact where
 * the entry point is.
 */
// The version and the day it was raised, from `hydra.pro`, which says why. A
// build that reads the sources alone has no stamp and falls back below.
//
// **Asked for by name, not found wherever one lies.** `__has_include` took
// any `build_stamp.h` on the include path, and fmake, building the desktop
// from the tree, keeps the headers of an Android build directory on its path:
// the desktop binary would have named the commit the phone's build was made
// from (fmake's report, 2026-11-09, confirmed with a fixture). Only the qmake
// build that writes the stamp defines HYDRA_STAMPED.
#ifdef HYDRA_STAMPED
#include "build_stamp.h"
#endif
// HYDRA_LEFT_OUT: the components this build's configuration left out, said by
// --version (project.md #build-config).
#include "config.h"

// **A version to fall back on when the build does not supply one.**
//
// `hydra.pro` writes `HYDRA_VERSION` into build_stamp.h, and a build that
// reads the sources rather than the project file cannot know that: fmake got
// 135 of these 136 sources compiled and stopped here, on the one line that
// reads the macro, with the only error in the run.
//
// The guard rather than an annotation carrying the number, because the number
// belongs in `VERSION` and nowhere else -- `code-style.md` gives that file as
// the single place a version is stated, and a copy in a source comment goes
// stale on the first release. This says only that there is a version and this
// build was not told it.
//
// It is also the shape fmake already looks for: a macro with VERSION as a
// component of its name, guarded by `#ifndef`, defined to a string literal.
// It reports such a file rather than resolving it -- it can see the tree has a
// VERSION file saying something else, and cannot know that "unknown" is wrong.
#ifndef HYDRA_VERSION
#define HYDRA_VERSION "unknown (built without a version)"
#endif

#ifndef HYDRA_DATE
#define HYDRA_DATE ""
#endif

#include "main_window.h"
#include "data_dirs.h"
#include "private_session.h"
#include "media_detector.h"   // play_edition
#include "notification_filter.h"
#include "qtkit/qtkit_finger.h"
#include "settings_dialog.h"   // settings_store
#include "still_lists.h"
#include "theme.h"
#ifdef Q_OS_ANDROID
#include "android_dialogs.h"
#include "android_intents.h"
#include "android_tls.h"
#include "store_view.h"
#include <QJniObject>
#endif
#include "policy_engine.h"
#include "request_filter.h"
// Desktop only, and excluded from the Android build in `hydra.pro` for the
// reason the guard block below gives: Android runs one process per
// application, so there is no second one to keep out.
#ifndef Q_OS_ANDROID
#include "single_instance.h"
#include "site_app_command.h"
#endif
// The single place that names a concrete backend (architecture doc sec 19.2). The
// whole point of the seam is that this is the only file that has to know, and
// that is measured rather than asserted -- every other translation unit
// compiles for arm64 unchanged.
//
// **The property, not a count, because the count rots and the property does
// not.** This said "the other fifty-one translation units" and the tree has
// since grown to seventy-six, which is the shape of stale claim that nobody
// re-derives because it reads as settled. What is worth checking is the seam
// itself, and one command does it:
//
//     grep -l '#include "\(qtwebengine_\|android_view\)' src/*.cpp src/*.h
//
// It must answer with this file and the backend implementations themselves --
// nothing else. Two other files mention a backend by name in a comment, which
// is prose about the seam rather than a dependency on it.
#ifdef Q_OS_ANDROID
#include "android_view.h"
#else
#include "qtwebengine_factory.h"
#include "qtwebengine_notifications.h"
#endif
#include "torrent_download_source.h"

#include <QApplication>
#include <QIcon>
#include <QByteArray>
#include <QDir>
#include <QFileInfo>
#include <cstdio>

#include "accept_language.h"
#include "address_input.h"

#include <QLocale>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimer>
#include <QtGlobal>

int main(int argc, char *argv[]) {
	// **Before anything else, because it must not need a display.** A version
	// flag that starts a browser is not one: `hydra --version` used to fall
	// through to the argument classifier, be read as something to open, and
	// raise a window -- which on a machine with no display hangs until
	// somebody kills it. Measured that way while installing this build.
	//
	// **First statement, and that was learned by running it.** The first
	// attempt put this below the single-instance guard and above the
	// classifier, which reads as "early" and is not: `QApplication` is
	// constructed in between, and with no display it aborts before reaching
	// here -- *"no Qt platform plugin could be initialized"*, exit 134, the
	// version never printed. Nothing about the source said so.
	//
	// The first line is what a script would parse, so it is the plain
	// `name version` and nothing else. The Qt line is here because an
	// evening was lost this week to not knowing which of three Qt builds a
	// binary was running against, and the answer is free at runtime.
	//
	// **The copyright line, and no licence line.** `harmonization.md` asks
	// that the holder be named in `--version`, in an About window and in the
	// README, and naming them is factual -- authorship vests on its own and
	// saying who wrote something grants nothing. This project states no terms
	// anywhere and `debian/copyright` says so; a licence line here would be
	// inventing one, which is the copyright holder's alone.
	//
	// The year is the year the work began, taken from the first commit rather
	// than chosen: `git log --reverse --format=%ad --date=short | head -1`
	// answers 2026-07-29.
	if (argc > 1 && QString::fromLocal8Bit(argv[1]) == QLatin1String("--version")) {
		std::printf("hydra %s\n", HYDRA_VERSION);
		if (HYDRA_DATE[0])
			std::printf("version of %s\n", HYDRA_DATE);
		std::printf("Qt %s (built against %s)\n", qVersion(), QT_VERSION_STR);
		if (HYDRA_LEFT_OUT[0])
			std::printf("built without: %s\n", HYDRA_LEFT_OUT);
		std::printf("Copyright (C) 2026 Nabeel Sowan <nabeel@vibes.se>\n");
		return 0;
	}

	// **And `--help`, for the same reason and in the same place.** There was
	// none, and the absence was not quiet: `--help` fell past the url
	// classifier, was read as the name of a tab tree to open, and opened a
	// browser on an empty one -- leaving a file called `--help` in whatever
	// directory the command was run from, because that is what opening a tree
	// that is not there does. Measured before this was written.
	//
	// The text says what the program takes and nothing about what it is for;
	// a usage message is read by somebody who already knows.
	if (argc > 1 && (QString::fromLocal8Bit(argv[1]) == QLatin1String("--help") ||
	                  QString::fromLocal8Bit(argv[1]) == QLatin1String("-h"))) {
		std::printf(
		  "Usage: hydra [FILE|URL]...\n"
		  "\n"
		  "With no argument, opens the personal tab tree in the application's\n"
		  "data directory, seeded from an example on first run.\n"
		  "\n"
		  "  FILE           a tab tree to open instead of the personal one.\n"
		  "                 Only the first argument can name one\n"
		  "  URL            an http, https or file address, opened as a page\n"
		  "                 in the tree. Several may be given and each opens\n"
		  "                 a tab, in the order given, ending on the first\n"
		  "  --private      a private window: a browser of its own that starts\n"
		  "                 with your settings and site rules, no tabs and no\n"
		  "                 logins, and forgets everything but the files\n"
		  "                 downloaded when it closes. With URLs, opens them\n"
		  "  --version      print the version, the Qt it runs against, and\n"
		  "                 the copyright holder\n"
		  "  --sort-notifications [--rules FILE] [--keep]\n"
		  "                 read `adb shell dumpsys notification --noredact`\n"
		  "                 on standard input and print what the notification\n"
		  "                 filter would do with each: loud, leave or hide,\n"
		  "                 and why; --keep adds them to the history\n"
		  "  --notifications [--rules FILE] [QUERY]\n"
		  "                 search the history, newest first: app:, from:,\n"
		  "                 channel:, category:, is:, after:, before:, words,\n"
		  "                 \"phrases\", and - to exclude\n"
		  "  --mark-notification ID highlight|audible|show|strengthen|weaken|ban|unmark|noise|not-noise|varies|not-varies [REACH]\n"
		  "                 mark one from the history, and its kind with it;\n"
		  "                 REACH is app, channel, from, or words that make\n"
		  "                 it the type. A highlight wins over a ban\n"
		  "  --messages [--site SITE] [--thread ID] [--since WHEN] [--threads]\n"
		  "             [--no-save]\n"
		  "                 print what Messenger and the feed have read, one\n"
		  "                 JSON object a line: every line kept, or with\n"
		  "                 --threads one per conversation. --since keeps\n"
		  "                 what was first read at or after WHEN (an ISO time,\n"
		  "                 or 30m, 6h, 2d). A running Hydra is asked to save\n"
		  "                 first, unless --no-save\n"
		  "  --messages --read THREAD [--older N|all] [--again]\n"
		  "             [--structure]\n"
		  "                 have the running Hydra open a Messenger\n"
		  "                 conversation now, and N pages before it or all\n"
		  "                 of it back to its start, with its photos and\n"
		  "                 videos, then print it: only what is not kept yet,\n"
		  "                 unless --again. Facebook is asked slowly, at\n"
		  "                 most 60 times an hour, so a long conversation\n"
		  "                 takes hours the first time. It ends when this\n"
		  "                 command does. Nothing is marked seen on\n"
		  "                 Facebook by it. With --structure, each\n"
		  "                 message's shape, its words masked, is written\n"
		  "                 beside its photos\n"
		  "  --messages --structure\n"
		  "                 the running Hydra writes that shape for the next\n"
		  "                 conversation you open in its Messenger window;\n"
		  "                 nothing is opened for you\n"
		  "  --forget-notifications [--dry-run]\n"
		  "                 apply the rules file's forget lines (90d, 2GB,\n"
		  "                 each with a search) to the history now\n"
		  "  --help, -h     print this\n"
		  "\n"
		  "Qt's own options are accepted as well and are consumed before any\n"
		  "of the above is read, so -platform and -style work as usual.\n"
		  "\n"
		  "Environment:\n"
		  "  HYDRA_MAX_LIVE_VIEWS   how many tabs keep a live web view, 1 to\n"
		  "                         64; the rest are suspended. Overrides the\n"
		  "                         setting.\n");
		return 0;
	}

#ifndef Q_OS_ANDROID
	// What the site apps have read, for another program (#site-app-export).
	if (argc > 1 && QString::fromLocal8Bit(argv[1]) == QLatin1String("--messages"))
		return site_app_command(argc, argv);
#endif

	// **The notification filter, tried on a phone's real notifications**
	// (project.md, #notification-filter), before any app runs on the phone:
	// a dump on standard input, the person's rules from a file, a verdict a
	// line. No window, no engine, no profile: it reads and prints.
	if (argc > 1 && (QString::fromLocal8Bit(argv[1]) == QLatin1String("--sort-notifications") ||
	                  QString::fromLocal8Bit(argv[1]) == QLatin1String("--notifications") ||
	                  QString::fromLocal8Bit(argv[1]) == QLatin1String("--mark-notification") ||
	                  QString::fromLocal8Bit(argv[1]) == QLatin1String("--forget-notifications"))) {
		QStringList args;
		for (int i = 1; i < argc; ++i)
			args << QString::fromLocal8Bit(argv[i]);
		return notification_command(args);
	}

#ifndef Q_OS_ANDROID
	// **A private window** (project.md #private-window), set up before any
	// setting is read. Declared before everything else that lives as long as
	// the program, so that it goes last: it removes the directory they write.
	private_session private_window;
	QString private_open;
	for (int i = 1; i < argc; ++i) {
		if (qstrcmp(argv[i], "--private") != 0)
			continue;
		for (int j = i; j + 1 < argc; ++j)
			argv[j] = argv[j + 1];
		argv[--argc] = nullptr;
		private_open = private_session::take_open();
		QString from = private_session::take_tree_dir(), why;
		// Where `AppDataLocation` will be once the program has its name.
		const QString data = QDir(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation))
		                       .filePath(QStringLiteral("Hydra"));
		if (!private_window.begin(data, from.isEmpty() ? data : from, &why)) {
			std::fprintf(stderr, "hydra: no private window: %s\n", qUtf8Printable(why));
			return 1;
		}
		break;
	}
#endif

	// Desktop Linux only: force the xcb platform plugin unless the environment
	// has already chosen one, so the X11 behaviour this design relies on
	// (architecture doc sec 2/sec 14) stays predictable, and a Wayland session runs
	// under XWayland. Every other target has one sensible platform plugin --
	// Windows, macOS, and Android each pick correctly on their own -- so forcing
	// anything there would be actively wrong. Q_OS_LINUX is also defined on
	// Android, hence the second half of the guard.
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
	if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
		qputenv("QT_QPA_PLATFORM", QByteArray("xcb"));
#endif

	// **Tell the engine what locale it is running in, before it starts.**
	//
	// Qt WebEngine passes no `--lang`, so Chromium's ICU falls back to a bare
	// language. Measured against the Chromium beside it on a machine whose
	// `LANG` is `en_US.UTF-8`: `Intl.DateTimeFormat().resolvedOptions().locale`
	// answered "en" here and "en-US" there, and `Intl.Collator` and
	// `Intl.NumberFormat` agreed with it -- while `Accept-Language`,
	// `navigator.language` and `navigator.languages` were identical in both. A
	// browser that says en-US and resolves to en is disagreeing with itself,
	// and a site that stores a locale and checks it later reads a change that
	// never happened. Reported as Teams showing "Language changes detected
	// (English)" on every load, in hydra and in no other browser.
	//
	// Appended rather than assigned, so a flag somebody set for their own
	// reasons survives, and skipped entirely if they have already said `--lang`
	// -- an explicit choice outranks this one.
	{
		const QString tag =
		  accept_language::primary_tag(QLocale::system().uiLanguages());
		const QByteArray existing = qgetenv("QTWEBENGINE_CHROMIUM_FLAGS");
		if (!tag.isEmpty() && !existing.contains("--lang=")) {
			QByteArray flags = existing;
			if (!flags.isEmpty())
				flags += ' ';
			flags += "--lang=" + tag.toUtf8();
			qputenv("QTWEBENGINE_CHROMIUM_FLAGS", flags);
		}
	}

#if !defined(Q_OS_ANDROID)
	// **Compositing in memory unless chosen otherwise** (holder, 2026-12-15):
	// with the GPU compositing, Qt WebEngine 6.10.2 froze Hydra twice in a
	// day -- the main thread on the compositor's bindings, the in-process GPU
	// thread in `Compositor::bind` waiting for it. Appended, and left alone
	// where somebody's own flags already say how.
	const bool gpu = settings_store::gpu_compositing();
	{
		QByteArray flags = qgetenv("QTWEBENGINE_CHROMIUM_FLAGS");
		if (!gpu && !flags.contains("gpu-compositing")) {
			if (!flags.isEmpty())
				flags += ' ';
			flags += "--disable-gpu-compositing";
			qputenv("QTWEBENGINE_CHROMIUM_FLAGS", flags);
		}
		qInfo("engine: pages put together %s (%s)%s",
		      flags.contains("--disable-gpu-compositing") ? "in memory" : "on the graphics card",
		      settings_store::compositing_choice().isEmpty() ? "the default" : "chosen",
		      !gpu && !flags.contains("--disable-gpu-compositing") ? "; the environment's flags decide" : "");
	}
#endif

	// Recommended for Qt WebEngine.
	QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);

	// Custom URL schemes must be registered before the engine initialises, so
	// this cannot move later. Each download source names the non-web schemes it
	// claims; without the registration Chromium treats them as external
	// protocols and drops such navigations before anything of ours can see them
	// (sec 11.4). The list is empty when the feature is not built, and then
	// nothing changes.
#ifndef Q_OS_ANDROID
	qtwebengine_factory::register_url_schemes(torrent_download_source::url_schemes());
	qtwebengine_factory::register_resource_scheme();
#endif

	QApplication app(argc, argv);
#ifdef Q_OS_ANDROID
	// **Which edition this is, said once at start**, so the emulator checks
	// can hold the build to the apk it claims to be (`tool/emulator_checks.py`)
	// -- the full one is what they test first, and the Play one second.
	qInfo("hydra: %s edition", play_edition() ? "play" : "full");
#endif
#ifdef Q_OS_ANDROID
	// **The beat a watchdog in HydraActivity listens for**, so a main thread
	// left waiting for a surface while the activity is stopped can be freed.
	// See that class.
	{
		auto *beat = new QTimer(&app);
		QObject::connect(beat, &QTimer::timeout, [] {
			QJniObject::callStaticMethod<void>("se/vibes/hydra/HydraActivity", "beat");
		});
		beat->start(1000);
	}
#endif
	// A tap on a row leaves every list where it was scrolled (still_lists.h).
	still_lists::install();
#ifdef Q_OS_ANDROID
	// Dialogs here were laid out for a desktop and come up wider than a phone
	// screen, which puts their buttons off the edge with no way to reach them.
	android_dialogs::install();
	// TLS before anything fetches: filter lists, AI requests.
	android_tls::ensure_backend();

	// **A store screenshot run gets the demo profile and nothing else**,
	// before anything below reads a setting or the tree: what it shows is
	// published. See `store_view.h`.
	const QString store = android_intents::store_view();
	if (!store.isEmpty()) {
		QString why;
		if (!store_view::prepare_profile(QStringLiteral("assets:/store"), &why)) {
			qCritical("store-view: no demo profile, so no %s view: %s",
			          qPrintable(store), qPrintable(why));
			return 1;
		}
		// The demo site before any WebView exists: the window warms
		// background tabs as it starts, and a tab loaded before this went to
		// the real network, failed, and was photographed as "Webpage not
		// available" -- which tabs depended on timing. Found on the first
		// run on a phone, 2026-10-22.
		android_view::enable_store_demo();
		android_intents::hide_status_bar();
		store_view::install_store_chrome();
	}
#endif
	app.setApplicationName("Hydra");
	// What the About window says, so it can tell one build from another.
	app.setApplicationVersion(HYDRA_DATE[0] ? HYDRA_VERSION " (" HYDRA_DATE ")"
	                                        : HYDRA_VERSION);
	// **The name of the desktop entry, which nothing was saying.**
	// `packaging/se.vibes.hydra.desktop` exists and is installed, and this is the only
	// call that tells a desktop which entry this process belongs to: Qt sends
	// it as the Wayland `app_id` and uses it for the notification and taskbar
	// identity. Left unset it falls back to `applicationName()`, which is
	// "Hydra" and not the entry's id, so the association is by a name that
	// does not exist.
	//
	// **What that costs is not measured here and is deliberately not claimed.**
	// This machine runs X11 -- `XDG_SESSION_TYPE` and `WAYLAND_DISPLAY` are
	// both unset -- so the symptom a wrong `app_id` produces cannot be
	// reproduced on it. What is measured is the gap itself: the entry is
	// `se.vibes.hydra.desktop`, this is the call that names one, and nothing was
	// calling it. `tool/desktop_check.py` keeps the two in step.
	app.setDesktopFileName(QStringLiteral("se.vibes.hydra"));

	// **The argument may be a url rather than a tree.** The desktop entry says
	// `Exec=hydra %U` and claims http, https and text/html, so once this is
	// installed as the default browser every clicked link arrives as argv[1].
	// Read as a tree path it names no file, the window comes up empty, and the
	// link is gone -- which is what a browser that cannot open a link looks
	// like from the outside.
	//
	// Which schemes are a page rather than a tree lives in `argument_url`,
	// beside the other question about what a piece of text means, and is
	// tested there. `hydra ./tree.txt` still means the tree: the classifier
	// reads the scheme as *written*, and a path has none.
	//
	// Classified here, above everything, because the single-instance guard
	// below has to know what this process was asked to do before it can decide
	// what to do about it.
	// **An option nobody recognises is refused, not opened.**
	// `argument_url` already declines anything beginning with `-`, and its own
	// comment gives the reason: a flag quietly treated as a page is worse than
	// one that is rejected, because nothing says the option was not
	// understood. The refusal was complete on the url side and the caller then
	// read the same text as a *tree path* -- so the thing that comment warns
	// about happened one level up, and worse, because opening a tree that is
	// not there creates it. `hydra --hepl` came up on an empty tree and left a
	// file called `--hepl` behind.
	//
	// Here rather than beside `--version` above, because `QApplication` has by
	// now removed the arguments Qt recognises -- measured: both `-platform
	// offscreen` and `--platform offscreen` reach this point already gone, so
	// refusing a leading dash before the constructor would refuse Qt's own
	// switches, and neither spelling nor a hand-kept list of Qt's option names
	// separates them from a typo.
	//
	// **The cost of being here is that this needs a platform plugin**, which
	// the `--version` comment above paid for once: on a machine where no
	// plugin can be initialized, `hydra --hepl` aborts in the constructor with
	// Qt's own message rather than reaching this one. That is a limit and not
	// an oversight -- every invocation fails there, so the option message is
	// only unreachable where the program could not have run anyway -- and it
	// is why `--help` is above the constructor and this is not.
	if (argc > 1) {
		const QString first = QString::fromLocal8Bit(argv[1]);
		if (first.startsWith(QLatin1Char('-'))) {
			std::fprintf(stderr, "hydra: unrecognised option '%s'\n",
			              qUtf8Printable(first));
			std::fprintf(stderr, "Try 'hydra --help'.\n");
			return 2;
		}
	}

	// **Every argument, not only the first.** The desktop entry is
	// `Exec=hydra %U`, which promises a *list* -- a file manager with three
	// pages selected passes all three -- and only `argv[1]` was ever classified
	// or opened, so the rest were discarded without a word.
	//
	// This was recorded as needing a handover protocol that carries more than
	// one address, and measuring it dissolved that: `hand_over` opens a
	// connection, writes one newline-framed message and disconnects, and the
	// receiver reads one message per connection. So several addresses are
	// several calls, which an older copy of this program already understands --
	// there is no protocol to change.
	//
	// The rules, which keep a single argument behaving exactly as it did:
	// anything `argument_url` accepts is a page to open, in the order given;
	// the *first* argument, when it is not a url, is the tree; any later
	// argument that is not a url cannot be a second tree and is refused out
	// loud rather than dropped.
	QStringList raw_args;
	for (int i = 1; i < argc; ++i)
		raw_args << QString::fromLocal8Bit(argv[i]);
	const argument_plan plan = plan_arguments(raw_args);
	QStringList   open_args = plan.opens;
	const QString     tree_arg  = plan.tree;
	for (const QString &bad : plan.not_paths)
		std::fprintf(stderr, "hydra: %s is not an address and only the first "
		                      "argument can name a tree; ignored\n",
		              qUtf8Printable(bad));

#ifndef Q_OS_ANDROID
	// **One Hydra per profile directory**, and this is the first thing after
	// the application name because the application name is what names that
	// directory -- and because everything below it, the web engine profile
	// most of all, is what must not happen twice.
	//
	// It was harmless until it was not. While the profile was off the record
	// each process allocated its own storage and two copies simply did not
	// meet; the named persistent profile put both of them into one directory
	// of leveldb databases and one SQLite `Cookies` file, none of which
	// arbitrates between two writers. It happened twice by accident in the
	// session that added the profile.
	//
	// **Android is deliberately not in this.** There the system runs one
	// process per application and a launcher tap resumes the task it already
	// has, so a second instance is not something that can be started; a lock
	// there would guard against nothing and would be one more thing to leave
	// behind. Links arrive as intents inside the running process rather than
	// as argv, so there is nothing to hand over either.
	if (private_session::active()) {
		// A tree is a file that is written to, which is not what was asked for.
		if (!tree_arg.isEmpty()) {
			std::fprintf(stderr, "hydra: a private window has no tree; %s is not an address\n",
			             qUtf8Printable(tree_arg));
			return 2;
		}
		if (!private_open.isEmpty())
			open_args << private_open;
	}
	single_instance guard(
	  data_dirs::data());
	if (!guard.acquire()) {
		// **A lock that could not be made is not a browser already running.**
		// This printed "hydra is already running" for both, naming a lock file
		// that had never been created -- so an app-data directory that is not
		// writable sent somebody to quit a process that did not exist. There
		// is nothing to hand over either: the socket is keyed on the same
		// directory and nobody is listening.
		if (guard.locked_out()) {
			qCritical("hydra cannot create its lock file (%s), so it cannot "
			           "tell whether another copy is running; refusing to open "
			           "the profile rather than risk two writers in it",
			           qPrintable(guard.lock_path()));
			return 1;
		}
		// A tree path is the one argument that cannot be handed over. The
		// running instance already has a tree open and swapping it underneath
		// somebody is not what `hydra other-tree.txt` means -- so say so and
		// stop, rather than raising a window showing a different file.
		if (!tree_arg.isEmpty()) {
			qCritical("hydra is already running (%s); quit it before opening "
			           "another tree", qPrintable(guard.owner()));
			return 1;
		}
		// Nothing to open means the launcher was used twice, which is a
		// request to see the window that already exists -- and that is one
		// empty message rather than none, because an empty message is how the
		// running copy is told to come to the front.
		//
		// One call per address: each is its own connection and its own
		// newline-framed message, which is what the receiving side reads. A
		// partial failure is reported for what did not arrive rather than
		// collapsed into "it is not answering", because the addresses that did
		// arrive are open in the other window and saying nothing about them
		// would send somebody looking for pages that are already there.
		int handed = 0, refused = 0;
		if (open_args.isEmpty()) {
			if (!guard.hand_over(QString()))
				++refused;
		} else {
			for (const QString &u : open_args) {
				if (guard.hand_over(u))
					++handed;
				else
					++refused;
			}
		}
		if (refused > 0) {
			qCritical("hydra is already running (%s) and did not take %d of %d "
			           "address(es); refusing to open the same profile twice",
			           qPrintable(guard.owner()), refused,
			           int(qMax(qsizetype(1), open_args.size())));
			return 1;
		}
		if (handed > 1)
			qInfo("hydra: handed %d addresses to the copy already running",
			       handed);
		return 0;
	}
#endif

#ifndef Q_OS_ANDROID
	// What a private window that was killed left behind. Here as well as when
	// one starts, so that it does not wait for the next one.
	if (!private_session::active())
		private_session::sweep();
#endif

	// The colour scheme, before anything is shown: applying it after the first
	// window is up means a visible flash of the wrong theme, which is the sort
	// of thing that looks like a bug in the window manager.
	//
	// The watcher outlives this scope and keeps following the desktop, so a
	// system that switches at sunset takes Hydra with it. It only acts while the
	// choice is "system" -- someone who picked Dark meant Dark.
	// The icon theme first, and before any icon is built. Qt6 finds one through
	// a platform-theme plugin, of which it ships Plasma's and GTK's; this
	// desktop is Trinity and loads neither, so QIcon::themeName() is empty and
	// every QIcon::fromTheme comes back null. The toolbar then draws nothing and
	// says nothing about why.
	// Before any widget: a disabled icon is generated by the *current* style,
	// and Qt's own gives away 40% of an icon's contrast on top of desaturating
	// it -- which is most of what the back and forward arrows look like, since
	// they are unavailable more often than not.
	theme::install_icon_style();
	// Before any widget, so every list is polished with it in place.
	// A finger scrolls every list and read-only text as it is shown, presses
	// nothing it was put down on, and opens a drop-down as it lifts (qtkit).
	qtkit_scroll_lists_by_finger(app);

	if (const QString icons = theme::apply_icon_theme(
	        theme::resolve(settings_store::appearance()));
	    !icons.isEmpty())
		qInfo("icon theme: %s", qPrintable(icons));
	else
		qWarning("no icon theme found; toolbar buttons will fall back to text");

	auto *appearance = new theme::watcher(&app);
	appearance->set_choice(settings_store::appearance());
	// And the web engine, before anything creates a profile: this one is a
	// startup flag rather than a live setting, for the reason theme.h explains.
	theme::set_web_engine_scheme(theme::resolve(settings_store::appearance()));

	// Every size is added rather than one image scaled, because the 16px cut is
	// drawn pixel by pixel rather than resampled and would be thrown away by a
	// QIcon that only knew the large one. Qt then picks per use: the tab strip
	// gets the drawn 16, the alt-tab switcher gets 48, the about box gets 256.
	QIcon icon;
	for (int size : { 16, 24, 32, 48, 64, 128, 256 })
		icon.addFile(QString(":/icon/hydra-%1.png").arg(size),
		              QSize(size, size));
	QApplication::setWindowIcon(icon);

	// The only place in the tree that names a concrete web view backend
	// (architecture doc sec 19.2). Swapping in the Android System WebView is
	// meant to be a change to these two lines plus one new backend class.
	// Declaration order matters: each of these outlives the ones below it.
	policy_engine       policy;
	request_filter      filter(&policy);
#ifdef Q_OS_ANDROID
	android_factory factory(&filter);
#else
	qtwebengine_factory factory(&filter, private_session::active());

	// **Notifications may be asked about only if they can be delivered.**
	//
	// Chromium treats a missing presenter as success: the page's notification
	// resolves and goes nowhere. So granting the permission without one puts a
	// prompt in front of somebody for a capability that then does nothing, and
	// the settings page calls it allowed. That is why `policy_engine` defaults
	// this to block while every other real capability moved to `ask`, and this
	// is the line that lifts it once there is somewhere for a notification to
	// go -- a working `org.freedesktop.Notifications` on the session bus,
	// established by asking it rather than by looking up its name.
	//
	// **Before the policy file is read**, which is the whole reason it is here
	// and not later. `main_window`'s constructor loads `policy.ini` immediately
	// below, so anything saved -- including a deliberate block -- overwrites
	// this. It raises a default, it does not overrule a decision, and being a
	// built-in value it is not itself saved.
	qtwebengine_notifications *presenter = qtwebengine_notifications::install(factory.profile());
	if (presenter)
		policy.set_built_in_default(policy::feature::notifications,
		                            policy::setting::ask);
#endif

	main_window w(&factory, &policy, &filter);
#ifndef Q_OS_ANDROID
	// A click goes where the person expects, which a service worker cannot
	// arrange in this engine (#web-push).
	if (presenter) {
		QObject::connect(presenter, &qtwebengine_notifications::clicked, &w,
		                 &main_window::notification_clicked);
		QObject::connect(presenter, &qtwebengine_notifications::arrived, &w,
		                 &main_window::site_notified);
	}
#endif

	// Where the tree lives.
	//
	// **The example is a seed, never the working file.** `sample-tree.txt` in
	// the repository is a committed example: it should change when the example
	// changes and at no other time. The tree an actual person uses is a
	// personal file that changes constantly, by design -- every title a page
	// supplies, every `seen=`, every tab opened or closed.
	//
	// Those are two different files and this used to conflate them. With no
	// argument the search was cwd, then beside the binary, then app data -- so
	// running the browser from a checkout picked up the tracked example *as the
	// working file* and wrote to it. It was reverted from git five times in one
	// day, mostly by people who had not knowingly run anything against it.
	//
	// So: an explicit argument means exactly that file, because somebody asked
	// for it. Otherwise the tree is the personal one in app data, seeded on
	// first run from whichever example can be found. The seed is only ever
	// read.
	//
	// This is also what Android needed, for its own reason -- there is no
	// working directory worth the name there, it is `/` and nothing in it is
	// writable -- and it was solved separately for that platform. One path now,
	// because two answers to one question is how they drift.
	// **A function, because it is now wanted in two places**: when no argument
	// names a tree, and when the argument turned out not to be one.
	// Set when the personal tree was seeded from the example on this start.
	bool seeded = false;
	const auto default_tree = [&seeded] {
		const QString dir =
		  data_dirs::data();
		QDir().mkpath(dir);
		const QString path = QDir(dir).filePath("tree.txt");
		// A private window starts empty: no tabs of the person's, and no
		// example, which is for somebody new.
		if (private_session::active())
			return path;

		// First run gets the example, so the app opens with something in it
		// rather than an empty pane that looks like a failure. Preference
		// order: a checkout being worked in, then the copy the build puts
		// beside the binary, then the one compiled in -- which is
		// the only one an installed or packaged copy has.
		if (!QFileInfo::exists(path)) {
			QStringList seeds;
			seeds << QStringLiteral("sample-tree.txt")
			      << QDir(QCoreApplication::applicationDirPath())
			             .filePath("sample-tree.txt")
			      << QStringLiteral(":/sample-tree.txt");
			for (const QString &from : std::as_const(seeds)) {
				QFile seed(from);
				if (!seed.open(QIODevice::ReadOnly))
					continue;
				// Without the example's "seen" times, which say somebody used
				// these tabs: nobody has, and warming and the Recently Seen
				// sort would both believe them.
				QString text = QString::fromUtf8(seed.readAll());
				static const QRegularExpression seen(QStringLiteral(" \\| seen=[^|\\n]*"));
				text.remove(seen);
				QFile out(path);
				if (out.open(QIODevice::WriteOnly) && out.write(text.toUtf8()) > 0)
					seeded = true;
				break;
			}
		}
		return path;
	};

	QString tree_path;
	if (!tree_arg.isEmpty())
		tree_path = tree_arg;
	if (tree_path.isEmpty())
		tree_path = default_tree();

	// **A refused argument must not cost the session everything it saves.**
	// `load_tree` declines a path whose directory does not exist -- which is
	// what a url handed over as an argument looks like -- and every writer in
	// the window is guarded on the paths it would have set, so without this the
	// browser would come up working and persist nothing at all: no tree, no
	// view state, no tab histories, and no hint beyond one line on stderr.
	// Silently saving nothing is a worse failure than the litter this replaced.
	//
	// Falling back to the personal tree, loudly. It is the file the same
	// command with no argument would have opened, so the browser is the one
	// the person already has rather than an empty imitation of it.
	//
	// **And the fallback's own answer is read.** It was dropped, so a machine
	// where app data cannot be written -- a read-only home, a full disk --
	// reached exactly the state this block exists to prevent, and the only
	// line about it was the *first* attempt's. The same hole covered the
	// commoner shape: with no argument the two paths are the same file, the
	// `!=` guard skips the whole block, and nothing here says anything at all.
	// `load_tree` does say something, on stderr, which a desktop launch has
	// nowhere to show.
	// **A tree named on the command line that is not there is started empty,
	// and said.** A mistyped path and a new tree look the same otherwise --
	// an empty window -- and the person who meant their own tree is the one
	// who needs telling. Found while testing long ago and left alone because
	// the first run must not change; it does not: the personal tree is
	// seeded and never reaches this, only an explicit argument does.
	const bool named_but_absent = !tree_arg.isEmpty() && !QFileInfo::exists(tree_path);
	// **A new person's first start loads no site by itself.** The example's
	// tabs carry made-up "last seen" times, so warming took them for a
	// session somebody had been in and loaded six sites in the background
	// before the person had asked for one (2026-12-11, a fresh profile on a
	// virtual screen). Asked before load_tree, which schedules the warming.
	w.set_warm_tabs(!seeded);
	if (w.load_tree(tree_path)) {
		if (named_but_absent)
			w.note_new_tree(tree_path);
	} else {
		const QString fallback = default_tree();
		bool loaded = false;
		QString tried = tree_path;
		if (fallback != tree_path) {
			qCritical("tree: opening %s instead", qPrintable(fallback));
			w.set_warm_tabs(!seeded);
			loaded = w.load_tree(fallback);
			tried  = fallback;
		}
		if (!loaded)
			w.warn_no_tree(tried);
	}
	// After the tree, so the tab lands in a loaded tree rather than being
	// dropped when the file replaces the model underneath it.
	// In the order they were given, and then back to the first: each
	// `open_url` makes its own tab the live one, so without this three files
	// opened from a file manager would land on the third. Every other browser
	// lands on the first, and so does the person's reading order.
	node *first = nullptr;
	for (const QString &u : open_args) {
		node *made = w.open_argument(QUrl(u));
		if (!first)
			first = made;
	}
	if (first && open_args.size() > 1)
		w.show_node(first);
	if (private_session::active() && !first)
		QMetaObject::invokeMethod(&w, "new_tab", Qt::QueuedConnection);

#ifndef Q_OS_ANDROID
	// What a second instance's argument does when it arrives. Registered after
	// the tree is loaded for the same reason the call above is: a tab handed
	// to an empty model is dropped when the file replaces it.
	//
	// The lambda holds the window by reference and may not outlive it. It
	// cannot: the guard is declared above the window, so the window is
	// destroyed first, and nothing dispatches a connection after `exec()`
	// returns. That is the same declaration-order argument the web engine
	// factory relies on, for the same kind of reason.
	//
	// Nothing here is new window API -- raising and activating are QWidget's
	// own, so a hand-over needs no change to `main_window` at all. Whether the
	// window actually comes forward is the window manager's decision in the
	// end; every desktop has some form of focus-stealing prevention and this
	// asks rather than insists.
	//
	// **`show()` is deliberately not called, and kiosk mode is why.** Entering
	// a kiosk hides this window on purpose -- the stage is its own fullscreen
	// window -- so showing it here would put the browser's chrome back on
	// screen underneath a kiosk that had just been locked down, in answer to
	// somebody clicking a link in another application. A minimized window is
	// still `isVisible()`, so restoring one does not need it either -- checked
	// on this desktop rather than read off the documentation, which describes
	// a minimize as a spontaneous hide event and leaves the question open:
	// shown 1/0, minimized 1/0, hidden 0/1 for isVisible/isHidden. The only
	// thing `show()` would add is the case that must not happen. The url still
	// lands in the tree, because dropping it is what this whole hand-over
	// exists to stop.
	// What a command asks of this copy (#site-app-export).
	guard.on_request([&w](const QString &request) {
		if (request == QLatin1String("save-site-apps")) {
			QString why;
			return w.save_site_store(&why) ? QStringLiteral("saved")
			                                : QStringLiteral("not saved: ") + why;
		}
		// `--read`: any conversation; a "force" word from an older command
		// is taken and means nothing.
		const QStringList part = request.split(QLatin1Char('\t'));
		if (part.value(0) == QLatin1String("read-thread") && part.size() >= 3 && part.size() <= 6)
			return w.read_conversation(part.at(1), part.at(2).toInt(),
			                           part.mid(3).contains(QLatin1String("structure")),
			                           part.mid(3).contains(QLatin1String("again")));
		if (part.value(0) == QLatin1String("read-cancel") && part.size() == 2) {
			w.cancel_reading(part.at(1));
			return QStringLiteral("cancelled");
		}
		if (request == QLatin1String("structure-next"))
			return w.record_structure_next();
		if (part.value(0) == QLatin1String("read-status") && part.size() == 2)
			return w.read_status(part.at(1));
		return QStringLiteral("unknown request");
	});
	guard.on_message([&w](const QString &message) {
		if (w.isVisible() || w.in_tray())
			w.come_back();
		if (!message.isEmpty())
			w.open_argument(QUrl(message));
	});
#endif

	w.show();
#ifdef Q_OS_ANDROID
	if (!store.isEmpty())
		QTimer::singleShot(0, &w, [&w, store] { w.show_store_view(store); });
#endif
	return app.exec();
}
