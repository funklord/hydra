#include "player_launcher.h"
#include "media_detector.h"
#ifdef Q_OS_ANDROID
#include "android_intents.h"
#endif

#include <QProcess>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStandardPaths>

namespace {

struct known_player {
	const char *id;
	const char *label;
	bool native_streams;   // handles HLS/DASH manifests itself
};

// The full menu of what is supported, installed or not -- the settings UI shows
// the missing ones greyed out so the user can see what to install (sec 11.3).
const known_player k_known[] = {
	{ "mpv",      "mpv",       true  },
	{ "vlc",      "VLC",       true  },
	{ "smplayer", "SMPlayer",  true  },
	{ "ffplay",   "ffplay",    true  },
	// **snurra**, this workspace's own player (2026-11-13): mplayer's command
	// line, URLs straight to FFmpeg. Whether that FFmpeg plays a manifest
	// through the local proxy is unmeasured, so a stream is assembled for it
	// as for mplayer.
	{ "snurra",   "snurra",    false },
	{ "mplayer2", "mplayer2",  false },
	{ "mplayer",  "mplayer",   false },
};

// The terminals tried when none is configured, in order, with the option
// after which each takes a program and its arguments as separate words.
// `x-terminal-emulator` first: it is the desktop's own choice on Debian, and
// policy requires it to take `-e` that way -- checked with qterminal, which
// is what it names here, by passing it an argument with a space and a url
// with `&` in it. The options that take one string to be split by a shell
// (xfce4-terminal's `-e`, gnome-terminal's old `-e`) are not used: a url
// with `&` in it would be cut there.
struct known_terminal {
	const char *program;
	const char *option;   // empty: the program follows directly
};
const known_terminal k_terminals[] = {
	{ "x-terminal-emulator", "-e" },
	{ "xterm",               "-e" },
	{ "konsole",             "-e" },
	{ "gnome-terminal",      "--" },
	{ "xfce4-terminal",      "-x" },
	{ "mate-terminal",       "-x" },
	{ "terminator",          "-x" },
	{ "qterminal",           "-e" },
	{ "alacritty",           "-e" },
	{ "urxvt",               "-e" },
	{ "kitty",               ""   },
	{ "foot",                ""   },
};

bool is_manifest(const media_item &item) {
	return item.kind == media_kind::hls || item.kind == media_kind::dash;
}

}  // namespace

player_launcher::player_launcher() {
	refresh();
}

void player_launcher::refresh() {
	m_players.clear();
#ifdef Q_OS_ANDROID
	// One entry, and no probing. Android has no PATH to search and no way to
	// ask which app would answer an intent without resolving it, so the honest
	// offer is "the system's chooser" rather than a list of names that would all
	// be false.
	{
		player_entry e;
		e.id        = QString::fromLatin1(system_id());
		e.label     = "System player";
		e.installed = true;
		// Cautious, for the same reason Custom... is: which app takes the intent is
		// the system's choice and the user's, so whether it reads a manifest
		// cannot be known from here. Claiming it can is how a stream ends up
		// handed to a player that shows a black screen.
		e.native_streams = false;
		m_players.push_back(e);
	}
	m_selected = QString::fromLatin1(system_id());
	return;
#endif
	for (const known_player &k : k_known) {
		player_entry e;
		e.id             = QString::fromLatin1(k.id);
		e.label          = QString::fromLatin1(k.label);
		e.native_streams = k.native_streams;
		e.path           = QStandardPaths::findExecutable(e.id);
		e.installed      = !e.path.isEmpty();
		m_players.push_back(e);
	}

	// The Custom... entry is always offered; whether it works is up to whatever
	// the user typed, which is checked when it is set rather than probed here.
	{
		player_entry e;
		e.id             = QString::fromLatin1(custom_id());
		e.label          = "Custom…";
		// Unknown, so assume the *cautious* answer rather than the convenient
		// one: an HLS stream is assembled into a progressive file before it
		// reaches this player. That works whatever the command turns out to
		// be, whereas assuming it reads manifests fails at playback with
		// nothing to point at.
		e.native_streams = false;
		e.installed      = false;
		m_players.push_back(e);
		set_custom_command(m_custom);   // re-resolves its path
	}

	// Resolve the default from what is present -- never assume mpv exists.
	if (!entry(m_selected) || !entry(m_selected)->installed) {
		m_selected.clear();
		for (const player_entry &e : m_players) {
			if (e.installed) { m_selected = e.id; break; }
		}
	}
}

