#pragma once

#include <QByteArray>
#include <QList>
#include <QMap>
#include <QNetworkCookie>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QUrl>

class QProcess;
#include <QTimer>

// One playable rendition yt-dlp reported.
struct media_format {
	QString format_id;
	QUrl    url;
	QString ext;
	QString protocol;      // "https", "m3u8_native", "http_dash_segments"...
	QString note;
	int     height   = 0;
	qint64  filesize = -1;   // -1 when unknown
	double  abr      = 0;    // the sound's bitrate in kbit/s, 0 when unknown
	QString vcodec;          // "avc1.64002A", "vp09.00.41.08", "av01.0.09M.08"
	QString acodec;          // "opus", "mp4a.40.2"
	double  fps      = 0;
	bool    has_video = true;
	bool    has_audio = true;
	QMap<QString, QString> headers;   // what the CDN expects to see (sec 11.3)
	// The range size yt-dlp itself fetches it in, 0 for one request: YouTube
	// throttles an open-ended request to a crawl.
	qint64  chunk_size = 0;
};

struct resolved_media {
	bool    ok = false;
	QString error;
	QString title;
	QString extractor;
	QUrl    webpage_url;
	// yt-dlp's whole answer, for `media_evidence`: comments, chapters and
	// the description are read from it there rather than copied here.
	QByteArray json;
	// What a file is named from. Any may be empty: a site reports what it
	// has, and the name is built from whatever arrived.
	QString id;            // the site's own id: a YouTube video id
	QString artist;        // music metadata, where the site has it
	QString track;
	QString uploader;      // otherwise who put it up
	QString channel;
	qint64  timestamp = -1;   // upload time, seconds since the epoch, UTC
	QString upload_date;      // YYYYMMDD, when only the day is known
	QList<media_format> formats;
};

// Asks yt-dlp what the video on a page actually is (architecture doc sec 11.5).
//
// This is the *first* thing to try, before anything cleverer. Where yt-dlp
// supports a site it yields a real URL, and a URL is the best possible outcome
// because everything downstream already works with one: the external player,
// the download manager's Range resume, the local proxy's context injection.
// The Media Source tap (sec 11.6) and generated extractors (sec 11.5) are for the
// long tail this cannot reach -- measured: it does not support every site, and
// says so plainly rather than guessing.
//
// yt-dlp is a Python program, so it is run as a subprocess rather than linked.
// Two ways it can be present, preferred in this order:
//
//   1. `yt-dlp` on PATH -- the user's own, kept current by their package
//      manager, which is the point of preferring it.
//   2. the vendored `third_party/yt-dlp` submodule under the system python3 --
//      pinned, always there after a recursive clone, but only as current as
//      the submodule pointer.
//
// With neither, available() is false and the feature is simply absent; nothing
// else degrades.
class ytdlp_resolver : public QObject {
	Q_OBJECT
public:
	explicit ytdlp_resolver(QObject *parent = nullptr);
	~ytdlp_resolver() override;

	// Re-probe. Cheap; call at startup and when settings change.
	void refresh();
	// Where a vendored copy may be, in the order they are tried.
	static QStringList vendored_dirs();
	bool available() const { return !m_program.isEmpty(); }

	// One line for a settings page or a status bar: what was found, and where.
	QString description() const;
	// The version that will run, "2026.07.04", or empty when not known.
	QString version() const { return m_version; }
	// How many days old a yt-dlp version is, by the date it is named for;
	// -1 when it is not a date. yt-dlp is versioned by release date, and
	// YouTube breaks old releases often enough that the age is the first
	// thing to look at when one fails.
	static int age_days(const QString &version);

	// What the Media dialog says when a lookup failed: `error` is yt-dlp's
	// own, `copy` says which yt-dlp ran, `age` is age_days of its version.
	static QString failure_note(const QString &error, const QString &copy, int age);

	// Asynchronous: exactly one of resolved() / failed() follows.
	//
	// `login`: the site's cookies from a signed-in session, for a page refused
	// to a guest -- only ever on the person's say-so, since a site may act
	// against the account (project.md, #youtube-bot-check). They reach yt-dlp
	// in a file of its own, readable by this user alone and gone when it ends:
	// its arguments are anybody's to read.
	//
	// **A guest refused as a bot is asked about once more**, after a few
	// seconds, as a new guest: YouTube refused about half of them for the same
	// videos (measured 2026-12-16). With a login there is no second try.
	void resolve(const QUrl &page_url, const QList<QNetworkCookie> &login = {});
	// Whether an answer is a site's bot check: "Sign in to confirm you're
	// not a bot".
	static bool is_bot_check(const QString &error);
	// Whether the last failure was one.
	bool refused_as_bot() const { return m_refused_as_bot; }
	// yt-dlp's answer without the session's cookies, which it writes into
	// each format: the answer is kept and shown to a model.
	static QByteArray without_cookies(const QByteArray &json);
	void cancel();
	bool busy() const;

