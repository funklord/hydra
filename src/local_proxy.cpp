#include "local_proxy.h"
#include "download_route.h"

#include <memory>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRandomGenerator>
#include <QTcpServer>
#include <QTcpSocket>
#include <QFile>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QPointer>
#include <QDir>
#include <QFileInfo>

namespace {

QByteArray status_line(int code) {
	const char *reason = "OK";
	switch (code) {
		case 200: reason = "OK"; break;
		case 206: reason = "Partial Content"; break;
		case 302: reason = "Found"; break;
		case 403: reason = "Forbidden"; break;
		case 404: reason = "Not Found"; break;
		case 416: reason = "Range Not Satisfiable"; break;
		case 502: reason = "Bad Gateway"; break;
		default:  reason = "Status"; break;
	}
	return "HTTP/1.1 " + QByteArray::number(code) + " " + reason + "\r\n";
}

void send_simple(QTcpSocket *sock, int code, const QByteArray &body) {
	sock->write(status_line(code));
	sock->write("Content-Type: text/plain\r\n");
	sock->write("Content-Length: " + QByteArray::number(body.size()) + "\r\n");
	sock->write("Connection: close\r\n\r\n");
	sock->write(body);
	sock->disconnectFromHost();
}

// Header lookup in the raw request head, case-insensitively.
QByteArray header_of(const QByteArray &head, const char *name) {
	const QList<QByteArray> lines = head.split('\n');
	const QByteArray want = QByteArray(name).toLower() + ":";
	for (const QByteArray &raw : lines) {
		const QByteArray line = raw.trimmed();
		if (line.toLower().startsWith(want))
			return line.mid(want.size()).trimmed();
	}
	return {};
}

}  // namespace

local_proxy::local_proxy(QObject *parent) : QObject(parent) {
	m_net = new QNetworkAccessManager(this);
	// A bound on silence, set on the manager so no request is without one.
	// Long: a paused player stops reading, its buffer fills, and the
	// upstream is silent for as long as the pause lasts.
	m_net->setTransferTimeout(300000);
}

local_proxy::~local_proxy() {
	stop();
}

bool local_proxy::start(quint16 port) {
	if (m_server && m_server->isListening())
		return true;
	if (!m_server) {
		m_server = new QTcpServer(this);
		connect(m_server, &QTcpServer::newConnection, this, &local_proxy::on_connection);
	}
	// Loopback only: this must never be reachable from the network.
	if (!m_server->listen(QHostAddress::LocalHost, port)) {
		// The consequence belongs with the condition it follows from. It used
		// to be appended by the one handler, which meant every other reason
		// this signal might ever fire would carry a sentence about Watch.
		emit failed("Could not start the local proxy: " + m_server->errorString() +
		             " Watch will hand the address straight to the player.");
		return false;
	}
	return true;
}

void local_proxy::stop() {
	if (m_server)
		m_server->close();
	m_published.clear();
}

bool local_proxy::listening() const {
	return m_server && m_server->isListening();
}

quint16 local_proxy::port() const {
	return m_server ? m_server->serverPort() : 0;
}

QUrl local_proxy::publish(const QUrl &upstream, const stream_context &ctx,
                          qint64 chunk) {
	if (!listening())
		return {};
	// 128 bits of unguessable token: the port is easy to find, the path is not.
	QByteArray raw(16, Qt::Uninitialized);
	QRandomGenerator::system()->generate(raw.begin(), raw.end());
	const QString token = QString::fromLatin1(raw.toHex());

	// Named rather than brace-initialised: `entry` has grown to eight members
	// with defaults, and `entry{upstream, ctx}` leaves six to be filled in
	// silently by position. That is correct today and is one reordered member
	// away from not being.
	entry e;
	e.upstream = upstream;
	e.ctx      = ctx;
	e.chunk    = chunk;
	// **Not resolved here, and that is a correction.** This did cache the
	// header at publish time, for the upstream -- which is right until the
	// fetch redirects, when the cached value is a cookie for the host before
	// the hop and `fetch_upstream` would send it to the host after. The test
	// that counts who is asked per hop is what found it. Asking lives in one
	// place now, `fetch_upstream`, which is the only code that knows which url
	// is about to be requested.
	m_published.insert(token, e);

	QUrl local;
	local.setScheme("http");
	local.setHost("127.0.0.1");
	local.setPort(port());
	// Keep the upstream file extension: players sniff it to pick a demuxer.
	QString suffix;
	const int dot = upstream.path().lastIndexOf('.');
	if (dot >= 0)
		suffix = upstream.path().mid(dot);
	local.setPath("/s/" + token + suffix);
	return local;
}

