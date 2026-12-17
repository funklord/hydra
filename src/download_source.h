#pragma once

#include <QObject>
#include <QString>
#include <QList>
#include <QMap>
#include <QStringList>
#include <QUrl>

// The transport seam for downloads (architecture doc sec 11.4).
//
// sec 11.2 already describes the manager as "one queue fed by multiple sources".
// Until now that was a description of where jobs *came from* while a single
// hard-wired QNetworkAccessManager moved the bytes. This interface makes it a
// description of how they *move*: the manager owns the queue, the destination
// directory, consent and the job records, and a source owns the bytes.
//
// It exists because BitTorrent is a first-class download source (sec 11.4) rather
// than a side feature, and a torrent is a badly-behaved guest in a model built
// for HTTP: it has no size until metadata resolves, writes several files at
// once, completes out of order, keeps running after it is "done", and is
// publicly observable in a way a GET is not. Every one of those is represented
// here rather than special-cased later. The same seam carries the Android
// handoff shape (sec 19.6), where the transport is another application entirely.
//
// The rule that keeps this honest: nothing above this interface may name a
// transport. If the manager or the UI has to ask "is this a torrent?", the
// abstraction has failed and the answer belongs in `source_capabilities`.

// Where a job is in its life. Wider than HTTP needs, deliberately.
//
// `resolving` is the magnet-link gap -- the job exists and is working but has no
// size, no file list and no name yet. `seeding` is the opposite end: every byte
// has arrived and the file is usable, but the source has not let go. Both are
// states an HTTP download simply never enters, and both are real enough to a
// user watching a list that pretending otherwise would show a stalled row or a
// finished one that keeps using the network.
enum class download_state {
	queued,      // accepted, waiting for a slot
	resolving,   // working, but size/name/files not known yet
	running,     // transferring
	paused,      // stopped by the user, resumable
	seeding,     // complete and usable, source still active
	done,        // complete, source has let go
	failed,
	cancelled,
};

// True once the bytes are all on disk, whether or not the source has finished
// with the job. `seeding` is complete: the file can be opened.
inline bool is_complete(download_state s) {
	return s == download_state::done || s == download_state::seeding;
}

// True when nothing further will happen without the user asking.
inline bool is_terminal(download_state s) {
	return s == download_state::done || s == download_state::failed ||
	       s == download_state::cancelled;
}

// What a source can do, so the manager and the UI never have to test for a
// specific transport to behave correctly.
struct source_capabilities {
	// Can continue a partially-transferred job across restarts.
	bool resumable = false;

	// **Can be stopped and picked up again while the browser is running**,
	// which is a different question from the one above and was being answered
	// by it.
	//
	// `http_download_source` is `resumable` -- it sends a `Range` against
	// whatever is already on disk -- and overrides neither `pause` nor
	// `unpause`. The manager and the downloads dialog both gated the Pause
	// button on `resumable`, so every direct download offered a Pause that
	// called the base class's empty body: the bytes kept arriving, the job
	// never entered `paused`, and Resume could therefore never become
	// reachable either.
	//
	// A source that overrides the two sets this. Nothing infers it, because
	// inferring it from a neighbouring capability is exactly what went wrong.
	bool pausable = false;

	// How many jobs this source runs at once. HTTP keeps the existing serial
	// behaviour (1); a torrent source is useless serialized, because a swarm
	// that is not connected is a swarm that is not downloading.
	int max_concurrent = 1;

	// Keeps working after the transfer completes. The manager must not treat
	// completion as permission to reclaim the job.
	bool seeds = false;

	// A job produces several files rather than one.
	bool multi_file = false;

	// Each of a job's files can be fetched or left: `want_file`.
	bool chooses_files = false;

	// Participation is visible to third parties. This is the sec 11.4 privacy
	// decision made structural: Hydra ships no VPN, so the obligation that
	// replaces it -- explain before the first one, mark the rows, never start
	// from a page's initiative -- has to be enforced somewhere that cannot be
	// forgotten. Making it a capability means the manager refuses to start
	// such a job without consent, rather than relying on a UI author knowing
	// that this particular transport announces the user's address to strangers.
	bool public_participation = false;

	// One line, shown when asking for that consent.
	QString participation_note;

	// The partial file is usable before the job finishes, so it can be played
	// while it downloads (sec 11.3). Not torrent-specific: an HTTP download is
	// written strictly front-to-back and is streamable for the same reason.
	bool streamable = false;
};

// One file inside a job. A bare path was enough while the list was only ever
// displayed, but choosing *which* file to play needs sizes: the feature in a
// multi-file torrent is the largest video, and a release that ships a sample
// clip first would otherwise be played instead of the film.
struct download_file {
	QString path;         // relative to the download directory
	qint64  size = -1;    // -1 when the source does not know
	bool    wanted = true;   // fetched; see `source_capabilities::chooses_files`
};

struct download_request {
	int     id = 0;
	QUrl    url;
	QString directory;   // where to write; the source chooses names within it
	QString node_id;     // the tree node it came from (sec 11.2), may be empty

	// What this particular address needs sent with it. A CDN commonly refuses
	// a stream URL fetched without the Referer, User-Agent or cookies the page
	// carried (sec 11.3), and a learned extractor (sec 11.5) names them for exactly
	// that reason. Empty for an ordinary download, which needs none of it.
	//
	// A source applies what it can and ignores the rest; nothing here is a
	// promise that a given transport has headers at all.
	QMap<QString, QString> headers;

	// The name to save as, when the caller knows one; a single file name,
	// and the source still keeps it inside `directory`. Empty: the source
	// names it from the url, as before.
	QString file_name;

