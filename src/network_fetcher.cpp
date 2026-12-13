#include "network_fetcher.h"

#include <QEventLoop>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QThread>
#include <QTimer>

// Lives on the worker thread, and owns the only QNetworkAccessManager here.
// A QNAM belongs to the thread that created it, which is the reason this is a
// separate object rather than a lambda.
class network_fetcher::worker : public QObject {
	Q_OBJECT
public:
	explicit worker(stream_context ctx) : m_ctx(std::move(ctx)) {}

public slots:
	fetch_result run(const QUrl &url, qint64 max_bytes, int timeout_ms) {
		if (!m_net) {
			m_net = new QNetworkAccessManager(this);
			m_net->setTransferTimeout(60000);   // a bound on silence; Qt sets none
		}

		fetch_result out;
		QNetworkRequest req(url);
		req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
		                  QNetworkRequest::NoLessSafeRedirectPolicy);
		// See stream_probe: a request with no Accept header is treated as a bot
		// by at least one CDN, which answers with an HTML page rather than the
		// thing asked for. The helper tier fetches the same kinds of address, so
		// it wants the same header.
		req.setRawHeader("Accept", "*/*");
		if (max_bytes > 0)
			req.setRawHeader("Range", QByteArray("bytes=0-") +
			                            QByteArray::number(max_bytes - 1));
		if (!m_ctx.referer.isEmpty())
			req.setRawHeader("Referer", m_ctx.referer.toUtf8());
		if (!m_ctx.user_agent.isEmpty())
			req.setRawHeader("User-Agent", m_ctx.user_agent.toUtf8());
		// **`cookies` only, and never `cookies_for`.** This builds requests on
		// the fetcher's own thread and the resolver reads a cookie jar that
		// lives on the UI thread's side, so asking from here would be a data
		// race -- see `stream_context::cookies_for`. What that costs is stated
		// rather than hidden: a helper fetch carries no cookies unless a
		// learned extractor named them, so a manifest behind a session cookie
		// is a site the pure tier cannot open. The alternative was sending the
		// page's cookies to whatever host a generated script asked for, which
		// is every third party the page happened to request.
		if (!m_ctx.cookies.isEmpty())
			req.setRawHeader("Cookie", m_ctx.cookies.toUtf8());
		for (auto it = m_ctx.extra.cbegin(); it != m_ctx.extra.cend(); ++it)
			req.setRawHeader(it.key().toUtf8(), it.value().toUtf8());

		QNetworkReply *reply = m_net->get(req);

		// Nested, but on this thread, where there is nothing to re-enter: no
		// widgets, no user input, and no script. On the calling thread the same
		// loop would deliver paint and input events in the middle of a running
		// extractor.
		QEventLoop loop;
		QTimer deadline;
		deadline.setSingleShot(true);
		bool timed_out = false;
		QObject::connect(&deadline, &QTimer::timeout, &loop, [&] {
			timed_out = true;
			reply->abort();
			loop.quit();
		});
		QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
		// **Stop once the cap is in hand.** A server that ignores Range sends
		// the whole body, and the cap below used to be applied only after
		// `finished` -- so all of it was held first, and a body with no end
		// was held until the deadline, at whatever rate the server could send.
		bool full = false;
		const auto check_full = [&] {
			if (max_bytes > 0 && reply->bytesAvailable() >= max_bytes) {
				full = true;
				loop.quit();
			}
		};
		QObject::connect(reply, &QNetworkReply::readyRead, &loop, check_full);
		deadline.start(timeout_ms > 0 ? timeout_ms : 10000);
		loop.exec();
		deadline.stop();

		out.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
		if (timed_out) {
			out.error = QString("timed out after %1 ms").arg(timeout_ms);
		} else if (reply->error() != QNetworkReply::NoError && out.status == 0) {
			out.error = reply->errorString();
		} else {
			out.reached = true;
			out.content_type =
			  reply->header(QNetworkRequest::ContentTypeHeader)
			      .toString().section(';', 0, 0).trimmed();
			// A server that ignores Range sends the whole body, so the cap is
			// applied here as well as asked for.
			out.body = max_bytes > 0 ? reply->read(max_bytes) : reply->readAll();
		}
		if (full)
			reply->abort();
		reply->deleteLater();
		return out;
	}

private:
	stream_context m_ctx;
	QNetworkAccessManager *m_net = nullptr;
};

network_fetcher::network_fetcher(stream_context ctx, QObject *parent)
  : QObject(parent) {
	qRegisterMetaType<fetch_result>("fetch_result");
	m_thread = new QThread;
	m_thread->setObjectName("hydra-helper-fetch");
	m_worker = new worker(std::move(ctx));
	m_worker->moveToThread(m_thread);
	QObject::connect(m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
	m_thread->start();
}

network_fetcher::~network_fetcher() {
	if (!m_thread)
		return;
	m_thread->quit();
	m_thread->wait();
	delete m_thread;
}

fetch_result network_fetcher::fetch(const QUrl &url, qint64 max_bytes,
                                     int timeout_ms) {
	fetch_result out;
	if (!m_worker || !m_thread) {
		out.error = "the fetcher is not running";
		return out;
	}
	// Blocking across a thread to itself is a deadlock, and a deadlock inside a
	// review dialog looks exactly like a hang. Refuse instead.
	if (QThread::currentThread() == m_thread) {
		out.error = "refusing to fetch from the fetcher's own thread";
		return out;
	}
	QMetaObject::invokeMethod(m_worker, "run", Qt::BlockingQueuedConnection,
	                           Q_RETURN_ARG(fetch_result, out),
	                           Q_ARG(QUrl, url), Q_ARG(qint64, max_bytes),
	                           Q_ARG(int, timeout_ms));
	return out;
}

helper_fetcher network_fetcher::as_function() {
	return [this](const QUrl &u, qint64 cap, int ms) { return fetch(u, cap, ms); };
}

#include "network_fetcher.moc"