QUrl local_proxy::publish_file(const QString &path, const QString &content_type,
                                available_length avail, expected_length total) {
	if (!listening())
		return {};
	QByteArray raw(16, Qt::Uninitialized);
	QRandomGenerator::system()->generate(raw.begin(), raw.end());
	const QString token = QString::fromLatin1(raw.toHex());

	entry e;
	e.local_path   = path;
	e.content_type = content_type;
	e.avail        = std::move(avail);
	e.expected     = std::move(total);
	m_published.insert(token, e);

	QUrl local;
	local.setScheme("http");
	local.setHost("127.0.0.1");
	local.setPort(port());
	// Players pick their demuxer from the extension, so it has to be the real
	// one. This was hardcoded to .ts back when the only published file was
	// assembled MPEG-TS; serving a torrent's .mkv under a .ts name told the
	// player the wrong container before it had read a byte.
	const QString ext = QFileInfo(path).suffix();
	local.setPath("/s/" + token + (ext.isEmpty() ? QString(".ts")
	                                             : "." + ext.toLower()));
	return local;
}

void local_proxy::serve_file(QTcpSocket *client, const entry &e,
                              const QByteArray &head, bool head_only) {
	// Weak, and at function scope because the guard after the loop needs it
	// too: a raw pointer is not null after the object it names is deleted, so
	// `if (client)` there would test nothing at all.
	QPointer<QTcpSocket> alive(client);

	QFile f(e.local_path);
	if (!f.open(QIODevice::ReadOnly)) {
		send_simple(client, 404, "not available yet");
		return;
	}
	// Whatever has landed so far. A live capture grows between requests, which
	// is exactly what makes seeking backwards through it work.
	//
	// For a sparsely-allocated file the size is already the final one while the
	// content is still arriving, so the publisher's own answer wins where it
	// has one -- otherwise every read past the real data returns zeros and the
	// player renders them rather than waiting.
	auto readable_now = [&]() -> qint64 {
		qint64 n = QFileInfo(e.local_path).size();
		if (e.avail) {
			const qint64 usable = e.avail();
			if (usable >= 0)
				n = qMin(n, usable);
		}
		return qMax<qint64>(0, n);
	};

	// `size` is what we promise; `readable_now()` is what exists yet. They are
	// the same for a finished file and differ for one still arriving, and it is
	// that gap the request is held across.
	qint64 size = readable_now();
	if (e.expected) {
		const qint64 eventual = e.expected();
		if (eventual > size)
			size = eventual;
	}
	if (size <= 0) {
		send_simple(client, 503, "not enough downloaded yet");
		return;
	}

	qint64 start = 0, end = size - 1;
	bool partial = false;
	const QByteArray range = header_of(head, "Range");
	if (range.startsWith("bytes=")) {
		// **The first range of a multipart request, and nothing guessed.**
		// `toLongLong()` answers 0 for a value it cannot read and says so only
		// through an `ok` flag, which nothing here passed it -- so
		// `bytes=0-99,200-299` read its end as `99,200-299`, got 0, and served
		// **one byte** under `Content-Range: bytes 0-0/...`, which is a lie a
		// player has no way to catch. `bytes=abc-def` did the same, and
		// `bytes=100-nonsense` came out as 100..0 and answered 416 for a range
		// that was perfectly satisfiable.
		//
		// Answering a multipart range with its first part is allowed; a
		// syntactically invalid one is ignored, which RFC 7233 requires and is
		// also the only honest option -- the whole file, as if the header had
		// not been sent.
		QByteArray spec = range.mid(6).trimmed();
		const int comma = spec.indexOf(',');
		if (comma >= 0)
			spec = spec.left(comma).trimmed();
		const int dash = spec.indexOf('-');
		if (dash >= 0) {
			const QByteArray a = spec.left(dash).trimmed();
			const QByteArray b = spec.mid(dash + 1).trimmed();
			bool a_ok = true, b_ok = true;
			const qint64 from = a.isEmpty() ? 0 : a.toLongLong(&a_ok);
			const qint64 to   = b.isEmpty() ? 0 : b.toLongLong(&b_ok);
			// **And no negative number**: `b` can carry one ("bytes=--5"),
			// and a suffix of the most negative qint64 made `size - to` a
			// signed overflow. Unreadable, so ignored, like the junk above.
			if (a_ok && b_ok && from >= 0 && to >= 0 && !(a.isEmpty() && b.isEmpty())) {
				if (!a.isEmpty()) {
					start = from;
					if (!b.isEmpty())
						end = qMin<qint64>(to, size - 1);
				} else {
					start = qMax<qint64>(0, size - to);   // suffix range
				}
				partial = true;
			}
		}
	}
	if (start >= size || start > end) {
		client->write(status_line(416));
		client->write("Content-Range: bytes */" + QByteArray::number(size) + "\r\n");
		client->write("Connection: close\r\n\r\n");
		client->disconnectFromHost();
		return;
	}

	const qint64 length = end - start + 1;
	client->write(status_line(partial ? 206 : 200));
	client->write("Content-Type: " + e.content_type.toUtf8() + "\r\n");
	client->write("Accept-Ranges: bytes\r\n");
	client->write("Content-Length: " + QByteArray::number(length) + "\r\n");
	if (partial)
		client->write("Content-Range: bytes " + QByteArray::number(start) + "-" +
		               QByteArray::number(end) + "/" + QByteArray::number(size) + "\r\n");
	client->write("Connection: close\r\n\r\n");

	if (!head_only) {
		// Feed from the file, waiting when the reader catches up with whatever
		// is still arriving rather than closing on it. Closing is what makes a
		// player report the stream as truncated when it was merely ahead.
		//
		// The wait pumps the event loop, and that is not optional: the bytes
		// being waited for arrive through libtorrent's alert timer and Qt's own
		// sockets, so a wait that blocks the loop is a wait for data that can
		// never come -- it would deadlock rather than stall.
		static constexpr int k_stall_ms = 30000;   // no growth for this long: give up
		qint64 pos  = start;
		qint64 left = length;
		qint64 seen = readable_now();
		QElapsedTimer idle;
		idle.start();

		// **A hazard by construction, and it did fire.** `on_connection` wires `disconnected` to `deleteLater()`,
		// and both waits below run the event loop -- so the socket this frame
		// holds by raw pointer is owned by a slot that can delete it while
		// the loop is pumping. The next `state()`, `write()` or
		// `waitForBytesWritten()` would then read freed memory.
		//
		// **What was measured, so nobody re-derives it.** A standalone
		// reproduction of this wiring -- a client aborting from a readyRead
		// handler -- destroys the socket under the loop every run. The same
		// scenario driven through this class does NOT: a guard instrumented
		// to report never fired, because `serve_file` runs at a deeper event
		// loop level than that probe and Qt delivers a deferred delete only
		// when the level permits. So the hazard is real and its reachability
		// through this path needed a loop deeper than this one, which that
		// probe did not have. `test_assembly` has it now.
		//
		// Held weakly, and that alone was not enough: see `on_connection`,
		// which is why nothing of the socket's is above this frame any more.
		while (left > 0 && alive &&
		        client->state() == QAbstractSocket::ConnectedState) {
			const qint64 have = readable_now();
			if (have > seen) {          // progress: the clock starts again
				seen = have;
				idle.restart();
			}
			if (pos >= have) {
				if (idle.elapsed() > k_stall_ms)
					break;              // genuinely stalled, not merely behind
				QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents,
				                                 50);
				if (!alive)
					return;
				continue;
			}

			f.seek(pos);
			const QByteArray chunk =
			  f.read(qMin<qint64>(qMin<qint64>(left, 64 * 1024), have - pos));
			if (chunk.isEmpty()) {
				QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents,
				                                 50);
				if (!alive)
					return;
				continue;
			}
			client->write(chunk);
			client->waitForBytesWritten(3000);
			if (!alive)
				return;
			pos  += chunk.size();
			left -= chunk.size();
		}
	}
	// Weakly, for the reason above: the loop may have outlived the socket.
	if (alive)
		client->disconnectFromHost();
}

