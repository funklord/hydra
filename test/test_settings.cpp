// Settings persistence and the custom-player command template.
#include "settings_dialog.h"
#include "ai_providers.h"

#include <atomic>
#include <thread>
#include "kiosk_controller.h"
#include "request_filter.h"
#include "scheme_rules.h"
#include "filter_list.h"
#include "cosmetic_filters.h"
#include "policy_engine.h"
#include "download_manager.h"
#include "download_route.h"
#include "fake_download_source.h"
#include "downloads_dialog.h"
#include "zoom_store.h"
#include <QJsonObject>
#include <QJsonDocument>
#include "player_launcher.h"
#include "media_detector.h"
#include "accept_language.h"
#include "user_agent.h"
#include "torrent_download_source.h"
#include "web_view_backend.h"
#include "ollama_provider.h"
#include "claude_provider.h"
#include "ai_provider.h"
#include "scratch_home.h"

#include <QCoreApplication>
#include <QDir>
#include <QTemporaryDir>
#include <QEventLoop>
#include <QFile>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>
#include <cstdio>
#include <csignal>
#include <sys/resource.h>
#include <unistd.h>   // geteuid, for the check root cannot fail

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const QString &w) {
	if (ok) { ++g_pass; std::printf("  ok    %s\n", qPrintable(w)); }
	else    { ++g_fail; std::printf("  FAIL  %s\n", qPrintable(w)); }
}
static void section(const char *n) { std::printf("\n== %s ==\n", n); }
static void spin(int ms) {
	QEventLoop l; QTimer::singleShot(ms, &l, &QEventLoop::quit); l.exec();
}


