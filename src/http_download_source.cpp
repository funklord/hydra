#include "http_download_source.h"
#include "download_route.h"
#include "media_detector.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>

namespace {
const int k_stall_ms = 60000;
}  // namespace

http_download_source::http_download_source(QObject *parent)
  : download_source(parent) {
	m_net = new QNetworkAccessManager(this);
	m_net->setTransferTimeout(60000);   // a bound on silence; Qt sets none
}

http_download_source::~http_download_source() {
	// abort() delivers finished() synchronously, which lands in the lambda in
	// wire() and calls teardown() -- which removes from m_transfers and deletes
	// the transfer. Doing that while iterating m_transfers invalidates the
	// iterator and double-frees. So empty the map first: the callbacks then
	// find nothing and return, and this loop owns every transfer outright.
	const QList<transfer *> orphans = m_transfers.values();
	m_transfers.clear();
	for (transfer *t : orphans) {
		if (t->reply) {
			t->reply->disconnect(this);
			t->reply->abort();
		}
		delete t->file;
		delete t;
	}
}

bool http_download_source::accepts(const QUrl &url, QString *why_not) const {
	const QString scheme = url.scheme().toLower();
	if (scheme != "http" && scheme != "https") {
		if (why_not)
			*why_not = "Not an HTTP address.";
		return false;
	}

	bool saveable = false;
	const media_kind kind = media_detector::classify(url, &saveable);
	if (kind == media_kind::hls || kind == media_kind::dash) {
		// Fetching a manifest would save the playlist text, not the video.
		// Refuse plainly rather than produce a file that looks like a failure.
		//
		// **And name the route that does work.** The message here said
		// "segment assembly is not implemented" and pointed at playing the
		// stream instead -- both wrong since the assembler learned DASH:
		// `stream_assembly` fetches the segments and concatenates them, and
		// the media list's Download button is how a person reaches it. This
		// source still cannot do it, which is what the refusal is for, but a
		// refusal that denies the program has the feature sends somebody away
		// from the one thing that would have worked. Two other messages making
		// the same claim were corrected when DASH was assembled (see
		// `test_settings`'s player-warning section); this was the third copy
		// and the pass missed it.
		if (why_not)
			*why_not = "A playlist is not the video, so saving this address "
			           "would store the playlist text. Try Tools ▸ Media ▸ "
			           "Find Media on This Page and press Download beside the "
			           "stream — that fetches the segments and assembles them.";
		return false;
	}
	if (!saveable) {
		if (why_not)
			*why_not = "That URL does not look like a saveable file.";
		return false;
	}
	return true;
}

bool http_download_source::accepts_known_media(const QUrl &url,
                                               QString *why_not) const {
	// Only the shape test is waived. A manifest is still the playlist text,
	// whoever vouches for it, and goes to the assembler instead.
	QString why;
	if (accepts(url, &why))
		return true;
	const QString scheme = url.scheme().toLower();
	bool ignored = false;
	const media_kind kind = media_detector::classify(url, &ignored);
	if ((scheme == "http" || scheme == "https") && kind != media_kind::hls &&
	    kind != media_kind::dash)
		return true;
	if (why_not)
		*why_not = why;
	return false;
}

bool http_download_source::start(const download_request &req, QString *error) {
	if (m_transfers.contains(req.id)) {
		if (error)
			*error = "That job is already running.";
		return false;
	}

	if (!download_route::shared().ready(error))
		return false;

	QDir().mkpath(req.directory);

	// The caller's name when it has one -- yt-dlp's metadata says far more
	// than `videoplayback` -- and the url's otherwise.
	QString name = req.file_name.isEmpty() ? QFileInfo(req.url.path()).fileName()
	                                       : req.file_name;
	if (name.isEmpty())
		name = "download";
	// Never let a remote path escape the download directory.
	name = QFileInfo(name).fileName();

	const QString path = QDir(req.directory).filePath(name);

	// **A finished file is never written to again.** Reported 2026-10-25:
	// saving the same video twice from Find Media overwrote the first copy
	// with garbage. Anything at the name was taken for a partial download,
	// so the second run asked for the bytes after its end; the server
	// answered that range with an error rather than a 206, the resume was
	// abandoned, the file emptied, and the error's body written into it.
	// So the bytes go to `<name>.part` until they are complete, and a file
	// under the name itself is something already saved -- refused, and left
	// exactly as it was.
	if (QFileInfo::exists(path)) {
		if (error)
			*error = QString("Already saved as %1; nothing was overwritten.")
			             .arg(name);
		return false;
	}

	auto *t = new transfer;
	t->id   = req.id;
	t->path = path;
	t->part = path + QStringLiteral(".part");

	t->url     = req.url;
	t->headers = req.headers;
	t->chunk   = req.chunk_size;

	// Resume: an interrupted download left its `.part`; ask for the rest.
	const QFileInfo fi(t->part);
	const qint64 have = fi.exists() ? fi.size() : 0;
	t->base = have;

	t->file = new QFile(t->part);
	if (!t->file->open(have > 0 ? (QIODevice::Append | QIODevice::WriteOnly)
	                            : (QIODevice::Truncate | QIODevice::WriteOnly))) {
		if (error)
			*error = "Cannot write " + t->part;
		delete t->file;
		delete t;
		return false;
	}

	m_transfers.insert(t->id, t);
	issue(t);

	download_progress p;
	p.state    = download_state::running;
	p.path     = t->path;
	p.received = t->base;
	emit progressed(t->id, p);
	return true;
}