void local_proxy::unpublish_all() {
	m_published.clear();
}

void local_proxy::on_connection() {
	while (QTcpSocket *client = m_server->nextPendingConnection()) {
		connect(client, &QTcpSocket::disconnected, this, [this, client] {
			m_incoming.remove(client);
			client->deleteLater();
		});
		connect(client, &QTcpSocket::readyRead, this, [this, client] {
			QByteArray &buf = m_incoming[client];
			buf += client->readAll();

			// Headers first. A GET arrives complete in one read; a POST body
			// does not, so nothing can be answered until both the header block
			// and the declared length are in hand.
			const int end = buf.indexOf("\r\n\r\n");
			if (end < 0) {
				if (buf.size() > 16 * 1024) {
					send_simple(client, 431, "headers too large");
					m_incoming.remove(client);
				}
				return;
			}
			const QByteArray head = buf.left(end + 4);
			const qint64 len = header_of(head, "Content-Length").toLongLong();
			// One capture chunk is a media segment, not a file upload. A
			// declared length far beyond that is a mistake or an attack, and
			// either way must not be buffered.
			if (len < 0 || len > 32 * 1024 * 1024) {
				send_simple(client, 413, "too large");
				m_incoming.remove(client);
				return;
			}
			if (buf.size() - (end + 4) < len)
				return;                       // still arriving

			const QByteArray body = buf.mid(end + 4, int(len));
			m_incoming.remove(client);
			// **Never from inside this signal.** `serve_file` runs the event loop
			// for as long as a stream lasts, and this frame is the socket's own
			// `readyRead`. A player that leaves while something deeper is running
			// has the socket deleted under it, and the weak pointer in `serve_file`
			// protects only `serve_file`: Qt, on the way back out of here, goes on
			// to emit `channelReadyRead` on the freed object. Queued, nothing of
			// the socket's is on the stack when the stream runs.
			QPointer<QTcpSocket> alive(client);
			QMetaObject::invokeMethod(this, [this, alive, head, body] {
				if (alive)
					serve(alive, head, body);
			}, Qt::QueuedConnection);
		});
	}
}