int main(int argc, char **argv) {
	scratch_home();
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	QCoreApplication app(argc, argv);

	// Never touch the real user config.
	//
	// **Per-process, and checked, because a fixed name in a shared /tmp is not
	// this suite's to reuse.** It was `hydra-settings-test`, removed and
	// recreated at startup -- which works until the directory belongs to
	// somebody else. On a machine where two accounts build this tree, the first
	// run leaves a 0775 directory owned by whoever ran it, `removeRecursively`
	// then fails for the second (a sticky /tmp lets only the owner unlink), the
	// `mkpath` is a no-op because the path already exists, and every `QFile`
	// afterwards fails to open. Nothing read those statuses, so the run reported
	// seven failures about torrent connection caps and a custom player command
	// -- code that is entirely correct -- and said nothing at all about the
	// directory. The diagnosis cost more than the bug.
	//
	// So: a name no other process shares, and a guard that stops rather than
	// letting an unusable scratch tree be reported as a defect in the code.
	// Removed at the end of main, where the process that made it is the one
	// deleting it -- never a sweep over `hydra-settings-test*`, which would take
	// a concurrent run's tree with it.
	const QString tmp = QDir::temp().filePath(
	    QString("hydra-settings-test-%1").arg(QCoreApplication::applicationPid()));
	QDir(tmp).removeRecursively();
	if (!QDir().mkpath(tmp)) {
		std::fprintf(stderr, "cannot create %s -- refusing to run\n",
		              qPrintable(tmp));
		return 2;
	}
	{
		// mkpath succeeding is not the same as being able to write, and the
		// original failure was a write rather than a create.
		QFile probe(tmp + "/.writable");
		if (!probe.open(QIODevice::WriteOnly)) {
			std::fprintf(stderr, "cannot write in %s (%s) -- refusing to run\n",
			              qPrintable(tmp), qPrintable(probe.errorString()));
			return 2;
		}
		probe.close();
		QFile::remove(tmp + "/.writable");
	}
	QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, tmp);

	section("defaults when nothing has been saved");
	{
		download_manager m;
		auto *tor = new torrent_download_source;
		m.add_source(tor);
		player_launcher p;
		settings_store::load_into(&p, &m, tor);
		check(tor->connection_limit_global() == 800,
		      QString("global cap defaults high (%1)").arg(tor->connection_limit_global()));
		check(tor->connection_limit_per_torrent() == 200,
		      QString("per-torrent cap defaults high (%1)")
		          .arg(tor->connection_limit_per_torrent()));
		check(qFuzzyCompare(tor->seed_ratio(), 1.0), "seed ratio defaults to 1.0");
		// **Says which branch it took**, because the implication is vacuous
		// on a machine with no player installed -- the bare container CI runs
		// in, for one -- and nothing in the output distinguished "resolved
		// one" from "there was nothing to resolve".
		if (p.installed().isEmpty())
			std::printf("  --    no player installed here, so there is "
			             "nothing to resolve\n");
		else
			check(!p.selected().isEmpty(),
			      QString("a player is resolved from what is installed (%1 of "
			               "%2)").arg(p.selected()).arg(p.installed().size()));
	}

	section("round trip");
	{
		download_manager m;
		auto *tor = new torrent_download_source;
		m.add_source(tor);
		player_launcher p;

		m.set_directory(tmp + "/dl");
		tor->set_connection_limits(3000, 450);
		tor->set_seed_ratio(2.5);
		tor->set_listen_interfaces("tun0:6881");
		tor->set_sequential(true);
		tor->set_port_mapping(false);
		p.set_custom_command("/bin/echo --play %U");
		p.set_selected(player_launcher::custom_id());
		p.set_terminal_command("xterm -e");
		p.set_custom_in_terminal(true);
		download_route::shared().set_interface_name("hydra-vpn0");
		settings_store::save_from(&p, &m, tor);
		download_route::shared().set_interface_name(QString());
	}
	{
		download_manager m2;
		auto *tor2 = new torrent_download_source;
		m2.add_source(tor2);
		player_launcher p2;
		settings_store::load_into(&p2, &m2, tor2);

		check(m2.directory() == tmp + "/dl", "download directory persists");
		check(tor2->connection_limit_global() == 3000,
		      QString("global cap persists (%1)").arg(tor2->connection_limit_global()));
		check(tor2->connection_limit_per_torrent() == 450, "per-torrent cap persists");
		check(qFuzzyCompare(tor2->seed_ratio(), 2.5), "seed ratio persists");
		check(tor2->listen_interfaces() == "tun0:6881",
		      "listen interfaces persists — the system-VPN binding");
		check(download_route::shared().interface_name() == "hydra-vpn0",
		      "the connection downloads leave by persists");
		download_route::shared().set_interface_name(QString());
		check(tor2->sequential(), "sequential default persists");
		check(!tor2->port_mapping(), "and so does turning port mapping off");
		check(p2.custom_command() == "/bin/echo --play %U", "custom command persists");
		check(p2.terminal_command() == "xterm -e" && p2.custom_in_terminal(),
		      "the terminal, and running Custom... in it, persist");
		check(p2.selected() == QLatin1String(player_launcher::custom_id()),
		      QString("custom player stays selected (%1)").arg(p2.selected()));
	}

	section("a saved player that is no longer installed");
	{
		QSettings s(QSettings::IniFormat, QSettings::UserScope, "hydra", "hydra");
		s.setValue("player/selected", "definitely-not-a-real-player");
		s.setValue("player/custom_command", "");
		s.sync();

		player_launcher p3;
		settings_store::load_into(&p3, nullptr, nullptr);
		check(p3.selected() != "definitely-not-a-real-player",
		      QString("falls back rather than keeping a dead choice (%1)")
		          .arg(p3.selected()));
		// **Only where there is something to fall back to.** `ok` was
		// initialised from `selected().isEmpty()` -- which is precisely the
		// no-player case -- so on a machine with none this passed while its
		// message claimed an installation had been verified. That machine is
		// CI: the workflow installs no media player at all, so this has been
		// green there and checking nothing.
		//
		// The escape hatch belongs in a printed skip, not in the initialiser,
		// which is the same correction made to the icon-directory check in
		// test_theme and to try_import.
		if (p3.selected().isEmpty()) {
			std::printf("  --    (no media player installed, so there is "
			             "nothing to fall back to; not checked)\n");
		} else {
			bool ok = false;
			for (const player_entry &e : p3.players())
				if (e.id == p3.selected() && e.installed)
					ok = true;
			check(ok, "and what it falls back to is actually installed");
		}
	}

	section("the custom command template");
	{
		// A script that records the arguments it was handed.
		const QString script = tmp + "/record.sh";
		const QString out    = tmp + "/args.txt";
		{
			QFile f(script);
			f.open(QIODevice::WriteOnly);
			// No printf format string: '%%' there means a literal per cent and
			// silently ate the arguments on the first attempt.
			f.write(QString("#!/bin/sh\n: > %1\nfor a in \"$@\"; do "
			                 "echo \"$a\" >> %1; done\n").arg(out).toUtf8());
			f.close();
			QFile::setPermissions(script, QFile::ReadOwner | QFile::WriteOwner |
			                                  QFile::ExeOwner);
		}

		player_launcher p;
		p.set_custom_command(script + " --flag %U --after");
		p.set_selected(player_launcher::custom_id());
		bool found = false;
		for (const player_entry &e : p.players())
			if (e.id == QLatin1String(player_launcher::custom_id()) && e.installed)
				found = true;
		check(found, "a custom command resolves to an executable");

		media_item item;
		item.url = QUrl("http://example.com/x.mp4");
		QString err;
		check(p.play(item, &err, QUrl("http://127.0.0.1:9/stream")),
		      QString("it launches (%1)").arg(err));
		spin(900);

		QFile f(out);
		f.open(QIODevice::ReadOnly);
		const QStringList args = QString::fromUtf8(f.readAll())
		                              .split('\n', Qt::SkipEmptyParts);
		check(args == QStringList({"--flag", "http://127.0.0.1:9/stream", "--after"}),
		      QString("%U is substituted in place (%1)").arg(args.join(" | ")));

		// No placeholder: the URL is appended, which is what typing a bare
		// program name means.
		QFile::remove(out);
		p.set_custom_command(script + " --only");
		check(p.play(item, &err, QUrl("http://127.0.0.1:9/second")), "launches again");
		spin(900);
		QFile f2(out);
		f2.open(QIODevice::ReadOnly);
		const QStringList args2 = QString::fromUtf8(f2.readAll())
		                               .split('\n', Qt::SkipEmptyParts);
		check(args2 == QStringList({"--only", "http://127.0.0.1:9/second"}),
		      QString("without %U the URL is appended (%1)").arg(args2.join(" | ")));

		p.set_custom_command("/nonexistent/player");
		bool still = false;
		for (const player_entry &e : p.players())
			if (e.id == QLatin1String(player_launcher::custom_id()) && e.installed)
				still = true;
		check(!still, "a command that resolves to nothing is not 'installed'");
	}

	// **Watch on YouTube played a silent picture**: nearly every quality is
	// picture alone or sound alone, and the player was handed one stream.
	// **mplayer played and could not be paused**: its keys come from the
	// terminal it was started from, and a browser has none. Reported
	// 2026-10-22.
	section("a player controlled from its terminal is started in one");
	{
		check(player_launcher::controlled_from_terminal("mplayer") &&
		          !player_launcher::controlled_from_terminal("mpv"),
		      "mplayer is, mpv is not");
		const QStringList term = { "/usr/bin/xterm", "-e" };
		const QStringList args = { "-cache", "8192", "http://h/v?a=1&b=2" };
		const QStringList want = { "/usr/bin/xterm", "-e", "/usr/bin/mplayer",
		                           "-cache", "8192", "http://h/v?a=1&b=2" };
		check(player_launcher::command_line(term, "/usr/bin/mplayer", args) == want,
		      "the player's words follow the terminal's, each its own argument");
		check(player_launcher::command_line({}, "/usr/bin/mpv", { "v" })
		          == QStringList({ "/usr/bin/mpv", "v" }),
		      "and without a terminal it is the player alone");
		check(player_launcher::resolve_terminal("/bin/sh -c") ==
		          QStringList({ "/bin/sh", "-c" }),
		      "a configured terminal is used as given");
		check(player_launcher::resolve_terminal("no-such-terminal-here -e") ==
		          player_launcher::resolve_terminal(QString()),
		      "and one that is not installed falls back to the automatic choice");
		const QString x = QStandardPaths::findExecutable("x-terminal-emulator");
		if (!x.isEmpty())
			check(player_launcher::resolve_terminal(QString()) == QStringList({ x, "-e" }),
			      "the automatic choice is x-terminal-emulator -e where there is one");

		// The whole path through play(), with a terminal that writes down
		// what it was asked to run.
		const QString argv_file = tmp + "/terminal-argv";
		const QString fake      = tmp + "/fake-terminal";
		{
			QFile f(fake);
			f.open(QIODevice::WriteOnly);
			f.write(QString("#!/bin/sh\nprintf '[%s]\\n' \"$@\" > %1\n").arg(argv_file).toUtf8());
		}
		QFile::setPermissions(fake, QFile::permissions(fake) | QFileDevice::ExeOwner);
		player_launcher p;
		p.set_custom_command("/bin/true --play %U");
		p.set_selected(player_launcher::custom_id());
		p.set_terminal_command(fake + " -e");
		p.set_custom_in_terminal(true);
		media_item m;
		m.url = QUrl("http://127.0.0.1:9/v?a=1&b=2");
		QString error;
		check(p.play(m, &error), QString("it starts (%1)").arg(error));
		QString got;
		for (int i = 0; i < 100 && got.isEmpty(); ++i) {
			QFile r(argv_file);
			if (r.open(QIODevice::ReadOnly))
				got = QString::fromUtf8(r.readAll());
			if (got.isEmpty())
				QThread::msleep(20);
		}
		check(got == "[-e]\n[/bin/true]\n[--play]\n[http://127.0.0.1:9/v?a=1&b=2]\n",
		      QString("the terminal is handed the player and its url (%1)").arg(got));
	}

	section("a picture-only stream is played with its sound beside it");
	{
		const QString v = "http://127.0.0.1:9/v", a = "http://127.0.0.1:9/a";
		check(player_launcher::arguments("mpv", QString(), v, a)
		        == QStringList({"--force-window=yes", "--audio-file=" + a, v}),
		      "mpv takes it as --audio-file");
		check(player_launcher::arguments("vlc", QString(), v, a)
		        == QStringList({"--input-slave=" + a, v}),
		      "VLC as --input-slave");
		check(player_launcher::arguments("mplayer", QString(), v, a)
		        == QStringList({"-cache", "8192", "-audiofile", a, v}),
		      "mplayer as -audiofile");
		check(player_launcher::arguments("ffplay", QString(), v, a)
		        == QStringList({"-autoexit", v}),
		      "ffplay, which cannot, gets the picture alone");
		check(player_launcher::arguments("snurra", QString(), v, a)
		          == QStringList({"--audio-file=" + a, v}) &&
		          player_launcher::takes_audio_beside("snurra") &&
		          !player_launcher::controlled_from_terminal("snurra"),
		      "snurra takes the sound as --audio-file, and has its own window");
		check(player_launcher::arguments("snurra", QString(), v, QString(), "/tmp/c.txt")
		          == QStringList({"--chapters-file=/tmp/c.txt", v}) &&
		          player_launcher::takes_chapters("snurra"),
		      "and a set's tracklist as --chapters-file, with nothing else its "
		      "parser would refuse");
		check(player_launcher::arguments("mpv", QString(), v, QString())
		        == QStringList({"--force-window=yes", v}),
		      "and nothing is added when there is no sound to add");
		const QStringList with_chapters = { "--force-window=yes", "--audio-file=" + a,
		                                    "--chapters-file=/tmp/c.txt", v };
		check(player_launcher::arguments("mpv", QString(), v, a, "/tmp/c.txt")
		        == with_chapters,
		      "a set's tracklist goes to mpv as chapters");
		check(!player_launcher::arguments("vlc", QString(), v, a, "/tmp/c.txt")
		          .join(' ').contains("chapters"),
		      "and to no player that cannot read them");

		player_launcher p;
		media_item pic;
		pic.url       = QUrl(v);
		pic.has_audio = false;
		const bool mpv = !p.installed().isEmpty() &&
		                 player_launcher::takes_audio_beside(p.selected());
		if (mpv)
			check(p.warning_for(pic).contains("no sound"),
			      QString("a picture with nothing to pair says so (%1)")
			          .arg(p.warning_for(pic)));
		pic.audio = QUrl(a);
		if (mpv)
			check(p.warning_for(pic).isEmpty(),
			      "and says nothing once the sound is paired");
		bool ffplay = false;
		for (const player_entry &e : p.players())
			if (e.id == "ffplay" && e.installed)
				ffplay = true;
		p.set_selected("ffplay");
		if (ffplay)
			check(p.warning_for(pic).contains("silent"),
			      QString("a player that cannot pair says it will be silent (%1)")
			          .arg(p.warning_for(pic)));
	}

	section("the AI backend choice");
	{
		check(settings_store::ai_mode() == ai_choice::automatic,
		      "defaults to automatic — local-first, as the design describes");

		for (auto mode : { ai_choice::local_only, ai_choice::external,
			                  ai_choice::automatic }) {
			settings_store::set_ai_mode(mode);
			check(settings_store::ai_mode() == mode, "the mode round-trips");
		}

		// **Routine tasks have their own choice**, local by default whatever
		// the main one says: the holder's, 2026-10-22.
		settings_store::set_ai_mode(ai_choice::external);
		check(settings_store::routine_ai_mode() == ai_choice::local_only,
		      "routine tasks default to local only, whatever the main choice");
		settings_store::set_routine_ai_mode(ai_choice::automatic);
		settings_store::set_routine_ollama_model(" qwen2.5:3b ");
		check(settings_store::routine_ai_mode() == ai_choice::automatic &&
		          settings_store::routine_ollama_model() == "qwen2.5:3b" &&
		          settings_store::ai_mode() == ai_choice::external,
		      "and round-trips with its model, apart from the main choice");
		settings_store::set_routine_ai_mode(ai_choice::local_only);
		settings_store::set_routine_ollama_model(QString());
		settings_store::set_ai_mode(ai_choice::automatic);

		ollama_provider local_ai;
		claude_provider external_ai;
		local_ai.set_endpoint(QUrl("http://192.168.1.9:11434"));
		local_ai.set_model("mistral");
		local_ai.set_probe_timeout(750);
		external_ai.set_model("claude-sonnet-5");
		ai_save_settings(&local_ai, &external_ai);

		ollama_provider local2;
		claude_provider external2;
		ai_load_settings(&local2, &external2);
		check(local2.endpoint() == QUrl("http://192.168.1.9:11434"),
		      QString("the Ollama endpoint persists (%1)")
		          .arg(local2.endpoint().toString()));
		check(local2.model() == "mistral", "the local model name persists");
		check(local2.probe_timeout() == 750,
		      QString("the probe timeout persists (%1)").arg(local2.probe_timeout()));
		check(external2.model() == "claude-sonnet-5", "the Claude model persists");
	}

	section("the API key must never reach the disk");
	{
		// The settings file is plain INI, and claude_provider states the key is
		// held in memory only. This asserts on the file itself rather than on
		// the absence of a setValue call, because that is the property that
		// actually matters and it cannot be broken silently.
		const QString secret = "sk-ant-DO-NOT-PERSIST-ME-0123456789";
		claude_provider ext;
		ext.set_api_key(secret);
		check(ext.has_api_key(), "the key is held in memory");
		ai_save_settings(nullptr, &ext);

		QSettings probe(QSettings::IniFormat, QSettings::UserScope, "hydra", "hydra");
		probe.sync();
		// **A negative needs a subject.** `leaked` can only stay false if the
		// loop runs at all, so an empty key list passes this exactly as loudly
		// as a clean one -- and an empty key list is what a save that silently
		// did nothing leaves behind. So the check would be greenest in the one
		// case that should alarm anybody: the write never happened.
		const QStringList keys = probe.allKeys();
		check(!keys.isEmpty(),
		      QString("the settings store has keys to search (%1)")
		          .arg(keys.size()));
		bool leaked = false;
		for (const QString &k : keys)
			if (probe.value(k).toString().contains(secret))
				leaked = true;
		check(!leaked, "and never written to the settings store");

		// And not anywhere in the file, under any key spelling.
		QFile f(probe.fileName());
		const bool opened = f.open(QIODevice::ReadOnly);
		const QByteArray raw = f.readAll();
		// **The same trap as the loop above, two lines below it, and missed on
		// the pass that fixed that one.** An unopened file reads as empty, and
		// an empty haystack satisfies "does not contain" exactly as readily as
		// a clean one. This is the audit that a secret never reached the disk,
		// so it is the last assertion in the file that should be allowed to
		// pass by default.
		check(opened && !raw.isEmpty(),
		      QString("the settings file is there to search (%1 bytes)")
		          .arg(raw.size()));
		check(!raw.contains(secret.toUtf8()),
		      QString("nor present anywhere in %1").arg(probe.fileName()));

		claude_provider reloaded;
		ai_load_settings(nullptr, &reloaded);
		check(!reloaded.has_api_key() ||
		          !qEnvironmentVariableIsEmpty("ANTHROPIC_API_KEY"),
		      "and a fresh provider does not get it back from storage");
	}

	section("what the player is claimed to handle");
	{
		player_launcher p;

		// A custom command is of unknown capability. Claiming it reads
		// manifests would route a raw HLS playlist to it and fail at playback;
		// claiming it does not means the stream is assembled first, which
		// works whatever the command is.
		p.set_custom_command("/bin/echo");
		p.set_selected(player_launcher::custom_id());
		check(!p.selected_handles_streams(),
		      "a custom player is not assumed to read manifests");

		media_item hls;  hls.kind  = media_kind::hls;
		media_item dash; dash.kind = media_kind::dash;
		media_item file; file.kind = media_kind::direct;

		check(p.warning_for(hls).isEmpty(),
		      QString("HLS warns about nothing — it is assembled first (%1)")
		          .arg(p.warning_for(hls)));
		check(p.warning_for(file).isEmpty(), "a direct file warns about nothing");

		// **DASH warned here until it was assembled too.** The two messages
		// that stood in this place said assembly was not implemented, and it
		// is: an MPD is converted into the same segment list HLS becomes and
		// walked by the same engine. What remains is one gap -- an MPD whose
		// audio is separate is refused rather than assembled into a silent
		// file -- and it cannot be reported from here, because nothing has
		// fetched the manifest at this point and a warning would be a guess
		// about a file nobody has read. The assembler says it when it knows.
		check(p.warning_for(dash).isEmpty(),
		      QString("DASH warns about nothing either, being assembled first "
		               "(%1)").arg(p.warning_for(dash)));

		// A native player takes a manifest directly and needs no warning.
		bool tested_native = false;
		for (const player_entry &e : p.players()) {
			if (!e.installed || !e.native_streams)
				continue;
			p.set_selected(e.id);
			check(p.selected_handles_streams(),
			      QString("%1 is routed the manifest directly").arg(e.label));
			check(p.warning_for(dash).isEmpty(),
			      QString("%1 needs no DASH warning").arg(e.label));
			tested_native = true;
			break;
		}
		if (!tested_native)
			std::printf("  --    (no native-stream player installed to check)\n");

		p.set_selected("no-such-player");
		check(p.warning_for(file).contains("No external player"),
		      "no player at all is reported plainly");
	}

	// What a request is, when the engine will not say. Android's WebView hands
	// the interceptor a url and headers and nothing else, so the kind has to be
	// inferred -- and the inference is shared, because a wrong guess here turns
	// a per-origin script rule into either no rule or the wrong one.
	section("resource kind: inferred from Accept and the url");
	{
		struct row { const char *accept; const char *url; resource_kind want; const char *why; };
		const row rows[] = {
			{"image/avif,image/webp,*/*", "https://s.example/pixel", resource_kind::image,
			 "an image Accept, with no extension in sight"},
			{"*/*", "https://s.example/app.js", resource_kind::script,
			 "a .js path when the header says nothing useful"},
			{"*/*", "https://s.example/app.js?v=91ac3", resource_kind::script,
			 "a cache-busting query does not hide the .js"},
			{"application/javascript", "https://s.example/bundle", resource_kind::script,
			 "an explicit javascript type beats a bare path"},
			{"text/css", "https://s.example/js/theme", resource_kind::other,
			 "a stylesheet living under /js/ is still a stylesheet"},
			{"text/html", "https://s.example/page", resource_kind::other,
			 "a document is neither"},
			{"*/*", "https://api.example/v1/items", resource_kind::other,
			 "a bare */* is NOT taken as script: fetch and XHR send it too"},
			{"", "https://s.example/logo.SVG", resource_kind::image,
			 "an upper-case extension, with no header at all"},
			{"", "https://s.example/a.png/redirect", resource_kind::other,
			 "an extension mid-path is not an extension"},
			{"font/woff2", "https://s.example/icons", resource_kind::font,
			 "a font Accept type, with no extension"},
			{"", "https://s.example/fonts/icons.woff2", resource_kind::font,
			 "a .woff2 path with no header at all"},
			{"", "https://s.example/glyphs.ttf", resource_kind::font,
			 "and a .ttf path"},
		};
		for (const row &r : rows)
			check(kind_from_hints(QString::fromLatin1(r.accept), QUrl(r.url)) == r.want,
			      QString::fromLatin1(r.why));
	}

	// And that the inference actually reaches a decision, since the point of it
	// is to let one filter serve both engines.
	section("which hosts have a rule of their own (the tree's Show filter)");
	{
		policy_engine e;
		check(!e.has_own_rule("news.example"), "nothing has one in an empty engine");
		e.set_setting("*", policy::feature::images, policy::setting::block);
		check(!e.has_own_rule("news.example"), "the catch-all is not a site's own");
		e.set_setting("*.news.example", policy::feature::javascript, policy::setting::block);
		check(e.has_own_rule("www.news.example") && e.has_own_rule("news.example"),
		      "a wildcard rule is the site's own, for the domain and below");
		check(!e.has_own_rule("other.example"), "and not another site's");
		e.set_setting("*.news.example", policy::feature::javascript, policy::setting::unset);
		check(!e.has_own_rule("www.news.example"),
		      "a rule set back to Default says nothing, so it is not one");
		check(!e.has_own_rule(QString()), "and no host has none");
	}

	section("resource kind: drives the same rules on either engine");
	{
		policy_engine e;
		request_filter f(&e);
		e.set_setting("news.example", policy::feature::images, policy::setting::block);

		request_context img;
		img.site_host = "news.example";
		img.request_host = "cdn.example";
		img.url = QUrl("https://cdn.example/hero");
		img.kind = kind_from_hints("image/webp,*/*", img.url);
		check(f.decide(img).block, "a blocked image is blocked when only headers named it");

		request_context data = img;
		data.url = QUrl("https://cdn.example/hero");
		data.kind = kind_from_hints("*/*", data.url);
		check(!f.decide(data).block,
		      "the same url fetched as data is not blocked by the image rule");
	}

	// Which urls an engine renders itself, and which the shell has to place.
	// Both backends ask this, by different routes -- Qt WebEngine registers
	// scheme handlers, Android's WebView asks about every navigation and treats
	// silence as consent -- so a scheme on one list and not the other is a link
	// that works on the desktop and dead-ends on a phone.
	section("scheme routing: what a web engine renders itself");
	{
		const char *pages[] = { "https://example.com/a", "http://example.com",
			                       "file:///tmp/x.html", "about:blank",
			                       "data:text/html,<b>hi", "view-source:https://e.com" };
		for (const char *u : pages)
			check(renders_as_page(QUrl(u)), QString("%1 is a page").arg(u));

		const char *elsewhere[] = { "magnet:?xt=urn:btih:abc", "mailto:a@b.c",
			                           "tel:+123", "intent://x#Intent;end" };
		for (const char *u : elsewhere)
			check(!renders_as_page(QUrl(u)),
			      QString("%1 is the shell's problem, not the engine's").arg(u));

		check(renders_as_page(QUrl("HTTPS://example.com")),
		      "the scheme is matched case-insensitively, as urls allow");
		check(!renders_as_page(QUrl("")), "an empty url is not a page");
	}

	// The narrower half of the same question. Written against the *exclusions*
	// rather than the accepts, because every one of them is a case where the
	// action would have opened a tab showing nothing and the accepts are the
	// easy half.
	section("scheme routing: what has a source worth showing");
	{
		const char *fetched[] = { "https://example.com/a", "http://example.com",
			                         "file:///tmp/x.html" };
		for (const char *u : fetched)
			check(has_viewable_source(QUrl(u)),
			      QString("%1 was fetched, so its markup can differ from its "
			               "rendering").arg(u));

		// Each of these renders_as_page, which is exactly why the two
		// predicates cannot be one.
		const char *assembled[] = { "about:blank", "chrome://settings",
			                           "data:text/html,<b>hi",
			                           "blob:https://e.com/1234",
			                           "view-source:https://e.com" };
		for (const char *u : assembled) {
			check(renders_as_page(QUrl(u)),
			      QString("%1 is still a page").arg(u));
			check(!has_viewable_source(QUrl(u)),
			      QString("but %1 has no fetched source behind it").arg(u));
		}

		check(has_viewable_source(QUrl("HTTPS://example.com")),
		      "matched case-insensitively, like its neighbour");
		check(!has_viewable_source(QUrl("")), "and an empty url has no source");
		check(!has_viewable_source(QUrl("magnet:?xt=urn:btih:abc")),
		      "nor does something that is not a page at all");
	}

	// The ad-host predicate, which the notes have listed as "verified mechanism,
	// untested matching" for a long time because pointing a real ad name at a
	// local server needs root or a Chromium flag Qt mangles. The predicate itself
	// needs neither.
	// The third setting, and the invariants that keep it from being a fourth
	// way of saying "block". `ask` exists so that camera and microphone can be
	// refused *visibly* -- the old `block` default reached the page as a
	// `NotAllowedError` and reached the person as nothing, which is how a
	// deliberately shielded video call looked exactly like a broken one.
	section("ask: the setting that puts the question to a person");
	{
		policy_engine e;
		// **Camera and microphone do not prompt, and that is the instruction.**
		// Per-site control is the shield menu, which somebody opens on purpose;
		// a per-site prompt asks the same question again as an interruption.
		// The consent that belongs in front of a person is the application's,
		// and on Android that is the OS runtime permission the capture path
		// requests -- which the shield refusing first was preventing from ever
		// being seen.
		check(e.global_default(policy::feature::camera) == policy::setting::allow,
		      "the shield does not stand in front of the camera; on Android the "
		      "OS permission does, and the shield menu is where a site is "
		      "blocked");
		check(e.global_default(policy::feature::microphone) == policy::setting::allow,
		      "and the same for the microphone");
		check(e.global_default(policy::feature::geolocation) == policy::setting::ask,
		      "location still asks — it has no application-level gate behind it "
		      "to carry the question instead");
		check(e.global_default(policy::feature::pointer_lock) == policy::setting::ask,
		      "and pointer lock");
		check(e.global_default(policy::feature::clipboard_read) == policy::setting::ask,
		      "and reading the clipboard, which the engine can be let do");
		check(e.global_default(policy::feature::screen_share) == policy::setting::ask,
		      "and screen sharing, which nobody could sensibly answer in advance "
		      "for every site — a shared screen carries whatever else is on it");

		// Not everything moved: a prompt for a capability the browser cannot
		// actually deliver would be asking somebody to grant nothing.
		check(e.global_default(policy::feature::notifications) == policy::setting::block,
		      "notifications are blocked by the engine alone — whether they can "
		      "be delivered is not something this class can see, so it holds the "
		      "floor and main() lifts it where a presenter installs");

		// **The one that would have been silently wrong.** `is_allowed` read
		// `!= block` before `ask` existed, which would have made "consult the
		// person" mean "yes" to every caller that cannot consult anybody.
		// **Set explicitly rather than leaned on a default.** This read the
		// camera's default, which was `ask` when it was written and is `allow`
		// now -- so the check began passing for a reason that had nothing to do
		// with what it is about, and then failed for the same reason. What it
		// tests is what `ask` *means* to a caller that cannot prompt, and that
		// is true of any feature.
		e.set_setting("example.com", policy::feature::camera, policy::setting::ask);
		check(!e.is_allowed(policy::feature::camera, "example.com"),
		      "a feature set to ask is not allowed — the callers that cannot "
		      "prompt must read it as a refusal, not a grant");
		e.set_setting("example.com", policy::feature::camera, policy::setting::allow);
		check(e.is_allowed(policy::feature::camera, "example.com"),
		      "and allow still allows once a site rule says so");
	}

	// Every feature that asks must have words to ask with, and every set of
	// words must belong to a feature that can be set to ask. Two halves of one
	// fact, which is why they live in one table -- this checks the table is
	// actually being read rather than duplicated somewhere.
	section("ask: nothing is asked for that has no sentence");
	{
		policy_engine e;
		int askable = 0;
		bool all_defaults_answerable = true, words_match_askable = true;
		for (int i = 0; i < policy::feature_count(); ++i) {
			const auto f = static_cast<policy::feature>(i);
			if (policy::can_ask(f))
				++askable;
			if (policy::can_ask(f) != (policy::ask_phrase(f) != nullptr))
				words_match_askable = false;
			// A default of `ask` on a feature nothing can prompt for is a
			// capability permanently and invisibly denied, since `is_allowed`
			// grants on `allow` alone.
			if (e.global_default(f) == policy::setting::ask && !policy::can_ask(f))
				all_defaults_answerable = false;
		}
		check(words_match_askable,
		      "can_ask and ask_phrase agree for every feature — one table, not two");
		check(all_defaults_answerable,
		      "no feature defaults to ask without a prompt that can answer it");
		check(askable == 7,
		      "seven features can be asked about; the rest are decided in advance");
		check(!policy::can_ask(policy::feature::desktop_site),
		      "requesting a desktop site is not one of them — it is answered in "
		      "advance for a site, not asked about when a page loads");
		check(QString::fromLatin1(policy::ask_phrase(policy::feature::camera)) ==
		        "use your camera",
		      "and the prompt says what happens, not which switch it is");
		check(policy::ask_phrase(policy::feature::javascript) == nullptr,
		      "a setting nobody is interrupted for has no sentence");
	}

	// The nineteenth feature. Two bits each into a quint64 leaves room for 32,
	// so the packing needed nothing -- but a feature added to the enum and
	// forgotten in the words table is a control with a blank label, and one
	// forgotten in `settings_to_line` is a rule that cannot be written down.
	// **The population, not a member of it.** The section below checks that
	// one feature has a name, a label and a round trip, and the comment above
	// it says why: "a feature added to the enum and forgotten in the words
	// table is a control with a blank label, and one forgotten in
	// `settings_to_line` is a rule that cannot be written down." That is the
	// right hazard and it was asserted for exactly one of the twenty-odd
	// features -- the one being added at the time. A test named after a
	// member cannot fail for a member added later.
	// **A damaged file whose marker still reads.** The INI loaders refuse a
	// file that is not theirs by comparing a `hydra/kind` marker, and they
	// each carried a `status()` check beside it that had never fired --
	// `QSettings::status()` is lazy, and measured on this Qt only `allKeys()`
	// forces the parse: it answers NoError before any access and after
	// `value()` for a line of prose, for prose carrying an `=`, and for a JSON
	// document, and reports FormatError for all three only after `allKeys()`.
	// The comment that stood in three files said `value()` forced it.
	//
	// The marker looks like it covers the gap and does not. A file damaged in
	// the middle keeps its `[hydra]` header, so the marker reads, the status
	// is ignored, and QSettings hands back **the rules it could parse** --
	// measured: two site rules with a broken line between them come back as
	// two rules and FormatError. The loader then cleared what it held,
	// repopulated from the partial parse, and the next save wrote the
	// truncated set back over the file. A rule on a line the parser choked on
	// is gone, silently, which is the failure the marker was thought to
	// prevent.
	// **Present behaviour, pinned deliberately, and it is not what the code
	// beside it says should happen.** `main.cpp` raises the notifications
	// default to `ask` when a notification presenter installs, and its comment
	// states the contract: "anything saved -- including a deliberate block --
	// overwrites this. It raises a default, it does not overrule a decision."
	//
	// So `policy_engine::save` writes only a default that differs from the
	// built-in value. It used to write every one, and a run with no presenter
	// saved `notifications=block`, a floor chosen by nobody, which then came
	// back over the raise on every later run.
	section("two spellings of one host were two hosts to the matcher");
	{
		// **The dangerous direction is a rule that silently matches nothing.**
		// The matcher compared with `==` and `endsWith`, both case-sensitive,
		// while a hostname is not -- RFC 4343 -- so a pattern or a host
		// carrying a capital stored cleanly, listed in the settings dialog,
		// and governed nothing. For a feature that defaults to allow, a block
		// that does not block is the worse of the two ways to be wrong.
		//
		// **How a "did not match" is told apart from a default**, which is
		// what the first version of this section got wrong: it asked
		// `is_allowed` about `ads`, which defaults to block, so every check
		// passed before the fix because "blocked here" was true whether or
		// not a rule had matched. `effective_setting` cannot separate them
		// either -- it falls through to the global default by design, and the
		// matcher itself is private.
		//
		// So every case below carries a `*` rule as a sentinel. A pattern
		// that matched answers with its own setting at a specificity above
		// zero; one that did not leaves the `*` rule answering, and the
		// default is never reached. `referer` is the feature throughout
		// because it defaults to allow, so each answer differs from it.
		using policy::feature;
		using policy::setting;
		auto matched = [](const QString &pattern, const QString &host) {
			policy_engine pe;
			pe.set_setting("*", feature::referer, setting::allow);
			pe.set_setting(pattern, feature::referer, setting::block);
			return pe.effective_setting(feature::referer, host) == setting::block;
		};

		check(matched("Example.COM", "example.com"),
		      "a pattern written with capitals matches the lowercase host");
		check(matched("example.com", "EXAMPLE.com"),
		      "and a host arriving with capitals matches the lowercase pattern");
		check(matched("*.Example.com", "WWW.example.COM"),
		      "the wildcard folds on both sides too");

		// Measured, not assumed: QUrl keeps a trailing dot, so the absolute
		// form of a name was a different host here. Printed as well as
		// asserted, because the assertions after it are only interesting if
		// QUrl really hands a caller that spelling.
		std::printf("  ..    QUrl(\"https://example.com./x\").host() is \"%s\"\n",
		             qPrintable(QUrl("https://example.com./x").host()));
		check(QUrl("https://example.com./x").host() == "example.com.",
		      "QUrl hands on the trailing dot of an absolute name");
		check(matched("example.com", "example.com."),
		      "and the matcher reads it as the same host");
		check(matched("*.example.com", "www.example.com."),
		      "including under a wildcard");

		// **Folding is not loosening.** The dot before the domain is what
		// stops a lookalike, and that was never about case: these must still
		// not match, or the fix would have traded a silent miss for a silent
		// grant, which is the direction that matters.
		check(!matched("*.example.com", "evilexample.com"),
		      "a lookalike without the dot is still not the domain");
		check(!matched("*.example.com", "example.com.evil.test"),
		      "and neither is a name that merely contains it");
		check(!matched("example.com", "www.example.com"),
		      "an exact pattern is still exact");

		// `find_rule` folds as well, and its failure was worse than a miss:
		// `set_setting` uses it to decide whether to update a rule or add
		// one, so two spellings became two rules both matching the host --
		// and the second governed nothing, because equal specificity keeps
		// the first of the two.
		policy_engine pe;
		pe.set_setting("Example.COM", feature::referer, setting::block);
		pe.set_setting("example.com", feature::referer, setting::allow);
		check(pe.setting_for("Example.COM", feature::referer) == setting::allow,
		      "a second spelling updates the rule rather than adding a twin");
		// Asked about the capitalised spelling on purpose. With a twin in the
		// list the uppercase rule matches that host exactly and answers
		// `block`, while the update that was meant to replace it does not
		// match at all -- so this is the spelling that tells one rule from
		// two. Asked about the lowercase host instead, both arrangements
		// answer `allow` and the check proves nothing.
		check(pe.effective_setting(feature::referer, "Example.COM") ==
		          setting::allow,
		      "and the update governs either spelling, which a twin would not");
	}

	section("the registrable domain, which is last-two-labels and says so");
	{
		// `etld_plus_one` is what the site panel's "This domain" scope is
		// built from -- the pattern it writes is `"*." +` this -- and it had
		// no test. Its header is honest about what it is: *best-effort
		// registrable domain (last two labels; no public-suffix list)*. So
		// these are measurements of a documented approximation, not claims
		// that it is right, and the last two are where the approximation
		// costs something.
		auto reg = [](const char *h) {
			return policy_engine::etld_plus_one(QString::fromLatin1(h));
		};
		check(reg("www.example.com") == "example.com",
		      "a subdomain reduces to the domain");
		check(reg("example.com") == "example.com",
		      "a two-label host is already one");
		check(reg("a.b.c.example.com") == "example.com",
		      "and depth does not matter");
		check(reg("localhost") == "localhost",
		      "a single label is left alone rather than emptied");

		// **A multi-label public suffix is where last-two-labels is wrong**,
		// and the cost is a rule broader than the one asked for: "This
		// domain" for a `.co.uk` site writes `*.co.uk`, which governs every
		// `.co.uk` host. Pinned as today's behaviour rather than endorsed --
		// a public-suffix list is what fixes it and that is a dependency
		// somebody has to decide to take on.
		//
		// The panel does show the pattern in the menu item it is choosing
		// ("This domain (*.co.uk)"), so the over-reach is visible at the
		// moment of choosing rather than hidden.
		check(reg("www.bbc.co.uk") == "co.uk",
		      "a multi-label suffix reduces to the suffix, which is too broad");

		// An address has no registrable domain, and last-two-labels answers
		// anyway. `*.1.10` matches nothing real, so the scope that would
		// write it is disabled for an address rather than offered -- see the
		// site panel.
		check(reg("192.168.1.10") == "1.10",
		      "and an address answers with two of its octets, which is why "
		      "the wildcard scope refuses an address");
	}

	section("which rule wins, which is the other half of the matcher");
	{
		// The matcher hands back a specificity and `effective_setting` keeps
		// the highest, so the ordering IS the policy: it decides what a site
		// may do when two rules could both answer. Nothing exercised it --
		// one wildcard appears in the cosmetic section incidentally and that
		// is all.
		//
		// `referer` again, and each pair is arranged so that both answers
		// differ from the default: every `block` is an answer only a rule can
		// have given, and every `allow` here is one a more specific rule had
		// to win to produce.
		using policy::feature;
		using policy::setting;
		policy_engine pe;
		pe.set_setting("*", feature::referer, setting::block);
		pe.set_setting("news.example", feature::referer, setting::allow);
		check(pe.effective_setting(feature::referer, "news.example") ==
		          setting::allow,
		      "an exact host beats the everything wildcard");
		check(pe.effective_setting(feature::referer, "other.example") ==
		          setting::block,
		      "which leaves it governing everywhere else, default or not");

		policy_engine pe2;
		pe2.set_setting("*.example.com", feature::referer, setting::block);
		pe2.set_setting("www.example.com", feature::referer, setting::allow);
		check(pe2.effective_setting(feature::referer, "shop.example.com") ==
		          setting::block,
		      "a wildcard governs a sibling, which the default would not");
		check(pe2.effective_setting(feature::referer, "www.example.com") ==
		          setting::allow,
		      "and an exact rule takes its own host back off it");

		policy_engine pe3;
		pe3.set_setting("*.example.com", feature::referer, setting::block);
		pe3.set_setting("*.ads.example.com", feature::referer, setting::allow);
		check(pe3.effective_setting(feature::referer, "a.ads.example.com") ==
		          setting::allow,
		      "a longer wildcard beats a shorter one covering the same host");
		check(pe3.effective_setting(feature::referer, "a.cdn.example.com") ==
		          setting::block,
		      "and the shorter one keeps what the longer does not reach");
	}

	section("every feature's per-site setting survives the policy file");
	{
		// **The file is the user's security configuration, and nothing
		// asserted that all of it comes back.** The sections above check the
		// shipped file's coverage and one interaction between a floor and a
		// presenter; neither walks the features. A feature whose name does
		// not round-trip is a rule somebody set that is silently not there at
		// the next launch -- and the direction that costs is a `block` coming
		// back as the default.
		//
		// Both pattern shapes, because a wildcard contains a `*` and the file
		// is an INI, where a `*` in a key is the one character that needs
		// escaping. An exact host would never show that.
		//
		// **What this adds over what was already here, measured by
		// sabotage.** Dropping a feature from `settings_to_line` fails this
		// section *and* the existing "every feature survives the line a
		// policy file is written as", which covers the encoding on its own.
		// Dropping one from the written defaults fails only this section. So
		// the line was pinned and the *file* was not: the group structure,
		// QSettings' handling of a `*` in a key, and the defaults half, which
		// no check reached at all.
		QTemporaryDir scratch;
		check(scratch.isValid(), "there is a scratch directory");
		const QString path = scratch.path() + "/policy.ini";
		const QString exact = "news.example";
		const QString wild  = "*.ads.example";

		{
			policy_engine e;
			for (int i = 0; i < policy::feature_count(); ++i) {
				const auto f = policy::feature(i);
				e.set_setting(exact, f, policy::setting::block);
				e.set_setting(wild,  f, policy::setting::allow);
			}
			check(e.save(path), "a policy with every feature set twice saves");
		}

		policy_engine back;
		check(back.load(path), "and loads again");

		QStringList lost_exact, lost_wild;
		for (int i = 0; i < policy::feature_count(); ++i) {
			const auto f = policy::feature(i);
			const QString name =
			  QString::fromLatin1(policy::feature_name(f));
			if (back.setting_for(exact, f) != policy::setting::block)
				lost_exact << name;
			if (back.setting_for(wild, f) != policy::setting::allow)
				lost_wild << name;
		}
		check(lost_exact.isEmpty(),
		      QString("every one of the %1 features comes back blocked for an "
		               "exact host (%2)")
		          .arg(policy::feature_count())
		          .arg(lost_exact.isEmpty() ? QStringLiteral("none lost")
		                                     : lost_exact.join(", ")));
		check(lost_wild.isEmpty(),
		      QString("and allowed for a wildcard, whose `*` has to survive "
		               "being an INI key (%1)")
		          .arg(lost_wild.isEmpty() ? QStringLiteral("none lost")
		                                    : lost_wild.join(", ")));

		// The pattern itself, not only its settings: a wildcard that came
		// back as the literal `%2A.ads.example` would answer `setting_for`
		// correctly for that spelling and govern nothing.
		// Written the plain way round: the wildcard was saved as `allow`, so
		// a host under it must come back allowed, where a lost rule would
		// leave `ads` at its default of block.
		check(back.is_allowed(policy::feature::ads, "a.ads.example"),
		      "and the wildcard still governs a host under it");

		// Global defaults, which are the other half of the file.
		{
			policy_engine e;
			for (int i = 0; i < policy::feature_count(); ++i)
				e.set_global_default(policy::feature(i),
				                      policy::setting::block);
			check(e.save(path), "a policy with every default blocked saves");
			policy_engine g;
			check(g.load(path), "and loads");
			QStringList lost;
			for (int i = 0; i < policy::feature_count(); ++i)
				if (g.global_default(policy::feature(i)) !=
				     policy::setting::block)
					lost << QString::fromLatin1(
					  policy::feature_name(policy::feature(i)));
			check(lost.isEmpty(),
			      QString("and every global default comes back blocked (%1)")
			          .arg(lost.isEmpty() ? QStringLiteral("none lost")
			                               : lost.join(", ")));
		}
	}

	section("the policy file this project ships");
	{
		// **Shipped defaults that nothing read.** `policy.ini` is the file a
		// profile starts from, and the loader skips anything it does not
		// recognise **in silence**: a key whose name is not a feature and a
		// value that is not a word both fall through
		// `feature_from_name`/`setting_from_word` and leave the compiled
		// default standing. A typo in it is therefore not a broken file, it
		// is a setting that quietly is not the one written down.
		//
		// Read from the tree rather than rebuilt here, because a copy of the
		// fixture tests the copy.
		QString ini;
		for (const char *guess : { "policy.ini", "../policy.ini",
		                            "../../policy.ini" }) {
			QFile f(QString::fromLatin1(guess));
			if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
				ini = QString::fromUtf8(f.readAll());
				break;
			}
		}
		check(!ini.isEmpty(), "the shipped policy file was found and read");

		QStringList keys;
		QStringList unknown_key, unknown_value;
		bool in_defaults = false;
		for (const QString &raw : ini.split('\n')) {
			const QString line = raw.trimmed();
			if (line.startsWith('[')) {
				in_defaults = line == QLatin1String("[defaults]");
				continue;
			}
			if (!in_defaults || line.isEmpty() || line.startsWith('#') ||
			     !line.contains('='))
				continue;
			const QString key = line.section('=', 0, 0).trimmed();
			const QString val = line.section('=', 1).trimmed();
			keys << key;
			if (policy::feature_from_name(key) == policy::feature::count)
				unknown_key << key;
			if (policy::setting_from_word(val) == policy::setting::unset)
				unknown_value << key + "=" + val;
		}

		// A floor, because the list is parsed: a changed group name or a
		// changed separator leaves it empty and every check below passes
		// having looked at nothing.
		check(keys.size() >= 10,
		      QString("[defaults] carries %1 setting(s)").arg(keys.size()));
		check(unknown_key.isEmpty(),
		      QString("every key names a feature this build has (%1)")
		        .arg(unknown_key.isEmpty() ? QStringLiteral("none unknown")
		                                    : unknown_key.join(", ")));
		check(unknown_value.isEmpty(),
		      QString("and every value is a word the loader understands (%1)")
		        .arg(unknown_value.isEmpty() ? QStringLiteral("none unknown")
		                                      : unknown_value.join(", ")));

		// **The partition, not the cell.** The file is deliberately partial:
		// it pins some features and leaves the rest to the compiled default,
		// which is what lets a default move for somebody who has never saved
		// a policy. Asserting that it covers everything would be choosing
		// that policy rather than testing it -- see *The saved policy
		// overrules a capability* in project.md, which is the copyright
		// holder's open question.
		//
		// What is asserted is that the division is known. Every feature is
		// either in the file or in this list, so a twenty-first feature makes
		// somebody decide which side it belongs on rather than falling
		// through unnoticed.
		const QStringList deliberately_absent = {
			"autoDetectMedia", "clipboardRead", "desktopSite",
			"pointerLock", "screenShare",
			// **Sponsor skipping, and the reason is what the setting does.**
			// Turning it on makes a request to a community database about
			// each video, so it has to be turned on by the person whose
			// machine makes that request -- not arrive in a shipped file, and
			// not arrive by importing somebody else's. The compiled default
			// already says block; a line here would add nothing except
			// pinning it against a future change to that default, which is
			// the open question this list's own comment points at.
			"skipSponsorSegments",
			// Left to the compiled default like the ones above, which already
			// blocks, and which a profile saved before the feature never pinned.
			"webrtcLocal",
			// The same, for the same reason: blocked (the noise in) by the
			// compiled default, which a later default then still reaches.
			"fingerprinting",
		};
		QStringList unaccounted;
		for (int i = 0; i < policy::feature_count(); ++i) {
			const QString name =
			  QString::fromLatin1(policy::feature_name(policy::feature(i)));
			if (!keys.contains(name) && !deliberately_absent.contains(name))
				unaccounted << name;
		}
		check(unaccounted.isEmpty(),
		      QString("every feature is either shipped or listed as not (%1)")
		        .arg(unaccounted.isEmpty() ? QStringLiteral("none unaccounted")
		                                    : unaccounted.join(", ")));
		// And the other direction, so the list cannot rot into naming
		// features that no longer exist or that the file has since gained.
		QStringList stale;
		for (const QString &name : deliberately_absent)
			if (keys.contains(name) ||
			     policy::feature_from_name(name) == policy::feature::count)
				stale << name;
		check(stale.isEmpty(),
		      QString("and the not-shipped list names only real, absent "
		               "features (%1)")
		        .arg(stale.isEmpty() ? QStringLiteral("none stale")
		                              : stale.join(", ")));
	}

	section("a saved default overrules the capability that raised it");
	{
		const QString dir = QDir::tempPath() + "/hydra-policy-pinned";
		QDir(dir).removeRecursively();
		QDir().mkpath(dir);
		const QString path = dir + "/policy.ini";

		// Run one: no presenter, so nothing raises the floor. The person
		// changes something else entirely, and the file is written.
		{
			policy_engine e;
			check(e.global_default(policy::feature::notifications) ==
			        policy::setting::block,
			      "with no presenter the built-in floor is block");
			e.set_setting("example.com", policy::feature::javascript,
			               policy::setting::block);
			check(e.save(path), "and a save writes what was chosen");
			QSettings written(path, QSettings::IniFormat);
			written.beginGroup("defaults");
			check(written.allKeys().isEmpty(),
			      QString("no default nobody changed is in the file (%1)")
			        .arg(written.allKeys().join(' ')));
		}

		// Run two: the presenter installs, `main()` raises the default before
		// the window loads the file, and then the window loads the file.
		{
			policy_engine e;
			e.set_built_in_default(policy::feature::notifications,
			                       policy::setting::ask);
			check(e.global_default(policy::feature::notifications) ==
			        policy::setting::ask,
			      "a presenter raises it to ask, as main() does");
			check(e.load(path), "the saved policy loads");
			check(e.global_default(policy::feature::notifications) ==
			        policy::setting::ask,
			      "and leaves the raise alone: nobody chose the floor");
			check(e.setting_for("example.com", policy::feature::javascript) ==
			        policy::setting::block,
			      "while the site rule comes back");

			// The raise is the machine's, so it is not saved either.
			check(e.save(path), "saved again");
			QSettings written(path, QSettings::IniFormat);
			check(!written.contains("defaults/notifications"),
			      "a capability found at startup is not written down");
		}

		// A decision is the opposite case, in both directions.
		{
			policy_engine e;
			e.set_built_in_default(policy::feature::notifications,
			                       policy::setting::ask);
			e.set_global_default(policy::feature::notifications, policy::setting::block);
			e.set_global_default(policy::feature::images, policy::setting::block);
			check(e.save(path), "a person's choices are saved");
		}
		{
			policy_engine e;
			e.set_built_in_default(policy::feature::notifications,
			                       policy::setting::ask);
			check(e.load(path), "and read back");
			check(e.global_default(policy::feature::notifications) ==
			        policy::setting::block,
			      "a deliberate block stays over the raise, as main() promises");
			check(e.global_default(policy::feature::images) == policy::setting::block,
			      "and so does any other choice");
			check(e.built_in_default(policy::feature::images) == policy::setting::allow,
			      "with the built-in value still known");

			// **A choice that equals the default is still a choice.** Comparing
			// against the default, as this store first did, loses exactly this.
			e.set_global_default(policy::feature::images, policy::setting::allow);
			e.set_global_default(policy::feature::autoplay, policy::setting::unset);
			check(e.chosen_default(policy::feature::images) == policy::setting::allow,
			      "allow chosen while allow is the default is held as a choice");
			check(e.save(path), "and saved");
		}
		{
			QSettings written(path, QSettings::IniFormat);
			check(written.value("defaults/images").toString() == "allow",
			      "the file says so");
			check(!written.contains("defaults/autoplay"), "and names nothing that follows");
		}

		// The two things a default moving must do, read off one file.
		{
			policy_engine e;
			e.set_built_in_default(policy::feature::images, policy::setting::block);
			e.set_built_in_default(policy::feature::autoplay, policy::setting::allow);
			check(e.load(path), "a later build with other defaults reads it");
			check(e.global_default(policy::feature::images) == policy::setting::allow,
			      "and the pin holds, though the default moved away from it");
			check(e.global_default(policy::feature::autoplay) == policy::setting::allow,
			      "and what followed takes the new default");

			e.set_global_default(policy::feature::images, policy::setting::unset);
			check(e.global_default(policy::feature::images) == policy::setting::block,
			      "choosing Default takes the pin away");
			check(e.save(path), "saved");
			QSettings written(path, QSettings::IniFormat);
			check(!written.contains("defaults/images"), "and it leaves the file");
		}

		// **A later build's default reaches a file written by an earlier one**,
		// which is the point of it. The old file below names one choice; the
		// feature it does not name takes whatever this build says.
		{
			QFile old(path);
			old.open(QIODevice::WriteOnly | QIODevice::Truncate);
			old.write("[hydra]\nkind=policy\nformat=1\n\n"
			          "[defaults]\ngeolocation=block\n\n[sites]\n");
			old.close();
			policy_engine e;
			e.set_global_default(policy::feature::images, policy::setting::block);
			check(e.load(path), "a short file loads");
			check(e.global_default(policy::feature::geolocation) == policy::setting::block,
			      "what it names is kept");
			check(e.global_default(policy::feature::images) == policy::setting::allow,
			      "and what it does not name is the built-in value");
		}

		QDir(dir).removeRecursively();
	}

	// The rule for this file, stated by what it writes. A round trip would pass
	// with the store doing nothing, so each case reads the file itself.
	section("hydra.ini holds what somebody changed, and nothing else");
	{
		QTemporaryDir dir;
		QSettings s(dir.filePath("hydra.ini"), QSettings::IniFormat);
		const auto store = [&s](const QVariant &value, const QVariant &fallback) {
			settings_store::store_choice(s, "group/key", value, fallback);
		};
		store(800, 800);
		check(!s.contains("group/key"), "an untouched value writes nothing");
		store(900, 800);
		check(s.value("group/key").toInt() == 900, "a change is written");
		store(900, 950);
		check(s.value("group/key").toInt() == 900, "and holds when the default moves");
		store(950, 950);
		check(!s.contains("group/key"), "put back to the default, it follows again");
		s.setValue("group/key", "800");
		store(800, 800);
		check(s.contains("group/key"), "and a key already there is not touched by an "
		                               "unchanged value, whatever it equals");
		store(false, true);
		check(s.value("group/key").toString() == "false", "a bool is compared as the file holds it");
	}

	section("a policy file damaged in the middle is not read as a short one");
	{
		const QString dir = QDir::tempPath() + "/hydra-policy-damaged";
		QDir(dir).removeRecursively();
		QDir().mkpath(dir);

		const QString bad = dir + "/policy.ini";
		{
			QFile f(bad);
			f.open(QIODevice::WriteOnly | QIODevice::Truncate);
			f.write("[hydra]\nkind=policy\n\n"
			         "[sites]\nexample.com=javascript:block\n"
			         "this line is broken\n"
			         "other.example=cookies:block\n");
		}

		policy_engine e;
		e.set_setting("keep.example", policy::feature::javascript,
		               policy::setting::block);
		check(!e.load(bad), "a partly damaged policy file is refused");
		check(e.setting_for("keep.example", policy::feature::javascript) ==
		        policy::setting::block,
		      "and what was already in memory is left alone");

		// **The control, and it is what makes the refusal mean anything.**
		// The same file without the broken line must load and bring both
		// rules with it -- otherwise the check above passes on a loader that
		// refuses everything.
		const QString good = dir + "/good.ini";
		{
			QFile f(good);
			f.open(QIODevice::WriteOnly | QIODevice::Truncate);
			f.write("[hydra]\nkind=policy\n\n"
			         "[sites]\nexample.com=javascript:block\n"
			         "other.example=cookies:block\n");
		}
		policy_engine ok;
		check(ok.load(good), "the same file without the damage loads");
		check(ok.setting_for("example.com", policy::feature::javascript) ==
		        policy::setting::block &&
		      ok.setting_for("other.example", policy::feature::cookies) ==
		        policy::setting::block,
		      "with both rules, which is what the damaged one would have "
		      "silently halved");

		// **A file from a newer build, which used to be read and then
		// truncated.** `hydra/format` was written by `save()` and read by
		// nobody, and `save()` calls `clear()` -- so a policy file carrying
		// rules for a feature this build does not have was read for the parts
		// it understood and rewritten without the rest, on the first change
		// made anywhere. `settings_bundle` has refused a newer format all
		// along; these two stores did not.
		const QString newer = dir + "/newer.ini";
		{
			QFile f(newer);
			f.open(QIODevice::WriteOnly | QIODevice::Truncate);
			f.write("[hydra]\nformat=99\nkind=policy\n\n"
			         "[sites]\nexample.com=javascript:block\n");
		}
		policy_engine future;
		check(!future.load(newer),
		      "a policy file from a newer build is refused rather than read in "
		      "part");

		// Two controls. The same file at this build's format loads, so the
		// refusal is about the number and not about the file; and a file with
		// no format at all still loads, because the file is meant to be
		// readable and repairable by hand and `hydra/kind` is what says it is
		// ours.
		const QString same = dir + "/same.ini";
		{
			QFile f(same);
			f.open(QIODevice::WriteOnly | QIODevice::Truncate);
			f.write("[hydra]\nformat=1\nkind=policy\n\n"
			         "[sites]\nexample.com=javascript:block\n");
		}
		policy_engine present;
		check(present.load(same) &&
		          present.setting_for("example.com", policy::feature::javascript) ==
		            policy::setting::block,
		      "the same file at this build's format loads, with its rule");
		const QString unmarked = dir + "/unmarked.ini";
		{
			QFile f(unmarked);
			f.open(QIODevice::WriteOnly | QIODevice::Truncate);
			f.write("[hydra]\nkind=policy\n\n"
			         "[sites]\nexample.com=javascript:block\n");
		}
		policy_engine handwritten;
		check(handwritten.load(unmarked),
		      "and one with no format line at all is still read, since a person "
		      "editing it should not have to know about the marker");

		QDir(dir).removeRecursively();
	}

	section("every feature carries the words the rest of the program needs");
	{
		int blank_name = 0, blank_label = 0, blank_help = 0, no_round_trip = 0;
		QSet<QString> names;
		int duplicate_names = 0;
		for (int i = 0; i < policy::feature_count(); ++i) {
			const auto f = static_cast<policy::feature>(i);
			const QString name = QString::fromLatin1(policy::feature_name(f));
			if (name.isEmpty())
				++blank_name;
			if (QString::fromLatin1(policy::feature_label(f)).isEmpty())
				++blank_label;
			if (QString::fromLatin1(policy::feature_help(f)).isEmpty())
				++blank_help;
			// The machine name is what a policy file stores, so a name that
			// does not come back is a rule that cannot be read after it is
			// written -- and a *duplicate* name is worse: the earlier feature
			// swallows the later one's rules with nothing to see.
			if (policy::feature_from_name(name) != f)
				++no_round_trip;
			if (names.contains(name))
				++duplicate_names;
			names.insert(name);
		}
		check(blank_name == 0,
		      QString("every feature has a machine name (%1 blank)").arg(blank_name));
		check(blank_label == 0,
		      QString("and a label for the settings page (%1 blank)").arg(blank_label));
		check(blank_help == 0,
		      QString("and a line saying what it governs (%1 blank)").arg(blank_help));
		check(duplicate_names == 0,
		      QString("no two share a machine name (%1 clash)").arg(duplicate_names));
		check(no_round_trip == 0,
		      QString("and each name reads back as its own feature (%1 do not)")
		          .arg(no_round_trip));

		// And through the encoding a policy file actually uses, which is the
		// half `settings_to_line` is named in. Every feature set to `block` at
		// once, written, read back, and compared -- a feature missing from the
		// writer or the reader loses its bit and shows up here rather than as
		// a rule that silently stops applying.
		quint64 bits = 0;
		for (int i = 0; i < policy::feature_count(); ++i)
			bits = policy::with_setting(bits, static_cast<policy::feature>(i),
			                             policy::setting::block);
		const QString line = policy::settings_to_line(bits);
		check(policy::settings_from_line(line) == bits,
		      "every feature survives the line a policy file is written as");
	}

	section("screen sharing is a feature like the others");
	{
		policy_engine e;
		check(policy::feature_from_name("screenShare") == policy::feature::screen_share,
		      "it round-trips through its machine name, which is what files store");
		check(QString::fromLatin1(policy::feature_label(policy::feature::screen_share)) ==
		        "Screen sharing",
		      "it has a label for the settings page");
		check(policy::can_ask(policy::feature::screen_share),
		      "and a sentence to ask with, so `ask` is a real answer for it");

		// A grant is not a choice of surface, and the model must not confuse
		// them: the picker is asked every time and nothing about it is stored.
		// So a site rule can say allow, and that is all it says.
		e.set_setting("meet.example", policy::feature::screen_share,
		               policy::setting::allow);
		check(e.is_allowed(policy::feature::screen_share, "meet.example"),
		      "a site can be allowed to share");
		check(!e.is_allowed(policy::feature::screen_share, "elsewhere.example"),
		      "without allowing every other site");

		const quint64 bits = policy::with_setting(0, policy::feature::screen_share,
		                                            policy::setting::ask);
		check(policy::settings_to_line(bits).contains("screenShare:ask"),
		      QString("and it writes to a rule line (%1)")
		        .arg(policy::settings_to_line(bits)));
		check(policy::get_setting(policy::settings_from_line("screenShare:ask"),
		                           policy::feature::screen_share) ==
		        policy::setting::ask,
		      "and reads back from one");
	}

	// The twentieth feature, and the second one added since the shield's layout
	// grew a guard. That guard is why this one cost a minute rather than a
	// release: `try_phone` refuses to run when the panel does not cover every
	// feature exactly once.
	section("request desktop site is a per-site rule");
	{
		policy_engine e;
		// Blocked before anybody asks, because capture permission is what ends
		// Chromium's mDNS hiding and the desktop grants capture by default. A
		// saved file from before the feature must not read as a decision.
		check(policy::feature_from_name("webrtcLocal") == policy::feature::webrtc_local,
		      "local addresses are a feature a policy file can name");
		{
			policy_engine fresh;
			check(fresh.global_default(policy::feature::webrtc_local) == policy::setting::block,
			      "and WebRTC is offered none of them by default");
			fresh.set_setting("call.example", policy::feature::webrtc_local,
			                  policy::setting::allow);
			check(fresh.is_allowed(policy::feature::webrtc_local, "call.example") &&
			      !fresh.is_allowed(policy::feature::webrtc_local, "example.com"),
			      "until one site is named, and only that site");
		}
		// The exemptions are the engine's own pages, and nothing else may pass.
		check(local_document_runs_no_scripts(QUrl("file:///home/a/saved.html")) &&
		      local_document_runs_no_scripts(QUrl("file:///home/a/picture.svg")) &&
		      local_document_runs_no_scripts(QUrl("file:///home/a/no-extension")),
		      "a document on this disk runs no script, whatever it is called");
		check(local_document_runs_no_scripts(QUrl("file:///home/a/evil.html#.pdf")) &&
		      local_document_runs_no_scripts(QUrl("file:///home/a/evil.html?.pdf")),
		      "and a fragment or a query cannot make it a pdf");
		check(!local_document_runs_no_scripts(QUrl("file:///home/a/manual.PDF")) &&
		      !local_document_runs_no_scripts(QUrl("file:///home/a/")),
		      "the pdf viewer and a directory listing are drawn by the engine's script");
		check(!local_document_runs_no_scripts(QUrl("https://example.com/saved.html")),
		      "and the web is the policy's to decide");
		// The README tells people to type this line, so it is read back here.
		{
			QTemporaryDir dir;
			QFile f(dir.filePath("policy.ini"));
			check(f.open(QIODevice::WriteOnly) &&
			      f.write("[hydra]\nformat=1\nkind=policy\n"
			              "[sites]\nlocal-files=javascript:allow\n") > 0,
			      "a hand-written rule for local files");
			f.close();
			policy_engine typed;
			check(typed.load(dir.filePath("policy.ini")) &&
			      typed.setting_for("local-files", policy::feature::javascript) ==
			        policy::setting::allow,
			      "reads as the rule the shell asks for");
		}
		check(policy::feature_from_name("desktopSite") == policy::feature::desktop_site,
		      "it round-trips through the machine name that files store");
		check(e.global_default(policy::feature::desktop_site) == policy::setting::block,
		      "off by default — it is a deliberate lie about the machine, not a "
		      "correction, and not one to tell on somebody's behalf");
		e.set_setting("teams.microsoft.com", policy::feature::desktop_site,
		               policy::setting::allow);
		check(e.is_allowed(policy::feature::desktop_site, "teams.microsoft.com"),
		      "a site that refuses phones can be given the standing answer");
		check(!e.is_allowed(policy::feature::desktop_site, "example.com"),
		      "without telling every other site the same thing");

		const quint64 bits = policy::with_setting(0, policy::feature::desktop_site,
		                                            policy::setting::allow);
		check(policy::settings_to_line(bits).contains("desktopSite:allow"),
		      "and it writes to a rule line, so the answer survives a restart");
	}

	// `ask` has to survive the file. It very nearly did not: the engine kept a
	// private copy of the word list that knew "allow" and "block" only, so a
	// stored `ask` read back as `unset` -- which now means block, silently
	// undoing the choice.
	section("ask: survives being written down and read back");
	{
		const QString path = QDir::temp().filePath("hydra-policy-ask-test.ini");
		QFile::remove(path);
		{
			policy_engine e;
			e.set_global_default(policy::feature::camera, policy::setting::ask);
			e.set_setting("meet.example", policy::feature::microphone,
			               policy::setting::ask);
			e.set_setting("meet.example", policy::feature::camera,
			               policy::setting::allow);
			check(e.save(path), "a policy carrying ask writes");
		}
		{
			policy_engine e;
			check(e.load(path), "and reads back");
			check(e.global_default(policy::feature::camera) == policy::setting::ask,
			      "the global default is still ask, not unset");
			check(e.effective_setting(policy::feature::microphone, "meet.example") ==
			        policy::setting::ask,
			      "and so is the site rule");
			check(e.effective_setting(policy::feature::camera, "meet.example") ==
			        policy::setting::allow,
			      "a site that was answered keeps its answer");
		}
		QFile::remove(path);
	}

	section("ad hosts: what the seed list matches");
	{
		policy_engine e;
		request_filter f(&e);
		check(f.is_ad_host("doubleclick.net"), "the name itself");
		check(f.is_ad_host("stats.g.doubleclick.net"), "and any subdomain of it");
		check(!f.is_ad_host("notdoubleclick.net"),
		      "but not a name that merely ends with the same letters");
		check(!f.is_ad_host("doubleclick.net.evil.example"),
		      "and not a lookalike that puts it on the left — the trick this exists to stop");
		check(!f.is_ad_host("example.com"), "an unrelated host is not an ad host");
		check(!f.is_ad_host(""), "and neither is nothing");
	}

	// The filter list reaching a decision at all. It did not, for the whole life
	// of the filter-evolution loop: rules were proposed, checked, accepted, saved
	// and listed, and nothing asked them about a request.
	// **An investigation's trial: for its site, and gone when it ends.** The
	// Annoyed window tries network rules on a tab before anybody keeps them,
	// and the request filter is the profile's, so the trial is scoped by the
	// one thing a request carries -- its site.
	section("trial network rules apply to their site only, until cleared");
	{
		policy_engine e;
		request_filter f(&e);
		request_context ctx;
		ctx.site_host    = "www.news.example";
		ctx.request_host = "ads.example";
		ctx.url          = QUrl("https://ads.example/slot.js");
		check(!f.decide(ctx).block, "before a trial, nothing is blocked");

		filter_rule net, hide;
		filter_list::parse_rule("||ads.example^", &net);
		filter_list::parse_rule("news.example##.ad", &hide);
		f.set_trial("news.example", { net, hide });
		check(f.decide(ctx).block, "in trial, the request is blocked on the site");
		request_context elsewhere = ctx;
		elsewhere.site_host = "other.example";
		check(!f.decide(elsewhere).block, "and not on another site");

		e.set_setting("news.example", policy::feature::ads,
		              policy::setting::allow);
		check(f.decide(ctx).block,
		       "even where the shield allows ads: the trial is on purpose");

		f.set_trial(QString(), {});
		check(!f.decide(ctx).block, "and cleared, it blocks nothing");
	}

	section("accepted filter rules are enforced");
	{
		policy_engine e;
		filter_list   list;
		request_filter f(&e);

		request_context ctx;
		ctx.site_host    = "news.example";
		ctx.request_host = "tracker.example";
		ctx.url          = QUrl("https://tracker.example/beacon.gif");

		check(!f.decide(ctx).block, "with no list, nothing new is blocked");

		filter_rule r;
		r.text = "||tracker.example^";
		list.add(r);
		f.set_filter_list(&list);
		check(f.decide(ctx).block, "an accepted rule blocks the request it describes");

		request_context other = ctx;
		other.request_host = "cdn.example";
		other.url = QUrl("https://cdn.example/logo.png");
		check(!f.decide(other).block, "and leaves everything else alone");

		// The shield's escape hatch has to turn this off too, or "allow ads here"
		// half-works and the page still breaks for a reason the user disabled.
		e.set_setting("news.example", policy::feature::ads, policy::setting::allow);
		check(!f.decide(ctx).block,
		      "allowing ads for the site stops the accepted rules too");
	}

	// Fonts are spared the imported list. This engine ignores a rule's
	// resource-type option, so a broad rule matches a font URL by substring and
	// a blocked webfont turns a page's icons into ligature text. The ad-host
	// floor still holds, so a font from a known ad domain is blocked regardless.
	section("the imported list does not block fonts");
	{
		policy_engine e;
		filter_list   list;
		request_filter f(&e);
		filter_rule r;
		r.text = "||fonts.example^";
		list.add(r);
		f.set_filter_list(&list);

		request_context font;
		font.site_host    = "app.example";
		font.request_host = "fonts.example";
		font.url          = QUrl("https://fonts.example/icons.woff2");
		font.kind         = kind_from_hints("font/woff2", font.url);
		check(!f.decide(font).block,
		      "a font the list would match is left alone, so icons keep their glyphs");

		// The discriminator: same rule, same host, a non-font resource -- so a
		// pass proves the exemption is the kind, not the rule failing to match.
		request_context other = font;
		other.url  = QUrl("https://fonts.example/track.js");
		other.kind = kind_from_hints("*/*", other.url);
		check(f.decide(other).block,
		      "while a non-font resource on the same host still is: the kind, not the rule");

		// And the floor: a font from a known ad host is still blocked, by
		// is_ad_host, which the exemption does not touch.
		request_context adfont;
		adfont.site_host    = "app.example";
		adfont.request_host = "doubleclick.net";
		adfont.url          = QUrl("https://doubleclick.net/f.woff2");
		adfont.kind         = kind_from_hints("font/woff2", adfont.url);
		check(f.decide(adfont).block,
		      "but a font from a known ad host is still blocked by is_ad_host");
	}

	// What `scope` actually means, which is two things.
	//
	// `parse_rule` fills it with the site for a cosmetic rule and with the
	// *blocked host* for `||host^`, and `evaluate()`'s breadth check depends on
	// the second. Filtering requests by it -- which reads like an obvious fix for
	// "blocks() ignores scope" -- would compare a blocked host against the
	// visiting site, match almost nothing, and silently disable every network
	// rule. These pin the real behaviour so that fix is not made twice.
	section("network rules are global, and the field that looks like scope is not");
	{
		filter_rule parsed;
		check(filter_list::parse_rule("||tracker.example^", &parsed) &&
		          parsed.scope == "tracker.example",
		      "a network rule's scope is the host it blocks, not a site it applies on");
		check(filter_list::parse_rule("news.example##.ad", &parsed) &&
		          parsed.scope == "news.example",
		      "while a cosmetic rule's scope really is the site");

		policy_engine e;
		filter_list   list;
		request_filter f(&e);
		f.set_filter_list(&list);
		filter_rule r;
		filter_list::parse_rule("||tracker.example^", &r);
		list.add(r);

		request_context here;
		here.site_host    = "news.example";
		here.request_host = "tracker.example";
		here.url          = QUrl("https://tracker.example/beacon.gif");
		check(f.decide(here).block, "the rule blocks on the site where it was written");

		request_context elsewhere = here;
		elsewhere.site_host = "other.example";
		check(f.decide(elsewhere).block,
		      "and on every other site too, which is what EasyList syntax means");
	}

	section("cosmetic rules are not network rules");
	{
		policy_engine e;
		filter_list   list;
		request_filter f(&e);
		f.set_filter_list(&list);
		filter_rule r;
		r.text     = "news.example##.ad-banner";
		r.cosmetic = true;
		list.add(r);

		request_context ctx;
		ctx.site_host = "news.example";
		ctx.request_host = "news.example";
		ctx.url = QUrl("https://news.example/ad-banner.png");
		check(!f.decide(ctx).block,
		      "a cosmetic rule blocks no request, whatever its text happens to match");
	}

	// The cosmetic half, which was the other end of the same gap: accepted `##`
	// rules were stored and listed and hid nothing.
	section("cosmetic rules: which selectors reach which page");
	{
		filter_list list;
		auto rule = [&](const char *text) {
			filter_rule r;
			filter_list::parse_rule(QString::fromLatin1(text), &r);
			list.add(r);
		};
		rule("news.example##.ad-banner");
		rule("news.example##div#promo");
		rule("shop.example##.sponsored");
		rule("||tracker.example^");            // network, not cosmetic

		const QStringList here = cosmetic_filters::selectors_for(&list, "news.example");
		check(here.contains(".ad-banner") && here.contains("div#promo"),
		      "a site's own cosmetic rules are offered to it");
		check(here.size() == 2,
		      QString("and nothing else — not another site's, not the network rule (%1)")
		          .arg(here.join(", ")));
		check(cosmetic_filters::selectors_for(&list, "sport.news.example")
		          .contains(".ad-banner"),
		      "subdomains of the scope count, the way the rest of the policy model works");
		check(cosmetic_filters::selectors_for(&list, "other.example").isEmpty(),
		      "an unrelated site gets none");
		check(cosmetic_filters::selectors_for(&list, "").isEmpty(),
		      "and neither does a page with no host yet");
		check(cosmetic_filters::selectors_for(nullptr, "news.example").isEmpty(),
		      "no list, no selectors, rather than a crash");
	}

	// **A scope is a list**, as uBlock and EasyList write it: 1,456 of the
	// 11,643 site-scoped cosmetic rules in the holder's lists name more than
	// one site, and the whole list was compared against the hostname, so each
	// applied on none of them.
	section("cosmetic rules: a scope naming several sites covers each");
	{
		filter_list list;
		filter_rule r;
		filter_list::parse_rule("a.example,b.example,~ads.b.example##.promo", &r);
		list.add(r);
		check(cosmetic_filters::selectors_for(&list, "a.example")
		          .contains(".promo") &&
		          cosmetic_filters::selectors_for(&list, "www.b.example")
		              .contains(".promo"),
		       "each named site and a subdomain of one");
		check(cosmetic_filters::selectors_for(&list, "ads.b.example").isEmpty() &&
		          cosmetic_filters::selectors_for(&list, "c.example").isEmpty(),
		       "but not an excluded subdomain, nor a site it does not name");
		check(!filter_list::scope_matches("~a.example", "b.example"),
		       "and a scope of exclusions only applies nowhere");
	}

	// **The subscribed lists' cosmetic rules reach the page.** The shell
	// built the bridge from the person's own list alone, so EasyList's
	// site-scoped hiding was read, counted as in use, and applied nowhere --
	// found from an Annoyed report on Dailymotion listing four visible ad
	// slots that `dailymotion.com##div[class^="DisplayAd"]` exists to hide.
	section("cosmetic rules: the subscribed lists' rules are served too");
	{
		filter_list own, subscribed;
		filter_rule a, b, c;
		filter_list::parse_rule("news.example##.mine", &a);
		filter_list::parse_rule("news.example##div[class^=\"DisplayAd\"]", &b);
		filter_list::parse_rule("news.example##.mine", &c);
		own.add(a);
		subscribed.add(b);
		subscribed.add(c);
		cosmetic_filters bridge(&own);
		bridge.set_page_host("news.example");
		check(bridge.selectors() == QStringList{ ".mine" },
		       "without a subscribed list, only the person's own");
		bridge.set_subscription_list(&subscribed);
		check(bridge.selectors() ==
		          QStringList({ ".mine", "div[class^=\"DisplayAd\"]" }),
		       QString("with one, both -- own first, and a rule in both once "
		               "(%1)").arg(bridge.selectors().join(" | ")));
		check(bridge.selectors_json().contains("DisplayAd"),
		       "and that is what the page is handed");

		// An investigation's trial list, for this tab only, served after
		// the rest and taken back out when it ends.
		filter_list trial;
		filter_rule t;
		filter_list::parse_rule("news.example##.trying", &t);
		trial.add(t);
		bridge.set_trial_list(&trial);
		check(bridge.selectors().contains(".trying") &&
		          bridge.selectors().first() == ".mine",
		       "a trial rule is served after the person's own");
		bridge.set_trial_list(nullptr);
		check(!bridge.selectors().contains(".trying"),
		       "and is gone once the trial ends");
	}

	section("cosmetic rules: procedural ones are served by scope, and lifted");
	{
		generic_cosmetics generic;
		procedural_cosmetic::rule r;
		procedural_cosmetic::parse("div:has-text(Sponsored)", &r, nullptr);
		generic.procedural << procedural_cosmetic::scoped_rule{
			"news.example,~m.news.example", "div:has-text(Sponsored)",
			procedural_cosmetic::to_json(r) };
		procedural_cosmetic::parse(".box:upward(2)", &r, nullptr);
		generic.procedural << procedural_cosmetic::scoped_rule{
			"news.example", ".box:upward(2)", procedural_cosmetic::to_json(r) };
		check(generic.procedural_for("www.news.example").size() == 2 &&
		        generic.procedural_for("m.news.example").size() == 1 &&
		        generic.procedural_for("other.example").isEmpty(),
		      "each rule where its scope matches, and not under an excluded host");
		generic.add_exception("www.news.example", ".box:upward(2)");
		check(generic.procedural_for("www.news.example").size() == 1 &&
		        generic.procedural_for("news.example").size() == 2,
		      "a site exception lifts one on that site only");
		generic.add_exception(QString(), "div:has-text(Sponsored)");
		check(generic.procedural_for("www.news.example").isEmpty(),
		      "and one for everywhere lifts it everywhere");
		generic.elemhide.insert("news.example");
		check(generic.procedural_for("news.example").isEmpty(),
		      "$elemhide turns them off with the rest");
		generic.elemhide.clear();

		filter_list own;
		policy_engine pol;
		cosmetic_filters bridge(&own, &pol);
		bridge.set_generic(&generic);
		bridge.set_page_host("news.example");
		check(bridge.procedural_json().contains("upward"),
		      "the bridge hands the page the host's rules: " + bridge.procedural_json());
		pol.set_setting("news.example", policy::feature::ads, policy::setting::allow);
		check(bridge.procedural_json() == "[]",
		      "and none where ads are allowed: " + bridge.procedural_json());
	}

	section("cosmetic rules: an unscoped one is not applied everywhere");
	{
		// evaluate() rejects an unscoped cosmetic rule at accept time for being
		// unbounded, so one can only exist in a hand-edited file. Honouring it
		// globally would route around the check that exists to stop exactly that.
		filter_list list;
		filter_rule r;
		r.text = "##.ad";
		r.cosmetic = true;      // scope deliberately empty
		list.add(r);
		check(cosmetic_filters::selectors_for(&list, "news.example").isEmpty(),
		      "a cosmetic rule with no site is applied to no site");
	}

	// **The escape hatch, which reached the interceptor and not here.**
	// `request_filter::decide` skips the whole imported list for a site whose
	// `ads` setting is `allow`, because a half-working escape leaves the page
	// failing for a reason the person was told they had turned off. Cosmetic
	// rules are the other half of that list and were not skipped, so allowing
	// ads to un-break a page left its elements hidden by us.
	section("cosmetic rules: allowing ads for a site stops hiding too");
	{
		// Both halves of one list, because that is what the check is about: a
		// network rule for the requests and a cosmetic rule for the elements.
		filter_list list;
		auto rule = [&](const char *text) {
			filter_rule r;
			filter_list::parse_rule(QString::fromLatin1(text), &r);
			list.add(r);
		};
		rule("||cdn.news.example^");
		rule("news.example##.ad-banner");

		policy_engine pol;
		request_filter f(&pol);
		f.set_filter_list(&list);
		request_context ctx;
		ctx.site_host    = "news.example";
		ctx.request_host = "cdn.news.example";
		ctx.url          = QUrl("https://cdn.news.example/ad-banner.png");

		// **The relationship, not either value.** What is asserted is that the
		// two halves of one list answer the same switch -- so this fails if
		// either side stops honouring it, and it cannot pass by both sides
		// happening to be off. It also fails against the code before the fix,
		// where the network half moved and the cosmetic half did not.
		const bool blocked_before = f.decide(ctx).block;
		const bool hidden_before =
		  !cosmetic_filters::selectors_for(&list, "news.example", &pol).isEmpty();
		check(blocked_before && hidden_before,
		      "with no per-site rule, the list both blocks and hides");

		pol.set_setting("news.example", policy::feature::ads,
		                 policy::setting::allow);
		const bool blocked_after = f.decide(ctx).block;
		const bool hidden_after =
		  !cosmetic_filters::selectors_for(&list, "news.example", &pol).isEmpty();
		check(!blocked_after && !hidden_after,
		      "and allowing ads for the site stops both, not just the requests");
		check(blocked_before == hidden_before && blocked_after == hidden_after,
		      "the two halves of one list never disagree about one site");

		// The null policy is still the old behaviour, which is what the checks
		// above this section rely on -- said here so that is a decision rather
		// than an accident of their call sites.
		check(!cosmetic_filters::selectors_for(&list, "news.example").isEmpty(),
		      "no policy means no per-site opinion, so everything is filtered");

		// **An exact-host allowance does not reach a subdomain**, and this check
		// was written the other way round and failed, which is the model
		// correcting the test: `match_pattern` covers subdomains only for a
		// `*.domain.tld` pattern. What matters is that the cosmetic half agrees
		// with the network half about that too, rather than inventing its own
		// host comparison -- so both are asked, and the assertion is that they
		// say the same thing.
		request_context sub = ctx;
		sub.site_host    = "sport.news.example";
		sub.request_host = "cdn.news.example";
		check(f.decide(sub).block &&
		        !cosmetic_filters::selectors_for(&list, "sport.news.example", &pol)
		             .isEmpty(),
		      "an exact-host allowance reaches neither half on a subdomain");

		// And a wildcard pattern reaches both, which is what shows the cosmetic
		// half goes through the policy's own matching rather than comparing
		// strings: a host that is not spelled like the pattern is still allowed.
		pol.set_setting("*.news.example", policy::feature::ads,
		                 policy::setting::allow);
		check(!f.decide(sub).block &&
		        cosmetic_filters::selectors_for(&list, "sport.news.example", &pol)
		            .isEmpty(),
		      "and a *.news.example allowance reaches both");
	}

	// What a system player is told the stream is. Android's ACTION_VIEW needs a
	// media type or the chooser offers every app that claims http -- which means
	// a browser, and handing the stream to a browser is a loop back to here.
	section("media type: what an intent carries");
	{
		struct row { const char *url; const char *want; };
		const row rows[] = {
			{ "https://x/stream.m3u8",        "application/vnd.apple.mpegurl" },
			{ "https://x/manifest.mpd",       "application/dash+xml" },
			{ "https://x/clip.mp4",           "video/mp4" },
			{ "https://x/clip.MP4",           "video/mp4" },
			{ "https://x/clip.webm",          "video/webm" },
			{ "https://x/song.mp3",           "audio/mpeg" },
			{ "https://x/seg.ts",             "video/mp2t" },
			{ "https://x/master.m3u8?v=3",    "application/vnd.apple.mpegurl" },
			{ "https://x/watch?id=7",         "video/*" },
			{ "https://x/no-extension",       "video/*" },
		};
		for (const row &r : rows)
			check(media_mime_for(QUrl(r.url)) == QLatin1String(r.want),
			      QString("%1 -> %2").arg(r.url, media_mime_for(QUrl(r.url))));
		check(media_mime_for(QUrl("https://x/a.mp4/redirect")) == "video/*",
		      "an extension mid-path is not an extension, here as elsewhere");
	}

	section("the system player entry is Android's, and only Android's");
	{
		player_launcher p;
		bool has_system = false;
		for (const player_entry &e : p.players())
			if (e.id == player_launcher::system_id())
				has_system = true;
#ifdef Q_OS_ANDROID
		check(has_system, "on Android the system chooser is the entry");
#else
		check(!has_system,
		      "on the desktop there is no system entry — players are named and probed");
#endif
	}

	section("auto-detect media is per site, and refusing means not recording");
	{
		// The same request three times, changing only the policy. If the
		// counts did not differ this would be testing that a url is saveable,
		// which `test_streamtype` already does and which would pass whatever
		// the gate did.
		request_context ctx;
		ctx.site_host    = "video.test";
		ctx.request_host = "cdn.test";
		ctx.url          = QUrl("https://cdn.test/movie.mp4");

		policy_engine policy;
		{
			media_detector det(&policy);
			det.on_request(ctx, request_decision{});
			check(det.count_for("video.test") == 1,
			      "allowed by default, so the stream is recorded");
		}
		{
			policy.set_setting("video.test", policy::feature::media_detect,
			                    policy::setting::block);
			media_detector det(&policy);
			det.on_request(ctx, request_decision{});
			check(det.count_for("video.test") == 0,
			      "blocked for this site, so nothing is written down at all");
		}
		{
			// Another site must be unaffected -- a per-site rule that turned
			// the detector off everywhere would pass the check above.
			request_context other = ctx;
			other.site_host = "elsewhere.test";
			media_detector det(&policy);
			det.on_request(other, request_decision{});
			check(det.count_for("elsewhere.test") == 1,
			      "and the rule does not reach a site it was not set on");
		}
		{
			// The default-constructed path a driver or a test uses.
			media_detector det;
			det.on_request(ctx, request_decision{});
			check(det.count_for("video.test") == 1,
			      "a detector with no policy watches everything, as before");
		}
	}

	// **What the setting says it does, which was half true.** Every case above
	// builds a fresh detector and flips the switch before anything is recorded,
	// so none of them reaches the branch where a record already exists -- and
	// that is the branch the shield's own words are about: "Turning it off
	// empties the media badge here."
	section("turning auto-detect off drops what was already found");
	{
		request_context ctx;
		ctx.site_host    = "video.test";
		ctx.request_host = "cdn.test";
		ctx.url          = QUrl("https://cdn.test/movie.mp4");
		request_context other = ctx;
		other.site_host = "keep.test";

		policy_engine policy;
		media_detector det(&policy);

		// Recorded first, which is what the sections above never do.
		det.on_request(ctx, request_decision{});
		det.on_request(other, request_decision{});
		check(det.count_for("video.test") == 1 && det.count_for("keep.test") == 1,
		      "two sites recorded while both are allowed");

		// The badge is driven by this signal, so a drop that emitted nothing
		// would empty the list and leave the number over it unchanged. That is
		// `clear_all`'s own argument, and `clear_site` was written without it.
		QStringList announced;
		QObject::connect(&det, &media_detector::site_updated, &det,
		                  [&announced](const QString &host, int count) {
			announced << QString("%1=%2").arg(host).arg(count);
		});

		// **No explicit call.** The detector connects itself to the engine's
		// `changed()`, so this is the whole of what the shell does -- and that
		// is the point: the first version had the window's shield handler call
		// `drop_disallowed`, which covered the shield and not the settings
		// dialog where this setting's global default lives.
		policy.set_setting("video.test", policy::feature::media_detect,
		                    policy::setting::block);

		check(det.count_for("video.test") == 0,
		      "setting the rule is enough -- the detector heard it itself");
		check(det.count_for("keep.test") == 1,
		      "and a site that is still allowed keeps its own");
		check(announced == QStringList{ "video.test=0" },
		      QString("the badge is told, once, for the site that lost its "
		               "records (%1)").arg(announced.join(", ")));

		// Idempotent, because `on_policy_changed` runs on every policy edit and
		// most of them change nothing here. A second pass announcing again
		// would repaint the badge for a site that has not changed.
		announced.clear();
		check(det.drop_disallowed() == 0 && announced.isEmpty(),
		      "a second pass drops nothing and says nothing");

		// A global default is the case the shell's handler would have missed,
		// and the connection does not care which mutation it was.
		det.on_request(other, request_decision{});
		check(det.count_for("keep.test") == 1, "keep.test is recorded again");
		announced.clear();
		policy.set_global_default(policy::feature::media_detect,
		                          policy::setting::block);
		check(det.count_for("keep.test") == 0 &&
		        announced == QStringList{ "keep.test=0" },
		      QString("turning it off globally reaches a site with no rule of "
		               "its own (%1)").arg(announced.join(", ")));
		policy.set_global_default(policy::feature::media_detect,
		                          policy::setting::allow);

		// And `clear_site` announces now, which is the other half of the same
		// defect: it had no caller, so nothing had ever shown that it did not.
		// The connection above is still live -- a second one would have made
		// the list read `keep.test=0, keep.test=0` and hidden whether this
		// emits once, which is how this check failed on its first run.
		det.on_request(other, request_decision{});
		announced.clear();
		det.clear_site("keep.test");
		check(det.count_for("keep.test") == 0 &&
		        announced == QStringList{ "keep.test=0" },
		      QString("clear_site empties the site and says so, once (%1)")
		          .arg(announced.join(", ")));

		// No policy, no opinion: a driver's detector must not have its records
		// swept by a call that cannot know whether anything is disallowed.
		media_detector bare;
		bare.on_request(ctx, request_decision{});
		check(bare.drop_disallowed() == 0 && bare.count_for("video.test") == 1,
		      "a detector with no policy drops nothing");
	}

	section("the languages this browser asks for");
	{
		// The real thing this machine reports -- duplicated, and carrying
		// script subtags no browser sends. Using the measured value rather
		// than a tidy invention is the point: a tidy one would have passed
		// against a transformation that did nothing.
		const QStringList measured = { "en-US", "en-Latn-US", "en", "en",
			                            "en-Latn-US", "en-US" };
		check(accept_language::header_for(measured) == "en-US,en;q=0.9",
		      "the messy system list becomes what Chrome sends");

		const QStringList sv = { "sv-SE", "sv", "en-US", "en" };
		check(accept_language::header_for(sv)
		        == "sv-SE,sv;q=0.9,en-US;q=0.8,en;q=0.7",
		      "a Swedish system asks for Swedish first, English after");

		check(accept_language::header_for({ "sv-SE" }) == "sv-SE",
		      "a single language carries no quality, which is what q=1 means");
		// **The one tag the engine is told to run in**, which is a different
		// question from the header and was answered by nobody. Qt WebEngine
		// passes no `--lang`, so Chromium's ICU fell back to a bare language:
		// measured against the Chromium beside it, `Intl.DateTimeFormat()
		// .resolvedOptions().locale` was "en" here and "en-US" there, while
		// `Accept-Language` and `navigator.language` matched in both. A
		// browser saying en-US and resolving to en disagrees with itself, and
		// a site that stores a locale and re-reads it sees a change that never
		// happened -- Teams says "Language changes detected" on every load.
		check(accept_language::primary_tag(measured) == "en-US",
		      QString("the primary tag drops the script subtag (%1)")
		          .arg(accept_language::primary_tag(measured)));
		check(accept_language::primary_tag({ "sv-Latn-SE", "sv" }) == "sv-SE",
		      "and does so wherever the script sits");
		check(accept_language::primary_tag({ "de" }) == "de",
		      "a bare language is already a tag and is left alone");
		check(accept_language::primary_tag({ "", "fr-FR" }) == "fr-FR",
		      "an empty first entry is skipped rather than returned");
		check(accept_language::primary_tag({}).isEmpty(),
		      "and nothing in means nothing out, so the caller passes no flag");

		check(accept_language::header_for({}).isEmpty(),
		      "and no languages produce no header rather than an empty one");

		// A quality of zero means "not acceptable", so a long list must not
		// run down into saying it refuses its own languages.
		const QString many = accept_language::header_for(
		  { "a", "b", "c", "d", "e", "f", "g", "h", "i", "j", "k", "l" });
		check(!many.contains("q=0;") && !many.endsWith("q=0"),
		      "a long list never reaches q=0, which would refuse a language "
		      "it had just asked for");
	}

	section("the user agent this browser sends");
	{
		const QString qt_default =
		  "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) "
		  "QtWebEngine/6.8.2 Chrome/122.0.6261.171 Safari/537.36";
		const QString out = user_agent::corrected(qt_default, 140);

		check(!out.contains("QtWebEngine"),
		      "the token no real browser sends is gone");
		check(out.contains("Chrome/140.0.0.0"),
		      "and the version is Chrome's reduced form, not a made-up build");
		check(!out.contains("6261"),
		      "the old build numbers do not survive -- 140 wearing 122's "
		      "numbers is a combination that never shipped");
		check(out.contains("X11; Linux x86_64"),
		      "the platform is Qt's own and is left alone");
		check(out.startsWith("Mozilla/5.0 (") && out.endsWith("Safari/537.36"),
		      "and the string is still shaped like a user agent");
		check(!out.contains("  "),
		      "removing the token leaves no doubled space");

		// Idempotent: the factory derives from whatever the profile reports,
		// and a string that has already been through here must not be
		// mangled a second time.
		check(user_agent::corrected(out, 140) == out,
		      "running it twice changes nothing");

		// An Android-shaped string keeps its platform, since this project
		// builds for a phone and a transformation that hardcoded X11 would
		// quietly lie there.
		const QString droid =
		  "Mozilla/5.0 (Linux; Android 10; K) AppleWebKit/537.36 (KHTML, like Gecko) "
		  "QtWebEngine/6.8.2 Chrome/122.0.6261.171 Mobile Safari/537.36";
		const QString dout = user_agent::corrected(droid, 140);
		check(dout.contains("Linux; Android 10; K") && dout.contains("Mobile"),
		      "an Android string keeps its platform and its Mobile token");

		// **YouTube is told the engine's own name** (2026-12-06): called plain
		// Chrome, it served a minute of video and then nothing. Only its hosts
		// -- the banks and Teams that refused the token keep the corrected one.
		check(user_agent::wants_engine_name("www.youtube.com") && user_agent::wants_engine_name("youtube.com") &&
		        user_agent::wants_engine_name("rr4---sn-q4fl6ndl.googlevideo.com") &&
		        user_agent::wants_engine_name("www.youtube-nocookie.com") && user_agent::wants_engine_name("i.ytimg.com"),
		      "YouTube, its embeds and its video servers are told the engine's name");
		check(!user_agent::wants_engine_name("seb.se") && !user_agent::wants_engine_name("teams.microsoft.com") &&
		        !user_agent::wants_engine_name("notyoutube.com") && !user_agent::wants_engine_name("youtube.com.evil.example") &&
		        !user_agent::wants_engine_name("www.google.com"),
		      "nobody else is, a look-alike host included");
		const QString shim = user_agent::engine_name_shim("Mozilla/5.0 (X11) QtWebEngine/6.10.2 Chrome/134.0.0.0 it's");
		check(shim.contains("youtube\\.com|youtube-nocookie\\.com") && shim.contains("QtWebEngine/6.10.2") &&
		        shim.contains("it\\'s") && !shim.contains("%1"),
		      "the page-side half answers only in YouTube's frames, with the engine's string quoted safely");

		// **The System WebView's own string, which is a different shape and the
		// one the phone actually sends.** The Qt-flavoured Android string above
		// never reaches a page on Android: there is no Qt WebEngine there, so
		// what a site sees is this. Teams answered "your browser isn't
		// supported" to it.
		const QString wv =
		  "Mozilla/5.0 (Linux; Android 15; SM-F926B Build/AP3A.240905.015.A2; wv) "
		  "AppleWebKit/537.36 (KHTML, like Gecko) Version/4.0 "
		  "Chrome/131.0.6778.200 Mobile Safari/537.36";
		const QString wout = user_agent::corrected(wv, 140);

		check(!wout.contains("; wv"),
		      "the wv marker is gone — it is the documented way to say 'this is "
		      "not a browser', and it is read that way");
		check(!wout.contains("Version/4.0"),
		      "and so is Version/4.0, a number frozen since the stock browser "
		      "that no Chrome has sent since");
		check(!wout.contains("Build/"),
		      "the device build fingerprint goes too — real Chrome does not "
		      "send it, and it identifies the handset more precisely than any "
		      "site needs");
		// **This asserted the opposite, on a belief that turned out to be
		// false.** It said the model survives "because that part is true and
		// Chrome sends it". Chrome does not. Measured on the handset this
		// string was taken from, an Android 15 SM-F926B, Chrome announces
		// `Mozilla/5.0 (Linux; Android 10; K) ...` -- both frozen by its
		// user-agent reduction, because the pair identifies a phone far more
		// precisely than a site needs. Keeping them made hydra the only thing
		// on that phone announcing them.
		check(wout.contains("Linux; Android 10; K"),
		      "the android version and model are frozen, as Chrome freezes "
		      "them — a fingerprint removed and a difference from Chrome "
		      "closed at once");
		check(!wout.contains("SM-F926B") && !wout.contains("Android 15"),
		      "and the real handset is not announced by the one browser on it "
		      "that used to");
		check(wout.contains("Chrome/140.0.0.0") && wout.contains("Mobile Safari/537.36"),
		      "and what is left is shaped exactly like Chrome on Android");
		check(!wout.contains("  ") && !wout.contains(" )"),
		      "with no doubled space or orphaned bracket where the tokens were");
		check(user_agent::corrected(wout, 140) == wout,
		      "and running it twice changes nothing, as on the desktop");

		// **On a phone the engine is current, so it is claimed as it is.**
		// A constant here told sites WebView 156 was Chrome 140, a release
		// over a year old, which is the shape of the refusal this file exists
		// to prevent and needed nobody to forget anything to go wrong.
		QString newer = wv;
		newer.replace("131.0.6778.200", "999.0.1234.56");
		const QString eout = user_agent::engine_corrected(newer);
		check(eout.contains("Chrome/999.0.0.0") && !eout.contains("1234"),
		      "the engine's own major is claimed, reduced as Chrome reduces it");
		check(!eout.contains("; wv") && eout.contains("Linux; Android 10; K"),
		      "with every other correction still made");
		check(user_agent::engine_corrected(eout) == eout,
		      "and running it over its own answer changes nothing, since "
		      "Java may hand back a string it already set");
		check(user_agent::engine_full_version(newer) == "999.0.1234.56",
		      "the hints get the engine's full version");
		check(user_agent::engine_full_version(eout) ==
		        user_agent::claimed_full_version(999),
		      "and a reduced string, which has no build to give, gets a "
		      "full version of the same major rather than 999.0.0.0");
		// A device left behind: the emulator's image is WebView 109.
		check(user_agent::engine_corrected(wv) == user_agent::corrected(wv) &&
		      user_agent::engine_full_version(wv) == user_agent::claimed_full_version(),
		      "an engine older than the claim gets the claim, in the string "
		      "and the hints alike, since refused at the door is worse");
		const QString nameless = "Mozilla/5.0 (Linux; Android 10; K) Safari/537.36";
		check(user_agent::engine_corrected(nameless) ==
		        user_agent::corrected(nameless) &&
		      user_agent::engine_full_version(nameless) ==
		        user_agent::claimed_full_version(),
		      "a string naming no engine falls back to the claim");

		// **The hints claim what the string claims**: the same major in the
		// brand list, a full version of that major in the full list, and
		// Chrome's own names, so a check comparing them sees one browser.
		const QVariantMap brands = user_agent::claimed_brands(false, 140);
		const QVariantMap full   = user_agent::claimed_brands(true, 140);
		check(brands.value("Chromium") == "140" && brands.value("Google Chrome") == "140",
		      "the brand list names the claimed major, as Chromium and as Chrome");
		check(full.value("Chromium").toString().startsWith("140.") &&
		      full.value("Chromium") == user_agent::claimed_full_version(140) &&
		      brands.keys() == full.keys(),
		      "and the full list the same brands, each a full version of it");
		check(out.contains("Chrome/140."),
		      "which is the major the string itself says");

		// "Request desktop site", which is the only thing that opens a site
		// refusing phones outright. Measured case: teams.microsoft.com sends a
		// mobile user agent to /v2/unsupported-browser#isMobile=true,
		// server-side, and Chrome on Android gets the same page.
		const QString desk = user_agent::desktop_form(wout);
		check(!desk.contains("Android"),
		      "the desktop form drops the phone's platform");
		check(!desk.contains("Mobile"),
		      "and the Mobile token, which is the half a server keys on");
		check(desk.contains("(X11; Linux x86_64)"),
		      "claiming the platform the desktop build of this browser claims");
		// **The bug the first draft had.** A user agent has two parenthesised
		// groups; a pattern replace rewrote both and produced
		// "AppleWebKit/537.36 (X11; Linux x86_64)" in the middle of the string.
		check(desk.contains("(KHTML, like Gecko)"),
		      "while the second bracket group is left alone — only the platform "
		      "is the platform");
		check(desk.contains("Chrome/140.0.0.0") && desk.endsWith("Safari/537.36"),
		      "and the rest of the string is untouched");
		check(user_agent::desktop_form(desk) == desk,
		      "asking twice changes nothing");
	}

	section("the filter list is written atomically");
	{
		// Pinned for the same reason test_tree pins the outline: this file is
		// written from the same persistence path, so an interrupted save must
		// leave the previous rules rather than a prefix of the new ones. The
		// writer used to truncate first and return true unconditionally.
		const QString dir = QDir::tempPath() + "/hydra-filters-atomic";
		QDir(dir).removeRecursively();
		QDir().mkpath(dir);
		const QString path = dir + "/filters-ai.txt";

		filter_list fl;
		filter_rule r;
		r.text = "||ads.example^";
		r.note = "a rule to write";
		fl.add(r);
		check(fl.save(path), "a save reports success");
		check(QDir(dir).entryList(QDir::Files | QDir::Hidden).size() == 1,
		      "and leaves exactly one file: no temporary beside it");
		const QByteArray before = [&] {
			QFile f(path); f.open(QIODevice::ReadOnly); return f.readAll();
		}();
		check(!before.isEmpty(),
		      QString("with the rules in it (%1 bytes)").arg(before.size()));

		// Root ignores the permission bits, so the failure this provokes
		// cannot happen for uid 0 -- the same skip test_tree and test_state
		// carry, and the reason CI runs the suite as an ordinary user.
		if (::geteuid() == 0) {
			std::printf("  --    (running as root: a read-only file is still "
			             "writable, so the failed-save check is skipped)\n");
		} else {
			QFile::setPermissions(path, QFile::ReadOwner);
			filter_list more;
			filter_rule r2;
			r2.text = "||other.example^";
			more.add(r2);
			check(!more.save(path), "a save it cannot write says so");
			QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner);
			const QByteArray after = [&] {
				QFile f(path); f.open(QIODevice::ReadOnly); return f.readAll();
			}();
			check(after == before, "and the rules that were there are intact");
			check(QDir(dir).entryList(QDir::Files | QDir::Hidden).size() == 1,
			      "with nothing half-written left behind");
		}
		QDir(dir).removeRecursively();
	}

	// **Every field of `kiosk_config` has to survive a round trip.** The
	// struct carries its own defaults and `kiosk()` builds a fresh one, so a
	// field the pair forgets reads back as the default however it was set --
	// silently, and only on the next launch.
	//
	// Found that way: `alignment` was in neither `kiosk()` nor `set_kiosk()`
	// for as long as it existed, while the controller honoured it and the
	// `fit` setting that makes it matter was on the page. Nine of ten fields
	// persisted, which is exactly what nobody notices.
	section("the folder a finished download went to, when it is not there");
	{
		// **A row outlives the file it names.** The history survives a
		// restart, so a download whose folder has since been moved, renamed
		// or deleted is the ordinary case -- and "Open Folder" handed the
		// path to `QDesktopServices::openUrl` without asking, and without
		// reading the answer. `open_url_externally` already says why that is
		// not enough: it answers true for a great many things, and a silent
		// nothing is the failure this project keeps writing down.
		//
		// Found by reading a driver's output rather than by looking at this
		// code: `try_downloads` printed thirteen rows left over from earlier
		// runs, every one naming a scratch directory that had been removed.
		//
		// The decision is a free inline function so this can ask it without
		// linking the window; the button press is not the testable part.
		const QString dir = QDir::tempPath() + "/hydra-dl-folder";
		QDir(dir).removeRecursively();
		QDir().mkpath(dir);
		const QString file = dir + "/clip.mp4";
		{ QFile f(file); f.open(QIODevice::WriteOnly); f.write("x"); }

		check(download_folder_to_show(file) == QDir(dir).absolutePath(),
		      "a file that is there gives its containing folder");
		check(download_folder_to_show(dir) == QDir(dir).absolutePath(),
		      "and a directory download gives itself, not its parent");
		// The file gone but the folder still there is the common half: the
		// folder is still worth opening, which is why this is not keyed on
		// the file.
		QFile::remove(file);
		check(download_folder_to_show(file) == QDir(dir).absolutePath(),
		      "a file removed from a folder that remains still opens it");
		QDir(dir).removeRecursively();
		check(download_folder_to_show(file).isEmpty(),
		      "and a folder that is gone gives nothing to open");
		check(download_folder_to_show(QString()).isEmpty(),
		      "as does a job with no path at all");
	}

	section("what a download row says about the tab it came from");
	{
		// The row used to show the raw node id -- "From tab t-5" -- which is
		// an internal token: the tree shows titles, and the id appears
		// nowhere a person can see. The window is handed a namer rather than
		// the tree, so the wording is the testable part and the hover is not.
		check(download_tab_tooltip("t-5", "Qt documentation")
		        .contains("Qt documentation"),
		      "a tab that is still there is named");
		check(!download_tab_tooltip("t-5", "Qt documentation").contains("t-5"),
		      "and its id is not shown, having nothing to map it to");
		// The history outlives the tabs in it, so this is the ordinary case
		// rather than an error.
		check(download_tab_tooltip("t-5", QString())
		        .contains("no longer in the tree"),
		      "a tab that has gone says so");
		check(download_tab_tooltip(QString(), QString())
		        .contains("Not associated"),
		      "and a download with no tab at all is unchanged");
		// **Deliberately not claimed: that this is the same tab.** `add_tab`
		// takes the first free suffix, so a deleted id goes to the next new
		// tab and a restored history row can name one it never came from.
		// The wording says "a tab called X" for that reason, and this check
		// is what stops it drifting back to "that tab".
		check(!download_tab_tooltip("t-5", "Something").contains("that tab"),
		      "and no row claims to name the very tab it came from");
	}

	section("a finished download can be removed, a running one cannot");
	{
		download_manager dm;
		auto *fs = new fake_download_source;
		dm.add_source(fs);   // takes ownership
		QString err;
		const int id = dm.enqueue(QUrl("http://x/one"), "n", &err);
		check(id != 0, "the download is accepted onto the list");
		check(!dm.forget(id),
		      "a download still going is not removed from the list");
		fs->finish(id, true);   // -> done, terminal
		check(dm.forget(id), "once it has finished it can be removed");
		bool present = false;
		for (const download_job &j : dm.jobs())
			if (j.id == id)
				present = true;
		check(!present, "and it is gone from the list");
		check(!dm.forget(id), "removing what is not there does nothing");
	}

	section("Clear Finished drops every terminal download and keeps the rest");
	{
		download_manager dm;
		auto *fs = new fake_download_source;
		dm.add_source(fs);
		QString err;
		const int a = dm.enqueue(QUrl("http://x/a"), "na", &err);
		const int b = dm.enqueue(QUrl("http://x/b"), "nb", &err);
		const int c = dm.enqueue(QUrl("http://x/c"), "nc", &err);
		check(a && b && c, "three downloads on the list");
		check(dm.forget_finished() == 0,
		       "nothing is cleared while all are still going");
		fs->finish(a, true);    // -> done, terminal
		fs->finish(b, false);   // -> failed, terminal
		// c is left running
		check(dm.forget_finished() == 2,
		       "the finished and the failed ones are cleared together");
		int remaining = 0;
		bool c_present = false;
		for (const download_job &j : dm.jobs()) {
			++remaining;
			if (j.id == c) c_present = true;
		}
		check(remaining == 1 && c_present,
		       "and the one still going is left on the list");
		check(dm.forget_finished() == 0, "a second clear finds nothing to do");
	}

	section("a finished download is kept across a restart");
	{
		const QString hist = QDir::temp().filePath("hydra-dl-history.json");
		QFile::remove(hist);
		{
			download_manager dm;
			auto *fs = new fake_download_source;
			dm.add_source(fs);
			QString err;
			const int id = dm.enqueue(QUrl("http://x/keep.bin"), "n", &err);
			fs->finish(id, true);          // -> done
			dm.set_history_path(hist);
			check(dm.save_history(hist), "a save it can write reports success");
		}
		download_manager dm2;
		dm2.load_history(hist);
		check(dm2.jobs().size() == 1, "the finished download comes back");
		check(dm2.jobs().size() == 1 &&
		         dm2.jobs().first().url == QUrl("http://x/keep.bin") &&
		         dm2.jobs().first().terminal(),
		      "with its url and its terminal status");
		QFile::remove(hist);
	}

	section("the queue is kept across a restart, and goes on");
	{
		// **The holder, 2026-12-15**: Hydra hung with downloads waiting,
		// and on restart "I don't know how to find them again" -- the file
		// held finished downloads only. Every job is kept now; one still
		// going comes back waiting and starts, with what it takes to start
		// it and the page it was found on, and never a credential.
		struct fussy_source : fake_download_source {
			bool take = true;
			QString id() const override { return "fussy"; }
			bool accepts(const QUrl &, QString *why) const override {
				if (!take && why)
					*why = QStringLiteral("not any more");
				return take;
			}
		};
		const QString hist = QDir::temp().filePath("hydra-dl-queue.json");
		QFile::remove(hist);
		{
			download_manager dm;
			dm.set_history_path(hist);   // first: the automatic write is what is tested
			auto *fs = new fake_download_source;
			dm.add_source(fs);
			QString err;
			download_hints hints;
			hints.page = QUrl("https://example.test/watch?v=1");
			hints.known_media = true;
			const int going = dm.enqueue(QUrl("http://cdn.test/v1.mp4"), "n1", &err,
			                             { { "Cookie", "secret=1" }, { "Referer", "https://example.test/" } },
			                             "v1.mp4", hints);
			const int done = dm.enqueue(QUrl("http://cdn.test/v2.mp4"), "n2", &err);
			fs->finish(done, true);
			check(going && done, "one download still going and one finished");
			// Nothing has finished since the first was asked for: the file
			// must hold it already.
			QFile f(hist);
			const QByteArray text = f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
			check(text.contains("v1.mp4") && text.contains("\"waiting\""),
			      "the waiting download is in the file without anything finishing");
			check(!text.contains("secret=1") && text.contains("Referer"),
			      "with its headers, and never a cookie");
		}
		download_manager dm2;
		auto *fs2 = new fake_download_source;
		dm2.add_source(fs2);
		check(dm2.load_history(hist), "the file is read");
		const download_job *back = nullptr;
		for (const download_job &j : dm2.jobs())
			if (j.url == QUrl("http://cdn.test/v1.mp4"))
				back = &j;
		check(dm2.jobs().size() == 2 && back, "both come back");
		check(back && !back->terminal() && back->status == download_state::running,
		      QString("the one still going goes on (%1)")
		          .arg(back ? int(back->status) : -1));
		check(back && back->file_name == "v1.mp4" && back->known_media &&
		          back->page == QUrl("https://example.test/watch?v=1") &&
		          back->headers.value("Referer") == "https://example.test/" &&
		          !back->headers.contains("Cookie"),
		      "under its own name, from its page, with its headers but not the cookie");
		QFile::remove(hist);

		// One whose source will no longer take it, and nothing else will:
		// failed, saying so, with its page to fetch it again from.
		{
			download_manager dm;
			dm.set_history_path(hist);
			auto *fussy = new fussy_source;
			dm.add_source(fussy);
			QString err;
			download_hints hints;
			hints.page = QUrl("https://example.test/watch?v=2");
			check(dm.enqueue(QUrl("http://cdn.test/v3.mp4"), "n3", &err, {}, QString(), hints),
			      "a download the fussy source takes");
		}
		download_manager dm3;
		auto *fussy3 = new fussy_source;
		fussy3->take = false;
		dm3.add_source(fussy3);
		dm3.load_history(hist);
		check(dm3.jobs().size() == 1 && dm3.jobs().first().status == download_state::failed &&
		          dm3.jobs().first().error.contains("open its page") &&
		          dm3.jobs().first().page == QUrl("https://example.test/watch?v=2"),
		      QString("one nothing can start again comes back failed, with its page (%1)")
		          .arg(dm3.jobs().isEmpty() ? QString() : dm3.jobs().first().error));
		QFile::remove(hist);
	}

	section("the automatic write fires, and a refused start is history too");
	{
		// **The section above proves the codec and not the trigger.** It sets
		// the history path AFTER the job has finished and then calls
		// `save_history` by hand, so a manager whose automatic write never
		// fired at all would pass it -- and that automatic write is the only
		// one the shell relies on, because nothing in `main_window` ever calls
		// `save_history`. Here the path is set FIRST and nothing calls
		// `save_history`, so the file existing is the trigger having worked.
		const QString hist = QDir::temp().filePath("hydra-dl-auto.json");
		QFile::remove(hist);
		{
			download_manager dm;
			dm.set_history_path(hist);
			auto *fs = new fake_download_source;
			dm.add_source(fs);
			QString err;
			const int id = dm.enqueue(QUrl("http://x/auto.bin"), "n", &err);
			fs->finish(id, true);
			check(QFile::exists(hist),
			       "a finish writes the history with nobody asking");
		}
		{
			download_manager dm2;
			check(dm2.load_history(hist) && dm2.jobs().size() == 1 &&
			         dm2.jobs().first().url == QUrl("http://x/auto.bin"),
			       "and the row it wrote by itself reads back");
		}
		QFile::remove(hist);

		// **The fifth transition, which did not write.** Four of the five
		// ways a job becomes terminal call `persist_history` directly; a
		// source refusing to start happens inside `pump`'s sweep, set the
		// row to failed, emitted `changed()` so the window showed it, and
		// never wrote. The row was visible and then gone on the next start,
		// which is the shape of "history disappears" that survives every
		// test of the codec.
		{
			download_manager dm;
			dm.set_history_path(hist);
			auto *fs = new fake_download_source;
			fs->refuse_start = true;
			dm.add_source(fs);
			QString err;
			dm.enqueue(QUrl("http://x/refused.bin"), "n", &err);
			check(dm.jobs().size() == 1 && dm.jobs().first().terminal(),
			       "a source refusing to start leaves a terminal row");
			check(QFile::exists(hist),
			       "and that row is written to the history as well");
		}
		download_manager dm3;
		check(dm3.load_history(hist) && dm3.jobs().size() == 1 &&
		         dm3.jobs().first().status == download_state::failed,
		       "a download that never started comes back, as failed");
		QFile::remove(hist);
	}

	section("a download history that cannot be written says so");
	{
		// The manager writes this file by itself whenever the terminal set
		// moves, so no caller in the shell ever sees that write return. It
		// used to be `void` with `commit()`'s answer discarded: a profile
		// directory that could not be written lost every finished row and
		// said nothing, which is what `saved_or_said` exists to prevent for
		// every other store here. `save_failed` is the only route from this
		// class to the status bar, so the automatic write is what has to
		// raise it -- an explicit call returning false reaches nobody.
		//
		// **What this fixture reaches, measured rather than assumed.**
		// `QSaveFile::open` refuses an existing target that is not writable,
		// so a read-only file exercises the open guard and never gets as far
		// as `commit()`: sabotaging the commit line alone -- writing and
		// returning true unconditionally, which is what this code did before
		// -- leaves all seven checks below green. The section after this one
		// reaches commit instead, through a file-size limit.
		const QString dir = QDir::tempPath() + "/hydra-dl-history-ro";
		QDir(dir).removeRecursively();
		QDir().mkpath(dir);
		const QString hist = dir + "/history.json";

		download_manager dm;
		auto *fs = new fake_download_source;
		dm.add_source(fs);
		QString err;
		const int id = dm.enqueue(QUrl("http://x/ro.bin"), "n", &err);
		fs->finish(id, true);
		check(dm.save_history(hist), "a save it can write reports success");
		const QByteArray before = [&] {
			QFile f(hist); f.open(QIODevice::ReadOnly); return f.readAll();
		}();
		check(!before.isEmpty(), "and wrote the row");

		// As root the permission bits are advice: a 0400 file is written
		// without complaint, so these assertions fail against correct code.
		// Skipped rather than adapted, as test_state does for the same
		// reason -- CI's build job is root in a container.
		if (::geteuid() == 0) {
			std::printf("  --    running as root: a read-only file is still "
			             "writable, so the failed-save checks are skipped\n");
		} else {
			QFile::setPermissions(hist, QFile::ReadOwner);
			check(!dm.save_history(hist),
			      "a save it cannot write reports failure");

			int said = 0;
			QObject::connect(&dm, &download_manager::save_failed,
			                  [&said] { ++said; });
			dm.set_history_path(hist);
			check(dm.forget_finished() == 1,
			      "clearing the finished row triggers the automatic write");
			check(said == 1, "and that write failing is signalled, not swallowed");

			QFile::setPermissions(hist, QFile::ReadOwner | QFile::WriteOwner);
			const QByteArray after = [&] {
				QFile f(hist); f.open(QIODevice::ReadOnly); return f.readAll();
			}();
			check(after == before, "with the history that was there still whole");
			check(QDir(dir).entryList(QDir::Files | QDir::Hidden).size() == 1,
			      "and nothing half-written left beside it");
		}
		QDir(dir).removeRecursively();
	}

	section("history load keeps only the terminal rows in the file");
	{
		const QString hist = QDir::temp().filePath("hydra-dl-guard.json");
		QFile f(hist);
		check(f.open(QIODevice::WriteOnly), "wrote a history fixture");
		f.write("[{\"url\":\"http://x/done\",\"status\":\"done\"},"
		         "{\"url\":\"http://x/run\",\"status\":\"running\"}]");
		f.close();
		download_manager dm;
		check(dm.load_history(hist), "a history it can read reports success");
		check(dm.jobs().size() == 1, "a non-terminal row in the file is ignored");
		check(dm.jobs().size() == 1 &&
		         dm.jobs().first().url == QUrl("http://x/done"),
		      "and the terminal one is loaded");
		QFile::remove(hist);
	}

	section("a history whose bytes never reach the disk reports failure");
	{
		// **The half a read-only file cannot test.** QFile buffers, so
		// `write` returns a full count for bytes that are still in memory and
		// the only honest answer comes from `commit()`. RLIMIT_FSIZE is the
		// one way this suite can produce that: the open succeeds, the write
		// reports every byte taken, and the flush inside commit fails.
		// Measured before it was relied on -- open 1, write 8192 of 8192,
		// commit 0, and no file left behind.
		//
		// The signal has to be ignored or the write kills the process, and
		// the limit is restored immediately: it is the whole process's while
		// it is set, and it applies to regular files only, so the suite's own
		// stdout is a pipe and unaffected.
		const QString dir = QDir::tempPath() + "/hydra-dl-history-full";
		QDir(dir).removeRecursively();
		QDir().mkpath(dir);
		const QString hist = dir + "/history.json";

		download_manager dm;
		auto *fs = new fake_download_source;
		dm.add_source(fs);
		QString err;
		for (int i = 0; i < 40; ++i) {
			const int id = dm.enqueue(
			  QUrl(QString("http://x/row-%1-with-a-long-enough-name.bin").arg(i)),
			  "n", &err);
			fs->finish(id, true);
		}
		check(dm.save_history(hist), "a save under no limit reports success");
		const qint64 full = QFileInfo(hist).size();
		check(full > 1024,
		       QString("and the history is bigger than the limit (%1 bytes)")
		         .arg(full));

		void (*was_sig)(int) = ::signal(SIGXFSZ, SIG_IGN);
		rlimit was{};
		::getrlimit(RLIMIT_FSIZE, &was);
		rlimit capped = was;
		capped.rlim_cur = 1024;
		const bool set = ::setrlimit(RLIMIT_FSIZE, &capped) == 0;
		const bool said = set ? dm.save_history(hist) : true;
		::setrlimit(RLIMIT_FSIZE, &was);
		::signal(SIGXFSZ, was_sig);

		if (!set) {
			std::printf("  --    RLIMIT_FSIZE could not be lowered here, so "
			             "the commit check is skipped\n");
		} else {
			check(!said, "a save whose bytes cannot reach the disk reports "
			              "failure");
			check(QFileInfo(hist).size() == full,
			       "and the history that was there is still whole");
			check(QDir(dir).entryList(QDir::Files | QDir::Hidden).size() == 1,
			       "with nothing half-written left beside it");
		}
		QDir(dir).removeRecursively();
	}

	section("a damaged download history is not read as an empty one");
	{
		// The other half of the store above, and the more expensive one. The
		// manager rewrites this file whenever a download finishes, so a file
		// read as empty is REPLACED by whatever this session has -- the rows
		// that would not parse are gone, and the file that held them is
		// already overwritten by the time anybody wonders. `policy_engine`
		// had to make the same distinction for the same reason.
		//
		// `QJsonDocument::fromJson` answers a truncated file with an empty
		// array, which is exactly what a profile with no finished downloads
		// looks like. Only the parse error separates them.
		const QString hist = QDir::temp().filePath("hydra-dl-damaged.json");

		QFile::remove(hist);
		download_manager fresh;
		check(fresh.load_history(hist),
		      "an absent history is an ordinary first run, not a failure");

		QFile f(hist);
		check(f.open(QIODevice::WriteOnly), "wrote a truncated fixture");
		// A real history cut off mid-row: valid JSON as far as it goes, and
		// not valid JSON.
		f.write("[{\"url\":\"http://x/one\",\"status\":\"done\"},"
		         "{\"url\":\"http://x/tw");
		f.close();

		download_manager dm;
		check(!dm.load_history(hist), "a damaged history reports failure");
		check(dm.jobs().isEmpty(),
		      "and loads nothing, rather than the rows it could reach");

		// The point of reporting it: the caller stops writing. With no path
		// the manager's own write is a no-op, so the damaged file is left
		// exactly as it was for somebody to look at.
		const QByteArray before = [&] {
			QFile r(hist); r.open(QIODevice::ReadOnly); return r.readAll();
		}();
		dm.forget_finished();
		const QByteArray after = [&] {
			QFile r(hist); r.open(QIODevice::ReadOnly); return r.readAll();
		}();
		check(after == before, "with the file it could not read left alone");
		QFile::remove(hist);
	}

	section("per-tab zoom persists, and neither end stores 100%");
	{
		QHash<QString, double> z;
		z.insert("a1", 1.5);
		z.insert("b2", 0.75);
		z.insert("c3", 1.0);   // the default -- must not be written
		const QByteArray json = zoom_store::to_json(z);
		const QJsonObject o = QJsonDocument::fromJson(json).object();
		check(o.size() == 2 && !o.contains("c3"),
		      "to_json writes the real zooms and omits 100%");
		const QHash<QString, double> back = zoom_store::from_json(json);
		check(back.size() == 2 && qFuzzyCompare(back.value("a1"), 1.5) &&
		         qFuzzyCompare(back.value("b2"), 0.75),
		      "and they round-trip with their factors intact");
		// A 100% row a hand-edited or older file might carry is dropped on load.
		const QHash<QString, double> guard =
		  zoom_store::from_json("{\"x\":1.0,\"y\":2.0}");
		check(guard.size() == 1 && !guard.contains("x"),
		      "from_json ignores a 100% row in the file");

		// **An empty map and a file that did not parse are the same value.**
		// `save_zoom` writes the whole map every time, so a zoom.json read as
		// empty is replaced by the first Ctrl+= -- every remembered zoom gone
		// for one bad file. Only the parse error tells the two apart, and the
		// window hands the answer to `keep_or_disown`.
		bool parsed = false;
		const QHash<QString, double> none = zoom_store::from_json("{}", &parsed);
		check(none.isEmpty() && parsed,
		      "an empty object parses, and is genuinely no zooms");
		zoom_store::from_json("{\"a\":1.5", &parsed);
		check(!parsed, "a truncated object does not parse");
		zoom_store::from_json("", &parsed);
		check(!parsed, "and neither does an empty file");
		zoom_store::from_json("[1,2,3]", &parsed);
		check(!parsed, "nor valid json that is not an object");
	}

	section("a kiosk setting survives being written and read back");
	{
		kiosk_config c;
		c.home = QUrl("https://example.com/board");
		c.design_size = QSize(1280, 720);
		c.scale = scale_mode::geometric;
		c.fit = fit_mode::cover;
		c.alignment = Qt::AlignRight | Qt::AlignBottom;
		c.hide_cursor = false;
		c.idle_reset_seconds = 90;
		c.watchdog = false;
		c.allow_escape = false;
		c.clear_between_sessions = true;
		c.disable_input = true;
		settings_store::set_kiosk(c);

		const kiosk_config back = settings_store::kiosk();
		check(back.home == c.home, "the home page");
		check(back.design_size == c.design_size, "the design size");
		check(back.scale == c.scale, "the scale mode");
		check(back.fit == c.fit, "the fit mode");
		check(back.alignment == c.alignment,
		      QString("the anchor (%1 vs %2)")
		          .arg(int(back.alignment)).arg(int(c.alignment)));
		check(back.hide_cursor == c.hide_cursor, "hiding the cursor");
		check(back.idle_reset_seconds == c.idle_reset_seconds, "the idle reset");
		check(back.watchdog == c.watchdog, "the watchdog");
		check(back.allow_escape == c.allow_escape, "whether Esc leaves");
		check(back.disable_input, "a screen only to look at stays one");
		check(back.clear_between_sessions == c.clear_between_sessions,
		      "clearing between sessions");

		// **Every value above differs from the struct's own default**, or a
		// field that is never written would read back as the default and pass.
		const kiosk_config fresh;
		check(fresh.alignment != c.alignment && fresh.fit != c.fit &&
		          fresh.scale != c.scale && fresh.watchdog != c.watchdog,
		      "and the values written are not the defaults, so a field that "
		      "is never stored cannot pass by accident");

		// **And a field added later cannot slip past the list above**, which
		// names ten by hand -- an eleventh would simply be unmentioned, which
		// is precisely how `alignment` went nine years' worth of settings
		// without being stored. This fails to compile when the struct grows,
		// and says what to do.
		static_assert(sizeof(kiosk_config) == 48,
		               "kiosk_config gained or lost a field: store it in "
		               "kiosk()/set_kiosk, offer it on the kiosk page, and "
		               "add it to the round trip above");
	}

	// **A rule set read from one thread while another adds to it.**
	//
	// `policy_engine`'s header used to say reads "tolerate a stale snapshot",
	// which is an argument about *when* a value was written offered in defence
	// of a *span of memory*. `effective_setting` walks `m_rules` by reference
	// and `set_setting` can `push_back` into it; a QVector that reallocates
	// frees the buffer the reader is walking, and no tolerance for staleness
	// covers that.
	//
	// The boundary is Android's: `HydraWebView.shouldInterceptRequest` runs "on
	// a network thread" and reaches this class through
	// `android_view::should_block`, while the UI thread is free to toggle a
	// per-site permission. Measured on Qt 6.8.2, the desktop interceptor runs
	// on the main thread and crosses nothing -- which is why this was invisible
	// here.
	//
	// **What this section catches, and what it does not.** Sabotaged -- both
	// locks removed -- it passed three times out of three: a freed QVector
	// buffer is still mapped, and a two-bit setting read out of it parses to a
	// legal value, so neither a crash nor the counter below fires. So this is
	// not the proof that the lock is needed, and must not be quoted as one.
	//
	// What it does guard is the other hazard, which is not hypothetical: adding
	// a lock turns every call between the class's own public methods into a
	// deadlock, and `load` kept one -- the suite hung at zero CPU until a
	// `gdb -p` named the frame. This section deadlocks if that comes back, and
	// asserts every write landed.
	//
	// **The race itself was proved outside the suite**, because `test/Makefile`
	// has no sanitizer mode, so nothing here can be run under one. A probe
	// linking `policy_engine.cpp` alone, built with `-fsanitize=address` and
	// doing exactly what this section does, reported on every one of three runs:
	//
	//     ERROR: AddressSanitizer: heap-use-after-free ... READ of size 8
	//       #2 policy_engine::match_pattern(...) policy_engine.cpp:157
	//       #3 policy_engine::effective_setting_unlocked(...) :194
	//     freed by thread T0 here:
	//       #1 QArrayDataPointer<policy_engine::rule>::reallocateAndGrow(...)
	//       #5 QList<policy_engine::rule>::push_back(...)
	//
	// and with the locks restored, three clean runs, 4000 rules, ~1300 reads.
	//
	// Bounded by construction: the writer runs a fixed number of iterations and
	// the reader stops on the flag it sets.
	section("Messenger read with its window closed is the default, and a choice holds");
	{
		// On unless chosen off (holder, 2026-12-14, #messenger-download:
		// Hydra should read and download in the background). A pinned off
		// survives; on again follows the default, storing nothing.
		check(settings_store::messenger_background(), "on by default");
		settings_store::set_messenger_background(false);
		check(!settings_store::messenger_background(), "off once chosen");
		settings_store::set_messenger_background(true);
		check(settings_store::messenger_background(), "and on again");
	}

	section("pages put together in memory unless chosen, and the choice stored only when made");
	{
		// holder, 2026-12-15: two freezes in a day with the GPU compositing.
		QSettings file = settings_store::settings_file();
		check(settings_store::compositing_choice().isEmpty() && !settings_store::gpu_compositing() &&
		          !file.contains("engine/compositing"),
		      "untouched: the default, in memory, and nothing in the file");
		check(settings_store::close_choice().isEmpty() && !file.contains("ui/onClose"), "closing the window follows the default, and writes nothing");
		settings_store::set_close_choice("quit");
		file.sync();
		check(settings_store::close_choice() == "quit" && file.value("ui/onClose") == "quit", "a choice is kept");
		settings_store::set_close_choice(QString());
		file.sync();
		check(settings_store::close_choice().isEmpty() && !file.contains("ui/onClose"), "and taken back, is gone");
		settings_store::set_compositing_choice("gpu");
		file.sync();
		check(settings_store::gpu_compositing() && file.value("engine/compositing").toString() == "gpu",
		      "the graphics card, once chosen, is stored as a choice");
		settings_store::set_compositing_choice("software");
		check(!settings_store::gpu_compositing() && settings_store::compositing_choice() == "software",
		      "in memory chosen is a choice too, kept when the default moves");
		settings_store::set_compositing_choice(QString());
		file.sync();
		check(settings_store::compositing_choice().isEmpty() && !file.contains("engine/compositing"),
		      "Default takes the key away, to follow the build again");
	}

	section("locking the rule set neither deadlocks nor drops a write");
	{
		policy_engine eng;
		eng.set_global_default(policy::feature::javascript, policy::setting::allow);

		std::atomic<bool> writing{true};
		std::atomic<int>  reads{0};
		std::atomic<int>  bad{0};

		std::thread reader([&] {
			while (writing.load(std::memory_order_relaxed)) {
				const policy::setting got =
				  eng.effective_setting(policy::feature::javascript,
				                         "shop.example.com");
				// Any of the three is a legitimate answer while rules arrive;
				// anything else means the read saw something that is not a
				// setting, which is what walking a freed buffer looks like
				// when it does not simply crash.
				if (got != policy::setting::allow && got != policy::setting::block &&
				    got != policy::setting::ask)
					bad.fetch_add(1, std::memory_order_relaxed);
				reads.fetch_add(1, std::memory_order_relaxed);
			}
		});

		// Enough to force the vector to reallocate many times over: QVector
		// grows geometrically, so the reallocations are the early pushes and
		// the count only has to be comfortably past them.
		for (int i = 0; i < 4000; ++i)
			eng.set_setting(QString("site%1.example.com").arg(i),
			                 policy::feature::javascript,
			                 (i % 2) ? policy::setting::block : policy::setting::allow);

		writing.store(false, std::memory_order_relaxed);
		reader.join();

		// Weak by the measurement above -- it passes unlocked too -- and kept
		// because a value that is not a setting is worth failing on if it ever
		// does appear. It is not evidence that the lock works.
		check(bad.load() == 0,
		      QString("every concurrent read answered with a setting (%1 bad "
		               "of %2 reads)").arg(bad.load()).arg(reads.load()));
		check(reads.load() > 0,
		      QString("and the reader actually ran (%1 reads)").arg(reads.load()));
		check(eng.rules().size() == 4000,
		      QString("every rule the writer added is there (%1)")
		          .arg(eng.rules().size()));
	}

	// **Counted, not merely attempted.** A cleanup whose failure is invisible is
	// how a suite leaks a scratch tree per run while reporting all-passed, so the
	// removal's result is a check like any other.
	const bool swept = QDir(tmp).removeRecursively();
	check(swept && !QDir(tmp).exists(),
	      QString("the scratch tree is gone afterwards (%1)").arg(tmp));

	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail == 0 ? 0 : 1;
}