	// Fetch in ranges of this many bytes, one after another; 0 for one
	// request. yt-dlp names it per stream (`http_chunk_size`), because
	// YouTube throttles a single open-ended request to about 32 KB/s and
	// answers a 10 MB range in a second -- measured 2026-10-11.
	qint64 chunk_size = 0;
};

// What the caller knows about an address that its shape does not say.
struct download_hints {
	// Something that knows said this is a file, not a page: yt-dlp naming a
	// media file, or on Android a server answering with an attachment and a
	// person choosing Save. Sources are asked `accepts_known_media` rather
	// than judging the address by its shape, which `/file?id=7` fails.
	bool   known_media = false;
	qint64 chunk_size  = 0;   // as `download_request::chunk_size`
	// A tracklist to write into the saved file as chapters, in ffmpeg's
	// metadata format (`media_remux::ffmetadata`); empty for none.
	QString chapters;
	// A second job for an address already being fetched. The same address
	// twice is otherwise one download; "Both, as two files" fetches a sound
	// once alone and once for its picture, and wants both.
	bool    separate = false;
	// What to leave beside the file (`media_sheet`, as JSON); empty for nothing.
	QString sheet;
	// The page it was found on, kept with the job so a download whose
	// address has expired can be found again after a restart; empty when
	// it came from nowhere in particular.
	QUrl    page;
};

// A source's report on a job. Fields left at their defaults mean "unchanged",
// except `state`, which is always meaningful.
struct download_progress {
	qint64      received = 0;
	qint64      total    = -1;   // -1 while unknown, and it may stay unknown
	QString     path;            // primary file, or the directory if multi-file
	QList<download_file> files;  // multi-file jobs only
	QString     detail;          // "fetching metadata", "seeding to 4 peers"...
	download_state state = download_state::running;
};

class download_source : public QObject {
	Q_OBJECT
public:
	explicit download_source(QObject *parent = nullptr) : QObject(parent) {}

	// Stable identifier used in job records and consent storage: "http",
	// "torrent", "handoff". Not shown to users.
	virtual QString id() const = 0;
	virtual QString display_name() const = 0;
	virtual source_capabilities capabilities() const = 0;

	// Can this source take this URL? On false, `why_not` may be set to a
	// user-facing reason. The reason lives here rather than in the manager
	// because the knowledge does: only the HTTP source knows that saving an
	// HLS manifest would write the playlist text and call it a video.
	virtual bool accepts(const QUrl &url, QString *why_not = nullptr) const = 0;

	// The same, for an address something authoritative -- yt-dlp -- has said
	// is a media file. Its shape need not look like one: YouTube's are
	// `/videoplayback?...`, which `accepts` refuses by shape, and every
	// Download button on a yt-dlp row was disabled for it.
	virtual bool accepts_known_media(const QUrl &url,
	                                 QString *why_not = nullptr) const {
		return accepts(url, why_not);
	}

	// **A claim by the name a download arrived with**, which the manager asks
	// before anything else -- the server's Content-Disposition, or a name made
	// from its content type. A torrent served from `/download.php?id=1` is
	// `ubuntu.iso.torrent` by name and nothing by address, and the http source
	// would otherwise take it first and save it. False is "no claim", not a
	// refusal: the ordinary questions follow.
	virtual bool claims_name(const QUrl &url, const QString &file_name) const {
		Q_UNUSED(url)
		Q_UNUSED(file_name)
		return false;
	}

	// Begin. Returns false and sets `error` if the job could not be started at
	// all; anything that fails later is reported through finished().
	virtual bool start(const download_request &req, QString *error) = 0;

	virtual void cancel(int id) = 0;

	// Optional. A source that does not override these is one whose jobs cannot
	// be paused, which the manager learns from `pausable` rather than by
	// calling and watching nothing happen.
	//
	// **That used to say `resumable`**, whose own comment two dozen lines up
	// says it is about surviving a *restart*. One flag was answering two
	// questions and a source that could do the one and not the other offered
	// a button that did nothing.
	virtual void pause(int id) { Q_UNUSED(id) }
	virtual void unpause(int id) { Q_UNUSED(id) }

	// Ask the source to fetch the front of the file first, so playback can
	// start before the job finishes. A source that already transfers in order
	// has nothing to do and ignores it.
	// `file` is one of the job's `files` entries, or empty for a single-file
	// job. Named explicitly rather than remembered, so two callers cannot
	// silently disagree about which file the answer below refers to.
	// **Fetch one file of a job, or leave it** (project.md #torrent-files).
	// What is there of it already stays. Reported back as `wanted` on the
	// job's files.
	virtual void want_file(int id, const QString &file, bool on) {
		Q_UNUSED(id)
		Q_UNUSED(file)
		Q_UNUSED(on)
	}

	virtual void prioritize_streaming(int id, const QString &file, bool on) {
		Q_UNUSED(id) Q_UNUSED(file) Q_UNUSED(on)
	}

	// Bytes at the *start* of the job's primary file that are genuinely on disk
	// and readable, or -1 to mean "the file's own size is the truth".
	//
	// This exists because a file's size is not always a statement about what is
	// in it. A source that appends can use the size and does (-1). A torrent
	// allocates its files sparse and full-size from the outset, so the size is
	// available immediately while most of the content is holes that read as
	// **zeros** -- handing that to a player would produce silence or garbage
	// rather than an honest short read.
	virtual qint64 contiguous_bytes(int id, const QString &file) const {
		Q_UNUSED(id) Q_UNUSED(file)
		return -1;
	}

signals:
	// Any movement, including state changes. Sources may emit this freely; the
	// manager coalesces into its own changed() signal.
	void progressed(int id, const download_progress &p);

	// The source has let go of the job entirely -- for a seeding source this is
	// well after the bytes arrived. Terminal: no further signals for this id.
	void finished(int id, bool ok, const QString &message);
};