// --- capture ---------------------------------------------------------------

QUrl local_proxy::open_capture(const QString &path) {
	if (!listening())
		return {};
	QDir().mkpath(QFileInfo(path).absolutePath());
	// Truncate: a capture is a fresh recording, and appending to whatever was
	// there before would silently splice two unrelated streams together.
	QFile f(path);
	if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
		return {};
	f.close();

	QByteArray raw(16, Qt::Uninitialized);
	QRandomGenerator::system()->generate(raw.begin(), raw.end());
	const QString token = QString::fromLatin1(raw.toHex());

	entry e;
	e.local_path = path;
	e.capture    = true;
	m_published.insert(token, e);

	QUrl local;
	local.setScheme("http");
	local.setHost("127.0.0.1");
	local.setPort(port());
	local.setPath("/c/" + token);
	return local;
}

void local_proxy::close_capture(const QUrl &url) {
	const QString token = url.path().section('/', 2, 2);
	m_published.remove(token);
}

qint64 local_proxy::captured_bytes(const QUrl &url) const {
	const QString token = url.path().section('/', 2, 2);
	return m_published.value(token).received;
}

void local_proxy::accept_capture(QTcpSocket *client, const QString &token,
                                  const QByteArray &body) {
	// **`operator[]` default-inserts, and that is safe here because `serve`
	// has already refused an unknown token with a 404.** Said rather than left
	// true-and-unwritten: this is a page-reachable endpoint, so a reader
	// meeting a default-inserting lookup here has to go and check -- and an
	// unstated precondition is indistinguishable from one nobody thought of.
	// Without that guard a page could grow this hash by posting to invented
	// tokens, and each new entry would report a write failure for a path that
	// is empty.
	entry &e = m_published[token];
	if (!body.isEmpty()) {
		QFile f(e.local_path);
		// **Opening is not the only way this fails, and the other way credited
		// the bytes anyway.** `write` was called for its side effect and
		// `received` advanced by what the page sent rather than by what reached
		// the disk, so a write that failed part-way -- a full disk, a quota, a
		// removable volume pulled out mid-capture -- kept `received` moving.
		// That is precisely the signal the branch below depends on: the reason
		// an unwritable directory is reported here is that otherwise `received`
		// stops and the watchdog blames the page. Crediting unwritten bytes
		// removes the one symptom either of them has.
		//
		// `close()` is where a buffered short write surfaces, which is
		// `http_download_source::teardown`'s reason for flushing at the one
		// point that can answer; here the file is opened and closed per POST,
		// so the close IS that point.
		bool wrote = false;
		QString why;
		if (f.open(QIODevice::WriteOnly | QIODevice::Append)) {
			const qint64 put     = f.write(body);
			// `close()` returns void, so the flush is what reports; the error
			// state survives the close, and both are read.
			const bool   flushed = f.flush();
			f.close();
			wrote = (put == body.size()) && flushed &&
			         f.error() == QFileDevice::NoError;
			if (wrote)
				e.received += put;
			else
				why = f.errorString();
		} else {
			why = f.errorString();
		}
		if (!wrote && !e.write_failed) {
			// **Reported, because the symptom names the wrong culprit.** The
			// bytes are dropped and `received` stops moving, and the window's
			// watchdog then says "the page has stopped feeding its player" --
			// which blames the page for a directory the browser cannot write.
			// Nothing else in the path can tell the two apart.
			e.write_failed = true;
			emit failed("Could not write the captured stream to " +
			             e.local_path + " (" + why + "). The page "
			             "is still sending; the bytes are being dropped.");
		}
	}
	// 204 and close: the page is not waiting on anything from us, and keeping
	// the socket would just accumulate connections for the length of a film.
	client->write(status_line(204));
	client->write("Access-Control-Allow-Origin: *\r\n");
	client->write("Connection: close\r\n\r\n");
	client->disconnectFromHost();
}