void http_download_source::issue(transfer *t) {
	QNetworkRequest net_req(t->url);

	// Whatever this address needs to be served at all. Range is ours and is
	// set below, so a caller cannot overwrite the resume offset by naming it.
	for (auto it = t->headers.cbegin(); it != t->headers.cend(); ++it) {
		if (it.key().isEmpty() || it.value().isEmpty())
			continue;
		if (it.key().compare("Range", Qt::CaseInsensitive) == 0)
			continue;
		net_req.setRawHeader(it.key().toUtf8(), it.value().toUtf8());
	}

	// From whatever is on disk: a resume, or the next range of a chunked one.
	const qint64 from = t->base;
	if (t->chunk > 0)
		net_req.setRawHeader("Range", QByteArray("bytes=") + QByteArray::number(from)
		                                  + '-' + QByteArray::number(from + t->chunk - 1));
	else if (from > 0)
		net_req.setRawHeader("Range",
		                      QByteArray("bytes=") + QByteArray::number(from) + "-");

	// **A server that stops sending is a failure, not a wait.** Qt sets no
	// transfer timeout by default, so a stalled socket left the download at
	// its last percentage for ever. The bound is inactivity, restarted by
	// every byte, so a slow or long download is unaffected; nothing here
	// limits the read buffer, so a full buffer cannot be what goes quiet.
	net_req.setTransferTimeout(k_stall_ms);

	t->range_checked = false;
	t->code          = 0;
	download_route::shared().apply(m_net);
	t->reply         = m_net->get(net_req);
	wire(t);
}