QList<player_entry> player_launcher::installed() const {
	QList<player_entry> out;
	for (const player_entry &e : m_players)
		if (e.installed)
			out.push_back(e);
	return out;
}

const player_entry *player_launcher::entry(const QString &id) const {
	for (const player_entry &e : m_players)
		if (e.id == id)
			return &e;
	return nullptr;
}

bool player_launcher::selected_handles_streams() const {
	const player_entry *e = entry(m_selected);
	return e && e->installed && e->native_streams;
}

QString player_launcher::warning_for(const media_item &item) const {
	const player_entry *e = entry(m_selected);
	if (!e || !e->installed)
		return "No external player found. Install mpv, VLC, or mplayer.";
	// Said on the button, before the click: a silent video is otherwise
	// discovered by watching one.
	if (item.has_video && !item.has_audio) {
		if (item.audio.isEmpty())
			return "Picture only: this stream carries no sound.";
		if (!takes_audio_beside(e->id))
			return QString("Picture only: %1 cannot play the sound beside it, "
			               "so it will be silent. mpv, VLC and mplayer can.")
			    .arg(e->label);
	}
	if (!is_manifest(item) || e->native_streams)
		return QString();

	// **Neither kind reaches a player as a manifest any more.** HLS has been
	// assembled into one progressive file since sec 11.3 landed, and DASH is
	// assembled through the same engine now, so a player that cannot read
	// manifests is no longer a limitation worth reporting for either.
	//
	// The two messages that used to stand here said DASH assembly was not
	// implemented. It is, with one gap: an MPD that carries its audio
	// separately is refused rather than assembled into a silent file. That
	// cannot be said from here -- nothing has fetched the manifest at this
	// point, so a warning would be a guess about a file nobody has read -- and
	// the assembler says it precisely, at the moment it knows, through the
	// status line.
	return QString();
}

void player_launcher::set_custom_command(const QString &cmd) {
	m_custom = cmd.trimmed();
	for (player_entry &e : m_players) {
		if (e.id != QLatin1String(custom_id()))
			continue;
		const QStringList parts = m_custom.split(QRegularExpression("\\s+"),
		                                          Qt::SkipEmptyParts);
		e.path      = parts.isEmpty() ? QString()
		                              : QStandardPaths::findExecutable(parts.first());
		// An absolute path that exists is equally valid as a PATH lookup.
		if (e.path.isEmpty() && !parts.isEmpty() && QFileInfo(parts.first()).isExecutable())
			e.path = parts.first();
		e.installed = !e.path.isEmpty();
		e.label     = m_custom.isEmpty() ? "Custom…"
		                                 : QString("Custom… (%1)").arg(parts.value(0));
		return;
	}
}

QStringList player_launcher::resolve_terminal(const QString &configured) {
	QStringList parts = configured.split(QRegularExpression("\\s+"), Qt::SkipEmptyParts);
	if (!parts.isEmpty()) {
		QString path = QStandardPaths::findExecutable(parts.first());
		if (path.isEmpty() && QFileInfo(parts.first()).isExecutable())
			path = parts.first();
		// A configured terminal that is not there falls back rather than
		// leaving the player with none: the setting says "a terminal, this
		// one", and a different one is closer to that than no terminal.
		if (!path.isEmpty()) {
			parts.first() = path;
			return parts;
		}
	}
	for (const known_terminal &t : k_terminals) {
		const QString path = QStandardPaths::findExecutable(QString::fromLatin1(t.program));
		if (path.isEmpty())
			continue;
		QStringList out{ path };
		if (*t.option)
			out << QString::fromLatin1(t.option);
		return out;
	}
	return {};
}