void local_proxy::serve(QTcpSocket *client, const QByteArray &head,
                         const QByteArray &body) {
	const QByteArray request_line = head.left(head.indexOf('\n')).trimmed();
	const QList<QByteArray> parts = request_line.split(' ');
	if (parts.size() < 2) {
		send_simple(client, 400, "bad request");
		return;
	}
	const QByteArray method = parts.at(0);
	const QString    path   = QString::fromLatin1(parts.at(1));

	// Only published tokens are served. This is what keeps the proxy from
	// being usable as a general forward proxy by anything that finds the port.
	QString token = path.section('/', 2, 2);
	const int dot = token.indexOf('.');
	if (dot >= 0)
		token = token.left(dot);
	if (!m_published.contains(token)) {
		send_simple(client, 404, "not published");
		return;
	}
	const entry e = m_published.value(token);
	if (e.capture) {
		if (method != "POST") {
			send_simple(client, 405, "capture accepts POST only");
			return;
		}
		accept_capture(client, token, body);
		return;
	}
	if (method != "GET" && method != "HEAD") {
		send_simple(client, 405, "method not allowed");
		return;
	}

	if (!e.local_path.isEmpty()) {
		serve_file(client, e, head, method == "HEAD");
		return;
	}

	if (e.chunk > 0 && method == "GET") {
		fetch_chunked(client, e, head);
		return;
	}
	fetch_upstream(client, e, e.upstream, head, 0);
}

namespace {

// **Moves what upstream has sent to the player, while the player keeps up.**
// Stops at `backlog` unsent; the reply's own buffer is capped too, so Qt
// stops reading the network until this drains it, and the player's reading
// is what pulls the stream. Returns the bytes moved.
qint64 drain(QNetworkReply *reply, QTcpSocket *client, qint64 backlog) {
	qint64 moved = 0;
	while (client->state() == QAbstractSocket::ConnectedState &&
	       client->bytesToWrite() < backlog && reply->bytesAvailable() > 0) {
		const QByteArray part = reply->read(256 * 1024);
		if (part.isEmpty())
			break;
		client->write(part);
		moved += part.size();
	}
	return moved;
}

constexpr qint64 k_reply_buffer = 1024 * 1024;

}  // namespace

struct local_proxy::chunked_fetch {
	entry  e;
	QUrl   url;              // where the current range is asked: upstream, or a hop
	qint64 pos   = 0;        // the next byte to ask for
	qint64 last  = -1;       // the last byte the player asked for; -1 to the end
	qint64 whole = -1;       // the stream's size, from the first Content-Range
	bool   ranged      = false;  // the player sent a Range
	bool   headed      = false;  // the status line has gone to the player
	bool   passthrough = false;  // upstream ignored the Range: relayed as one
	int    hops        = 0;

	// The last byte this response covers: what the player asked for, within
	// the stream; -1 while neither is known.
	qint64 end() const {
		if (last >= 0 && whole > 0)
			return qMin(last, whole - 1);
		return whole > 0 ? whole - 1 : last;
	}
};

