#pragma once

#include <functional>

#include "download_source.h"

#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <QUrl>

struct download_job {
	int         id = 0;
	QUrl        url;
	QString     source_id;      // which transport took it ("http", "torrent"...)
	QString     path;           // destination on disk, once the source knows it
	QList<download_file> files; // multi-file jobs; empty for single-file
	QString     node_id;        // the tree node it came from (sec 11.2), may be empty
	qint64      received = 0;
	qint64      total    = -1;  // -1 while unknown, and it may stay unknown
	QString     detail;         // source's own words: "fetching metadata"...
	QMap<QString, QString> headers;   // what this address needs sent with it
	QString     file_name;            // what to save as; empty: from the url
	qint64      chunk_size = 0;       // as `download_request::chunk_size`
	QString     chapters;             // as `download_hints::chapters`
	QString     sheet;                // as `download_hints::sheet`
	bool        known_media = false;  // as `download_hints::known_media`
	QUrl        page;                 // as `download_hints::page`
	QString     error;
	download_state status = download_state::queued;

	// Copied from the source's capabilities at enqueue time so the UI can mark
	// the row without asking what transport this is (sec 11.4).
	bool public_participation = false;

	// **A picture and its sound, fetched as two jobs and saved as one file.**
	// YouTube serves almost every quality as picture alone or sound alone, so
	// a download of either is half a programme. The picture's job names the
	// sound's and what the two become; it stays open until they are combined.
	int     sound_job   = 0;    // on a picture: the job fetching its sound
	int     picture_job = 0;    // on a sound: the picture it is fetched for
	QString combined_name;      // on a picture: the file the two become

	bool complete() const { return is_complete(status); }
	bool terminal() const { return is_terminal(status); }
};

// One queue fed by multiple sources (architecture doc sec 11.2, sec 11.4).
//
// The manager owns the queue, the destination directory, consent, and the job
// records. It does not own a transport: bytes are moved by a `download_source`,
// and the manager's job is to decide *which* source, *when* it may start, and
// what the user is told. Nothing here names HTTP or BitTorrent.
//
// Scheduling is per source rather than global, because "one at a time" is the
// right answer for HTTP and the wrong one for torrents -- a swarm that is not
// connected is not downloading. Each source declares its own concurrency.
//
// Consent is enforced here rather than in the UI. A source whose participation
// is publicly observable (sec 11.4) cannot start until consent for that source has
// been given; the job waits and `consent_required` is emitted. That makes the
// privacy obligation structural: since Hydra ships no VPN and torrents are
// deliberately made to look like every other download, the one thing that must
// not be forgettable is telling the user that this one is different.
class download_manager : public QObject {
	Q_OBJECT
public:
	explicit download_manager(QObject *parent = nullptr);

	// Sources are tried in the order added; the first that accepts wins.
	// Takes ownership.
	void add_source(download_source *source);
	QList<download_source *> sources() const { return m_sources; }
	download_source *source_by_id(const QString &id) const;
	// Which source would take this URL, or null. Lets the UI label an action
	// before committing to it, still without naming a transport.
	download_source *source_for(const QUrl &url) const;

	void set_directory(const QString &dir) { m_dir = dir; }
	QString directory() const { return m_dir; }

	// Consent to a source whose participation is publicly observable. Granting
	// it releases any job of that source waiting on it.
	void set_consent(const QString &source_id, bool granted);
	bool has_consent(const QString &source_id) const;

	// Returns the job id, or 0 if no source would take it (see `error`).
	//
	// `headers` travel with the request to whichever source takes it -- what a
	// CDN wants to see before it will serve a stream (sec 11.3).
	// `file_name`, when given, is what the file is saved as.
	// A picture-only stream and the sound to go with it: both fetched, then
	// combined by ffmpeg into `combined_name` without re-encoding, and the
	// halves removed. Returns the picture's job id, or 0 with `error`. Without
	// ffmpeg the picture is kept and the job says it has no sound.
	int enqueue_pair(const QUrl &picture, const QUrl &sound,
	                  const QString &node_id, QString *error,
	                  const QMap<QString, QString> &headers,
	                  const QString &picture_name, const QString &sound_name,
	                  const QString &combined_name,
	                  const download_hints &picture_hints = {},
	                  const download_hints &sound_hints = {});

	// The names a pair is saved under, from the name the picture would have
	// had alone: each half marked as a half, so a file left by an interrupted
	// run says what it is, and the result in a container both fit.
	struct pair_names {
		QString picture, sound, combined;
	};
	static pair_names names_for_pair(const QString &picture_name,
	                                 const QString &sound_name);

	// `hints`: what the caller knows that the address does not say.
	int enqueue(const QUrl &url, const QString &node_id, QString *error,
	             const QMap<QString, QString> &headers = {},
	             const QString &file_name = QString(),
	             const download_hints &hints = {});