QStringList player_launcher::command_line(const QStringList &terminal,
                                           const QString &program,
                                           const QStringList &args) {
	QStringList out = terminal;
	out << program << args;
	return out;
}

bool player_launcher::takes_audio_beside(const QString &id) {
	return id == "mpv" || id == "vlc" || id == "mplayer" || id == "mplayer2" ||
	       id == "snurra";
}

QStringList player_launcher::arguments(const QString &id, const QString &custom,
                                        const QString &target,
                                        const QString &audio,
                                        const QString &chapters_file) {
	QStringList args;
	if (id == QLatin1String(custom_id())) {
		QStringList parts = custom.split(QRegularExpression("\\s+"),
		                                 Qt::SkipEmptyParts);
		if (!parts.isEmpty())
			parts.removeFirst();          // the program itself
		bool substituted = false;
		for (QString &a : parts) {
			if (a.contains("%U")) {
				a.replace("%U", target);
				substituted = true;
			}
		}
		if (!substituted)
			parts << target;              // no placeholder: append, as meant
		return parts;
	}
	const bool pair = !audio.isEmpty() && takes_audio_beside(id);
	if (id == "mpv") {
		args << "--force-window=yes";
		if (pair)
			args << "--audio-file=" + audio;
		// Read as ffmpeg's metadata format, measured with mpv 0.40.
		if (!chapters_file.isEmpty())
			args << "--chapters-file=" + chapters_file;
		args << target;
	} else if (id == "vlc") {
		if (pair)
			args << "--input-slave=" + audio;
		args << target;
	} else if (id == "ffplay") {
		args << "-autoexit" << target;
	} else if (id == "smplayer") {
		args << target;
	} else if (id == "snurra") {
		// Its parser is QCommandLineParser, which stops on an option it does
		// not know, so only what snurra names: no -cache. The sound beside
		// the picture and a set's tracklist are mpv's spelling, taken by
		// snurra since be4761b and 720a6cf (2026-11-20).
		if (pair)
			args << "--audio-file=" + audio;
		if (!chapters_file.isEmpty())
			args << "--chapters-file=" + chapters_file;
		args << target;
	} else {   // mplayer / mplayer2
		args << "-cache" << "8192";
		if (pair)
			args << "-audiofile" << audio;
		args << target;
	}
	return args;
}

bool player_launcher::play(const media_item &item, QString *error,
                            const QUrl &via, const QUrl &via_audio,
                            const QString &chapters_file) const {
	const player_entry *e = entry(m_selected);
	if (!e || !e->installed) {
		if (error)
			*error = "No external player selected.";
		return false;
	}

	// Always a URL, never stdin: a pipe cannot seek (sec 11.3).
	const QString target = via.isValid() ? via.toString() : item.url.toString();

#ifdef Q_OS_ANDROID
	if (e->id == QLatin1String(system_id()))
		return android_intents::open_media(QUrl(target), media_mime_for(item.url),
		                                    error);
#endif
	const QString audio = item.audio.isEmpty() ? QString()
	                    : via_audio.isValid() ? via_audio.toString()
	                                          : item.audio.toString();
	const QStringList args = arguments(e->id, m_custom, target, audio,
	                                   chapters_file);

	const bool terminal = controlled_from_terminal(e->id) ||
	                      (e->id == QLatin1String(custom_id()) && m_custom_in_terminal);
	// Without a terminal to be found it still starts: a player that plays and
	// cannot be paused is more use than one that does not play.
	const QStringList line = command_line(terminal ? resolve_terminal(m_terminal)
	                                               : QStringList(),
	                                      e->path, args);

	// Detached: a player outliving the browser is normal.
	const bool ok = QProcess::startDetached(line.first(), line.mid(1));
	if (!ok && error)
		*error = QString("Could not start %1.").arg(e->label);
	return ok;
}