QNetworkRequest local_proxy::request_for(const entry &e, const QUrl &url) const {
	QNetworkRequest req(url);
	if (!e.ctx.referer.isEmpty())
		req.setRawHeader("Referer", e.ctx.referer.toUtf8());
	if (!e.ctx.user_agent.isEmpty())
		req.setRawHeader("User-Agent", e.ctx.user_agent.toUtf8());
	const QString ck = (e.ctx.cookies.isEmpty() && e.ctx.cookies_for)
	                     ? e.ctx.cookies_for(url) : e.ctx.cookies;
	if (!ck.isEmpty())
		req.setRawHeader("Cookie", ck.toUtf8());
	for (auto it = e.ctx.extra.cbegin(); it != e.ctx.extra.cend(); ++it) {
		if (it.key().isEmpty() || it.value().isEmpty())
			continue;
		req.setRawHeader(it.key().toUtf8(), it.value().toUtf8());
	}
	// Each hop is followed here, so the cookie is asked for the host it goes
	// to -- the reason `fetch_upstream` follows them itself.
	req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
	                 QNetworkRequest::ManualRedirectPolicy);
	return req;
}

void local_proxy::fetch_chunked(QTcpSocket *client, const entry &e,
                                const QByteArray &head) {
	auto st = std::make_shared<chunked_fetch>();
	st->e   = e;
	st->url = e.upstream;
	// "bytes=N-" and "bytes=N-M"; a suffix range ("bytes=-N") needs the size
	// first, and goes the single-request way.
	const QByteArray range = header_of(head, "Range");
	if (!range.isEmpty()) {
		const QByteArray spec = range.mid(range.indexOf('=') + 1).trimmed();
		const int dash = spec.indexOf('-');
		bool ok = dash > 0;
		const qint64 from = ok ? spec.left(dash).toLongLong(&ok) : 0;
		bool has_end = false;
		const qint64 to = spec.mid(dash + 1).toLongLong(&has_end);
		// **Numbers the chunk arithmetic can carry, or the single-request
		// way.** `pos + chunk - 1` is computed for every range, and a start
		// of 2^63-1 made it a signed overflow; no stream is 2^62 bytes long,
		// so past that, and an end before the start, the request goes as the
		// player wrote it and the server answers it.
		constexpr qint64 k_largest = qint64(1) << 62;
		if (!ok || spec.contains(',') || from < 0 || from > k_largest ||
		    (has_end && (to < from || to > k_largest))) {
			fetch_upstream(client, e, e.upstream, head, 0);
			return;
		}
		st->ranged = true;
		st->pos    = from;
		st->last = has_end ? to : -1;
	}
	next_range(client, st);
}