	// --- pure, and separately testable -----------------------------------
	// Parses `--dump-single-json` output. Handles a playlist by taking its
	// first entry, because a watch page that yields a playlist is nearly
	// always one video plus related items.
	static resolved_media parse(const QByteArray &json);

	// **The file a download of this is saved as**, asked for by the holder
	// on 2026-10-10:
	//
	//     <upload time>_<name>_-_<track>_[<id>].<ext>
	//
	// The time is the upload's, as ISO 8601 basic in UTC --
	// `20091025T060958Z`, or `20091025` when only the day is known -- so a
	// folder of them sorts by when they were published and the time holds
	// no `_` of its own. The name is the artist where the site says it is
	// music, else the uploader or channel; the track is the track title,
	// else the video title. Whitespace becomes `_`, which is what the
	// holder's `_-_` is; only what a filesystem refuses is removed, so a
	// name in any script survives. Parts that are missing are left out
	// with their separators, and an over-long name is shortened in the
	// track, the part a person needs least to tell two files apart.
	static QString file_name_for(const resolved_media &m, const QString &ext);
	// **The one sound-only format to list**, as an index into `formats`, or
	// -1 for none. Sound is always wanted at its best, so offering six of it
	// was six rows to read past -- the holder, 2026-10-22; picture keeps its
	// choices, since a smaller one is often what is wanted. Highest bitrate,
	// a direct file over a manifest at the same rate, then the larger file.
	static int best_sound_format(const QList<media_format> &formats);

	// **One picture is offered several times over.** YouTube gives every size
	// in five versions -- H.264 and VP9 each as a file and as a stream, and
	// AV1 as a file -- and listing them flat read as five copies of one
	// thing. The holder, 2026-10-22: one row per size, the others folded
	// under it. These name a format and pick which leads.
	//
	// The size and rate it is a version of: "1080p60", "480p".
	static QString picture_group(const media_format &f);
	// The codec as a person knows it: "H.264", "VP9", "AV1", "H.265".
	static QString codec_name(const QString &vcodec);
	// The same for sound: "Opus", "AAC", "Vorbis", "MP3"; empty when unknown.
	static QString audio_codec_name(const QString &acodec);
	// Which format of each group leads, as indexes into `formats`. **The
	// most compatible, by the holder's choice**: a file over a stream, then
	// H.264, VP9, AV1 -- H.264 plays everywhere and joins M4A sound without
	// converting, and it is also what Save took before there were groups.
	static QSet<int> picture_leads(const QList<media_format> &formats);
	// The same, with the name and track given -- by a checked reading of
	// the evidence, which knows better than the fields alone.
	static QString file_name_for(const resolved_media &m, const QString &ext,
	                             const QString &name, const QString &track);


	// The rendition to prefer, or a default-constructed one if there is none.
	//
	// Progressive HTTP wins over a manifest even at lower resolution: it needs
	// no assembly, resumes with a Range request, and every player takes it.
	// A manifest is only chosen when nothing progressive carries both streams.
	static media_format best(const resolved_media &m);

signals:
	void resolved(const resolved_media &m);
	void failed(const QString &error);

private:
	QString  m_program;      // resolved absolute path
	QStringList m_prefix;    // e.g. {"-m", "yt_dlp"} when running vendored
	QString  m_origin;       // "PATH" or the vendored directory, for description()
	// Why nothing was found, when nothing was. Empty unless the answer is
	// something other than "neither the submodule nor PATH has it" -- see
	// description(), which used to name a cause it had not tested.
	QString  m_why;
	QString  m_version;
	QPointer<QProcess> m_proc;
	void start_attempt();
	void fail_with(const QString &reason);
	QUrl                  m_page;
	QList<QNetworkCookie> m_login;
	int                   m_attempt = 0;
	bool                  m_refused_as_bot = false;
	QTimer               *m_retry = nullptr;     // the wait before the second try
	// **A bound on a process this program starts, inside the program.** yt-dlp
	// is given `--socket-timeout`, which bounds its network reads and nothing
	// else: a stuck extractor, a DNS wait or a build that stops for input never
	// reaches `finished`, so neither `resolved` nor `failed` is emitted. The
	// shell's "Asking yt-dlp about ..." has no timeout of its own -- deliberately,
	// because an answer replaces it -- so a request that never ends leaves that
	// sentence on the status bar for good, and `busy()` stays true, which makes
	// every later attempt answer "Still looking..." for the rest of the session.
	// One wedged process therefore takes the feature with it.
	QTimer            *m_watchdog = nullptr;
};