	// Register a job whose transport is *already* running.
	//
	// enqueue() schedules: it picks a source, waits for a slot and calls
	// start(). A media capture (sec 11.6) is the other shape -- the page drives the
	// transfer and the manager only tracks it -- so there is nothing to schedule
	// and start() would have nothing to do. Everything after this point is
	// identical: the source reports through progressed()/finished() exactly as
	// any other, and the downloads window cannot tell the difference.
	//
	// Concurrency and consent are deliberately not applied. Nothing is being
	// queued, and the user began this by pressing the control that started it.
	int adopt(download_source *source, const QUrl &url, const QString &node_id,
	          const QUrl &page = QUrl());
	void cancel(int id);
	void pause(int id);
	void unpause(int id);
	// Fetch one of a job's files or leave it, where its source can. False and
	// nothing done for the last one wanted: a job with none is one to cancel.
	bool want_file(int id, const QString &file, bool on);
	// Drop a finished, failed or cancelled job from the list. Refuses a job
	// still going -- a running download must not vanish from view. Returns
	// whether a job was removed.
	bool forget(int id);

	// Drop every finished, failed or cancelled job at once, leaving anything
	// still going. Returns how many were removed -- and persists and signals
	// only when that is non-zero, so clearing an already-clean list is silent.
	int forget_finished();

	// Keep the downloads across a restart, finished or not (holder,
	// 2026-12-15: a hang lost a queue "and I don't know how to find them
	// again"). The list is in memory; this writes every row to a small file
	// and reads them back. Set the path once and the manager saves itself
	// whenever a job is added, moves between waiting, paused and finished, or
	// is removed. A job that was waiting or under way comes back waiting, and
	// continues from what is on disk; one the user paused comes back paused;
	// one no source can start again comes back failed, with its page.
	// Never persisted: the credentials among its headers (Cookie,
	// Authorization), which the profile holds and a file of downloads must
	// not.
	void set_history_path(const QString &path) { m_history_path = path; }
	// Reports whether the write landed. It used to return void with
	// `commit()`'s answer discarded, so a history that could not be written
	// looked exactly like one that was.
	bool save_history(const QString &path) const;
	// False when the file is there and could not be read or did not parse.
	// An absent file is an ordinary first run and answers true. The caller is
	// expected to stop writing to a file it could not read: a damaged history
	// read as an empty one is overwritten by the next finished download, and
	// the rows that were in it are gone.
	bool load_history(const QString &path);

	const QList<download_job> &jobs() const { return m_jobs; }

	// **A file already saved, given what it is.** The tags and tracklist in
	// `chapters` (ffmetadata) go into `path` the way a download's file gets
	// them: a copy beside it, put in its place, the original kept where that
	// fails. For a mix saved before files carried them; `done` is called once,
	// on this object's thread, with the outcome said in a sentence.
	void describe_existing(const QString &path, const QString &chapters,
	                       std::function<void(bool ok, const QString &said)> done);

signals:
	void changed();   // any job's state or progress moved

	// The automatic write behind `set_history_path` could not be made. This
	// class has no status bar to say so with, and the manager keeps its rows
	// in memory either way -- so the shell is told, and decides.
	void save_failed();

	// A job is held because its source needs consent that has not been given.
	// The UI is expected to explain and then call set_consent().
	//
	// Emitted from inside enqueue(). A handler that opens a dialog should take
	// this on a queued connection, or enqueue() will not return until the user
	// has answered -- which turns every call site into one that must survive a
	// nested event loop.
	void consent_required(const QString &source_id, const QString &note, int job_id);

private:
	void pump();                       // start what is allowed to start
	void sweep();                      // one pass; call pump(), not this
	int  live_count(const QString &source_id) const;
	download_job *find(int id);
	void on_progress(int id, const download_progress &p);
	void on_finished(int id, bool ok, const QString &message);
	void persist_history();
	// A file of that name is already in the download directory: says so in
	// `error`. Nothing is ever saved over one.
	bool saved(const QString &file_name, QString *error) const;
	// Both halves of a pair are on disk: combine them. Either failed: say so.
	void settle_pair(int picture_id);
	// A finished file with a tracklist: write it in as chapters.
	void add_chapters(int id);
	// The job's file is final: leave its tracklist files beside it, and say so.
	void write_sheet(download_job *j);
	// The chapters beside `path`, for ffmpeg to read; empty if not written.
	static QString write_chapters(const QString &path, const QString &chapters);

	QList<download_source *> m_sources;
	QList<download_job>      m_jobs;
	QSet<int>                m_live;      // handed to a source, not yet finished
	QSet<QString>            m_consented;
	int     m_next_id = 1;
	QString m_history_path;
	bool    m_pumping    = false;
	bool    m_pump_again = false;
	// **A terminal state reached inside `sweep()` still has to be written.**
	// Four of the five transitions into a terminal state call
	// `persist_history` directly; the fifth is a source refusing to start,
	// which happens inside the sweep loop, so writing there would write once
	// per refusal. Flagged instead and written once by `pump()`, which
	// already coalesces re-entrant sweeps for the same reason.
	bool    m_history_dirty = false;
	QString m_dir;
};