void local_proxy::next_range(QTcpSocket *client, std::shared_ptr<chunked_fetch> st) {
	static constexpr int k_max_hops = 5;
	if (client->state() != QAbstractSocket::ConnectedState)
		return;
	qint64 to = st->pos + st->e.chunk - 1;
	if (st->end() >= 0)
		to = qMin(to, st->end());

	QNetworkRequest req = request_for(st->e, st->url);
	req.setRawHeader("Range", "bytes=" + QByteArray::number(st->pos) + '-' +
	                          QByteArray::number(to));
	download_route::shared().apply(m_net);
	QNetworkReply *reply = m_net->get(req);
	reply->setReadBufferSize(k_reply_buffer);
	auto moved      = std::make_shared<qint64>(0);
	auto redirected = std::make_shared<bool>(false);

	connect(reply, &QNetworkReply::metaDataChanged, client,
	         [this, reply, client, st, redirected] {
		if (*redirected || client->state() != QAbstractSocket::ConnectedState)
			return;
		const int code =
		  reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
		if (code == 301 || code == 302 || code == 303 || code == 307 || code == 308) {
			*redirected = true;
			const QByteArray where = reply->rawHeader("Location");
			const QUrl hop = where.isEmpty()
			                   ? QUrl() : st->url.resolved(QUrl::fromEncoded(where.trimmed()));
			reply->abort();
			if (!hop.isValid() || hop.scheme().isEmpty() || ++st->hops > k_max_hops) {
				if (!st->headed)
					send_simple(client, 502, "upstream redirected unusably");
				else
					client->disconnectFromHost();
				return;
			}
			// The same range at the hop. Later ranges ask the original
			// address again: a signed stream's hop may not outlive the range.
			const QUrl original = st->url;
			st->url = hop;
			next_range(client, st);
			st->url = original;
			return;
		}
		st->hops = 0;   // a range answered: the next one may hop as far again
		if (st->headed)
			return;
		if (code == 206) {
			const QByteArray cr = reply->rawHeader("Content-Range");
			const int slash = cr.lastIndexOf('/');
			bool ok = false;
			const qint64 whole = slash >= 0 ? cr.mid(slash + 1).trimmed().toLongLong(&ok)
			                                : -1;
			if (ok && whole > 0)
				st->whole = whole;
		} else if (code == 200) {
			st->passthrough = true;   // the whole body, from the start
		} else {
			*redirected = true;       // nothing of this reply goes to the player
			reply->abort();
			send_simple(client, 502, "upstream answered " + QByteArray::number(code));
			return;
		}
		st->headed = true;
		const bool partial = st->ranged && !st->passthrough;
		client->write(status_line(partial ? 206 : 200));
		const QByteArray type = reply->rawHeader("Content-Type");
		if (!type.isEmpty())
			client->write("Content-Type: " + type + "\r\n");
		if (st->passthrough) {
			const QByteArray len = reply->rawHeader("Content-Length");
			if (!len.isEmpty())
				client->write("Content-Length: " + len + "\r\n");
		} else if (st->end() >= st->pos) {
			// The whole answer, said up front: the player sees one response
			// however many ranges it is fetched in.
			client->write("Content-Length: " +
			              QByteArray::number(st->end() - st->pos + 1) + "\r\n");
			if (partial)
				client->write("Content-Range: bytes " + QByteArray::number(st->pos) +
				              '-' + QByteArray::number(st->end()) + '/' +
				              (st->whole > 0 ? QByteArray::number(st->whole)
				                             : QByteArray("*")) + "\r\n");
		}
		client->write("Accept-Ranges: bytes\r\nConnection: close\r\n\r\n");
	});

	connect(reply, &QNetworkReply::readyRead, client, [reply, client, moved, redirected] {
		if (!*redirected)
			*moved += drain(reply, client, k_backlog);
	});
	connect(client, &QTcpSocket::bytesWritten, reply, [reply, client, moved, redirected] {
		if (!*redirected)
			*moved += drain(reply, client, k_backlog);
	});

	connect(reply, &QNetworkReply::finished, client,
	         [this, reply, client, st, moved, redirected] {
		reply->deleteLater();
		if (*redirected || client->state() != QAbstractSocket::ConnectedState)
			return;
		// What remains is at most the reply's capped buffer.
		const QByteArray rest = reply->readAll();
		client->write(rest);
		*moved += rest.size();
		if (reply->error() != QNetworkReply::NoError) {
			if (!st->headed)
				send_simple(client, 502, reply->errorString().toUtf8());
			else
				client->disconnectFromHost();
			return;
		}
		st->pos += *moved;
		// Done; or a range that brought nothing, which would be asked for
		// ever; or a size never learned, where there is no next range.
		if (st->passthrough || *moved == 0 || st->end() < 0 || st->pos > st->end()) {
			client->disconnectFromHost();
			return;
		}
		// The next range once the player has taken most of this one.
		if (client->bytesToWrite() < k_backlog) {
			next_range(client, st);
			return;
		}
		auto wait = std::make_shared<QMetaObject::Connection>();
		*wait = connect(client, &QTcpSocket::bytesWritten, this,
		                 [this, client, st, wait] {
			if (client->bytesToWrite() >= k_backlog)
				return;
			disconnect(*wait);
			next_range(client, st);
		});
	});

	// If the player goes away, stop pulling from upstream.
	connect(client, &QTcpSocket::disconnected, reply, [reply] {
		if (reply->isRunning())
			reply->abort();
	});
}

