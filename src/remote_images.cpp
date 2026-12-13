#include "remote_images.h"

#include <QImage>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>

remote_images::remote_images(QObject *parent) : QObject(parent) {
	m_cache.setMaxCost(k_cache_kib);
}

bool remote_images::allowed(const QUrl &url) const {
	const QString host = url.host().toLower();
	if (url.scheme() == QLatin1String("https") &&
	    (host == QLatin1String("fbcdn.net") || host.endsWith(QLatin1String(".fbcdn.net"))))
		return true;
	return url.scheme() == QLatin1String("http") && m_test_hosts.contains(host);
}

QPixmap remote_images::get(const QUrl &url) {
	const QString key = url.toString();
	if (QPixmap *have = m_cache.object(key))
		return *have;
	if (key.isEmpty() || m_pending.contains(key) || m_failed.contains(key))
		return QPixmap();
	if (!allowed(url)) {
		++m_refused;
		m_failed.insert(key);
		return QPixmap();
	}
	m_pending.insert(key);
	m_queue << url;
	pump();
	return QPixmap();
}

void remote_images::pump() {
	while (m_running < k_parallel && !m_queue.isEmpty()) {
		const QUrl url = m_queue.takeFirst();
		if (!m_net) {
			m_net = new QNetworkAccessManager(this);
			m_net->setTransferTimeout(30000);   // a bound on silence; Qt sets none
		}
		QNetworkRequest req(url);
		req.setTransferTimeout(20000);
		req.setMaximumRedirectsAllowed(2);
		// A redirect stays on https; where it lands is checked again below.
		req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
		                 QNetworkRequest::NoLessSafeRedirectPolicy);
		if (!m_user_agent.isEmpty())
			req.setHeader(QNetworkRequest::UserAgentHeader, m_user_agent);
		req.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
		req.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
		req.setAttribute(QNetworkRequest::CacheSaveControlAttribute, false);
		QNetworkReply *reply = m_net->get(req);
		++m_running;
		connect(reply, &QNetworkReply::downloadProgress, reply, [reply](qint64 got, qint64 total) {
			if (got > k_bytes_max || total > k_bytes_max)
				reply->abort();
		});
		connect(reply, &QNetworkReply::finished, this, [this, reply, url] {
			reply->deleteLater();
			--m_running;
			const QString key = url.toString();
			m_pending.remove(key);
			QImage image;
			if (reply->error() == QNetworkReply::NoError && allowed(reply->url()))
				image.loadFromData(reply->read(k_bytes_max));
			if (image.isNull()) {
				m_failed.insert(key);
			} else {
				// Kept at most screen-sized, so one picture cannot be larger
				// than the cache -- one that was would be dropped on arrival
				// and asked for again at every repaint.
				if (image.width() > k_side_max || image.height() > k_side_max)
					image = image.scaled(k_side_max, k_side_max, Qt::KeepAspectRatio,
					                     Qt::SmoothTransformation);
				++m_fetched;
				const int kib = qMax(1, int(qint64(image.sizeInBytes()) >> 10));
				if (m_cache.insert(key, new QPixmap(QPixmap::fromImage(image)), kib))
					emit ready(url);
				else
					m_failed.insert(key);
			}
			pump();
		});
	}
}