void http_download_source::wire(transfer *t) {
	QNetworkReply *reply = t->reply;
	const int id = t->id;

	// Did the server actually honour the Range we asked for?
	//
	// **It does not have to, and many do not** -- a server with no Range support
	// answers 200 with the whole body, which is a correct HTTP response and a
	// disaster for a file opened in Append: the complete body lands after the
	// bytes already on disk and the result is a file of exactly twice the right
	// size, reported as 100% because the byte count is whatever is on disk.
	// Measured, on a phone, by downloading the same 195 KiB file twice and
	// watching the download list say 390.6 KiB.
	//
	// Only 206 means "the rest of it". Anything else means "all of it", so the
	// resume is abandoned and the file starts again from nothing.
	const auto honour_range = [this, reply, id] {
		transfer *t = find(id);
		if (!t || !t->file || t->range_checked)
			return;
		const int code =
		  reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
		// No headers yet, or a redirect's: Qt follows the hop, and the status
		// that answers the question is the one after it. **Reading the hop's
		// was a fault twice over**: a chunked fetch from YouTube, which
		// redirects every stream, saw 302, decided no range was coming and
		// stopped after the first 10 MB; and a resume through a redirect
		// emptied the partial file and appended the rest to nothing.
		if (!code || (code >= 300 && code < 400))
			return;
		t->range_checked = true;
		t->code          = code;
		// "bytes 0-10485759/59881660": the whole size, which a ranged reply's
		// own length does not say.
		const QByteArray range = reply->rawHeader("Content-Range");
		const int slash = range.lastIndexOf('/');
		if (code == 206 && slash >= 0) {
			bool ok = false;
			const qint64 whole = range.mid(slash + 1).trimmed().toLongLong(&ok);
			if (ok && whole > 0)
				t->whole = whole;
		}
		if (code == 206 || t->base == 0)
			return;
		t->file->seek(0);
		t->file->resize(0);
		t->base = 0;
	};

	connect(reply, &QNetworkReply::metaDataChanged, this, honour_range);

	connect(reply, &QNetworkReply::readyRead, this, [this, reply, id, honour_range] {
		transfer *t = find(id);
		if (!t || !t->file)
			return;
		// Before the first write, in case metaDataChanged never arrived.
		honour_range();
		t->file->write(reply->readAll());
		download_progress p;
		p.state    = download_state::running;
		p.path     = t->path;
		p.received = t->file->size();
		emit progressed(id, p);
	});

	connect(reply, &QNetworkReply::downloadProgress, this,
	         [this, id](qint64 got, qint64 total) {
		transfer *t = find(id);
		if (!t)
			return;
		download_progress p;
		p.state    = download_state::running;
		p.path     = t->path;
		p.received = t->file ? t->file->size() : t->base;
		// With a resumed request the server reports only the remaining bytes,
		// so add back what was already on disk.
		Q_UNUSED(got)
		p.total = t->whole > 0 ? t->whole : (total > 0) ? total + t->base : -1;
		emit progressed(id, p);
	});

	connect(reply, &QNetworkReply::finished, this, [this, reply, id, honour_range] {
		transfer *t = find(id);
		reply->deleteLater();
		if (!t)
			return;
		if (t->file) {
			honour_range();
			t->file->write(reply->readAll());
		}
		if (t->cancelled) {
			teardown(t, false, "Cancelled.");
		} else if (reply->error() != QNetworkReply::NoError) {
			// The route's sentence where it is the reason: Qt's says only
			// that a proxy failed, about a proxy nobody here has heard of.
			// Not cancelled, so a cancelled operation is the stall bound.
			QString why;
			if (download_route::shared().ready(&why))
				why = reply->error() == QNetworkReply::OperationCanceledError
				        ? QString("The server sent nothing for %1 seconds.")
				              .arg(k_stall_ms / 1000)
				        : reply->errorString();
			teardown(t, false, why);
		} else if (t->chunk > 0 && t->code == 206 && t->whole > 0 && t->file &&
		           t->file->flush() && t->file->size() < t->whole) {
			// **The next range**, unless this one brought nothing: a server
			// that answers 206 with no bytes would otherwise be asked for
			// ever.
			const qint64 had = t->base;
			t->base = t->file->size();
			if (t->base <= had)
				teardown(t, false, QString("The server stopped sending at %1 of "
				                           "%2 bytes.").arg(t->base).arg(t->whole));
			else
				issue(t);
		} else if (t->whole > 0 && t->file && t->file->flush() &&
		           t->file->size() != t->whole) {
			// A size the server stated and the file does not have is not a
			// finished download, whatever the last reply said.
			teardown(t, false, QString("Ended at %1 of %2 bytes.")
			                       .arg(t->file->size()).arg(t->whole));
		} else {
			teardown(t, true, QString());
		}
	});
}

void http_download_source::teardown(transfer *t, bool ok, const QString &message) {
	QString detail = message;
	if (t->file) {
		// **The one point that can answer whether the bytes are on disk.**
		// QFile buffers, so every `write` in the handlers above can return a
		// full count and still have written nothing; a full disk or a quota
		// surfaces at the flush. Without this a download that ran out of
		// room closed, reported `done`, and was recorded in the history as a
		// finished one -- with `received` and `total` both read back from the
		// truncated file, so they agreed and nothing downstream could tell.
		if (ok && (!t->file->flush() ||
		            t->file->error() != QFileDevice::NoError)) {
			ok = false;
			detail = t->file->errorString();
		}
		t->file->close();
		delete t->file;
		t->file = nullptr;
	}
	// Complete, so it takes its name. `rename` will not replace a file, so
	// one that turned up under the name while this ran is kept, and the
	// bytes stay in the `.part` beside it rather than being lost.
	if (ok && !QFile::rename(t->part, t->path)) {
		ok = false;
		detail = QString("Finished, but %1 could not take its name (is "
		                 "something else there?); it is kept as %2.")
		             .arg(QFileInfo(t->path).fileName(),
		                  QFileInfo(t->part).fileName());
	}
	if (ok) {
		download_progress p;
		p.state    = download_state::done;
		p.path     = t->path;
		p.received = QFileInfo(t->path).size();
		p.total    = p.received;
		emit progressed(t->id, p);
	}
	const int id = t->id;
	m_transfers.remove(id);
	delete t;
	emit finished(id, ok, detail);
}

void http_download_source::cancel(int id) {
	transfer *t = find(id);
	if (!t)
		return;
	t->cancelled = true;
	if (t->reply)
		t->reply->abort();   // finished() does the teardown
	else
		teardown(t, false, "Cancelled.");
}