void local_proxy::fetch_upstream(QTcpSocket *client, const entry &e,
                                  const QUrl &url, const QByteArray &head,
                                  int hops) {
	// **Five, which is what browsers settle on.** A loop is the thing being
	// bounded; the number is not interesting beyond being small, and a stream
	// that needs more hops than a browser allows is not one to chase.
	static constexpr int k_max_hops = 5;

	QNetworkRequest req(url);
	// The context the CDN expects, replayed from the page that loaded it --
	// and re-asked per hop, because a redirect can land on another host and a
	// cookie belongs to the host it was set for.
	if (!e.ctx.referer.isEmpty())
		req.setRawHeader("Referer", e.ctx.referer.toUtf8());
	if (!e.ctx.user_agent.isEmpty())
		req.setRawHeader("User-Agent", e.ctx.user_agent.toUtf8());
	const QString ck = (e.ctx.cookies.isEmpty() && e.ctx.cookies_for)
	                     ? e.ctx.cookies_for(url) : e.ctx.cookies;
	if (!ck.isEmpty())
		req.setRawHeader("Cookie", ck.toUtf8());
	for (auto it = e.ctx.extra.cbegin(); it != e.ctx.extra.cend(); ++it) {
		if (it.key().isEmpty() || it.value().isEmpty())
			continue;
		req.setRawHeader(it.key().toUtf8(), it.value().toUtf8());
	}

	// Range transparency: forward the player's range verbatim so it can seek.
	const QByteArray range = header_of(head, "Range");
	if (!range.isEmpty())
		req.setRawHeader("Range", range);

	download_route::shared().apply(m_net);
	QNetworkReply *reply = m_net->get(req);

	// **Decided once, before anything is written.** A redirect has to be
	// recognised while the response is still the proxy's to swallow: once a
	// status line has gone to the player there is no taking it back.
	auto redirected = std::make_shared<bool>(false);

	connect(reply, &QNetworkReply::metaDataChanged, client,
	         [this, reply, client, e, head, hops, url, redirected] {
		if (*redirected || client->state() != QAbstractSocket::ConnectedState)
			return;
		const int code =
		  reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();

		const bool is_redirect = code == 301 || code == 302 || code == 303 ||
		                          code == 307 || code == 308;
		if (is_redirect) {
			*redirected = true;
			const QByteArray where = reply->rawHeader("Location");
			const QUrl to = where.isEmpty()
			                  ? QUrl()
			                  : url.resolved(QUrl::fromEncoded(where.trimmed()));
			reply->abort();
			// **Said, not silent.** A 30x with no usable Location, or one hop
			// too many, used to reach the player as a status it could not act
			// on. The player needs an error it can report rather than an
			// empty 302.
			if (!to.isValid() || to.scheme().isEmpty()) {
				send_simple(client, 502,
				             "upstream redirected without a usable Location");
				return;
			}
			if (hops + 1 > k_max_hops) {
				send_simple(client, 508, "upstream redirected too many times");
				return;
			}
			fetch_upstream(client, e, to, head, hops + 1);
			return;
		}

		client->write(status_line(code ? code : 200));
		// Relay the headers that make seeking work, unmodified.
		for (const char *name : {"Content-Type", "Content-Length",
			                        "Content-Range", "Accept-Ranges"}) {
			const QByteArray v = reply->rawHeader(name);
			if (!v.isEmpty())
				client->write(QByteArray(name) + ": " + v + "\r\n");
		}
		client->write("Connection: close\r\n\r\n");
	});

	// Stream rather than buffer: a video is not something to hold in memory.
	// **And only as fast as the player takes it** -- see `k_backlog`; this
	// wrote everything as it arrived, so a player whose cache was full left
	// the rest of the stream queued here.
	reply->setReadBufferSize(k_reply_buffer);
	connect(reply, &QNetworkReply::readyRead, client,
	         [reply, client, redirected] {
		if (!*redirected)
			drain(reply, client, k_backlog);
	});
	connect(client, &QTcpSocket::bytesWritten, reply, [reply, client, redirected] {
		if (!*redirected)
			drain(reply, client, k_backlog);
	});

	connect(reply, &QNetworkReply::finished, client,
	         [reply, client, redirected] {
		// **Nothing on a hop.** The next request owns the socket now, and
		// disconnecting here would close it under the response being fetched.
		if (!*redirected &&
		    client->state() == QAbstractSocket::ConnectedState) {
			client->write(reply->readAll());
			client->disconnectFromHost();
		}
		reply->deleteLater();
	});

	// If the player goes away mid-stream, stop pulling from upstream.
	connect(client, &QTcpSocket::disconnected, reply, [reply] {
		if (reply->isRunning())
			reply->abort();
	});
}
