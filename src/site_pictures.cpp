#include "site_pictures.h"

#include <QImageReader>
#include <QBuffer>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QNetworkAccessManager>
#include <QNetworkDiskCache>
#include <QNetworkReply>
#include <QNetworkRequest>

site_pictures::site_pictures(const QString &cache_dir, QObject *parent)
  : QObject(parent), m_net(new QNetworkAccessManager(this)), m_images(k_memory_max) {
	if (!cache_dir.isEmpty()) {
		auto *disk = new QNetworkDiskCache(m_net);
		disk->setCacheDirectory(cache_dir);
		disk->setMaximumCacheSize(k_disk_max);
		m_net->setCache(disk);
	}
	// No cookie jar of the person's: a picture's address is signed by the
	// site and needs none, and nothing of the account goes with the ask.
	m_net->setRedirectPolicy(QNetworkRequest::NoLessSafeRedirectPolicy);
}

QImage site_pictures::get(const QUrl &url) {
	if (!url.isValid() || url.isEmpty())
		return {};
	const QString key = url.toString();
	if (const QImage *have = m_images.object(key))
		return *have;
	if (m_asked.contains(key) || m_failed.contains(key) || (m_fetchable && !m_fetchable(url)))
		return {};
	m_asked.insert(key);
	m_queue << url;
	pump();
	return {};
}

void site_pictures::put(const QUrl &url, const QImage &image) {
	if (image.isNull())
		return;
	const int cost = int(qMin<qint64>(image.sizeInBytes(), k_memory_max));
	m_images.insert(url.toString(), new QImage(image), cost);
	emit arrived(url);
}

void site_pictures::pump() {
	while (m_running < k_parallel && !m_queue.isEmpty()) {
		QNetworkRequest req(m_queue.takeFirst());
		req.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::PreferCache);
		req.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
		req.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
		req.setTransferTimeout(30000);
		QNetworkReply *reply = m_net->get(req);
		++m_running;
		++m_fetched;
		connect(reply, &QNetworkReply::downloadProgress, reply, [reply](qint64 got, qint64) {
			if (got > k_max_bytes)
				reply->abort();
		});
		connect(reply, &QNetworkReply::finished, this, [this, reply] { done(reply); });
	}
}

void site_pictures::done(QNetworkReply *reply) {
	reply->deleteLater();
	--m_running;
	const QUrl url = reply->request().url();
	const QString key = url.toString();
	m_asked.remove(key);
	QImage image;
	if (reply->error() == QNetworkReply::NoError) {
		const QByteArray bytes = reply->read(k_max_bytes + 1);
		if (bytes.size() <= k_max_bytes) {
			QBuffer buf;
			buf.setData(bytes);
			QImageReader reader(&buf);
			// A picture's own claim of its size is believed only this far.
			if (reader.size().isValid() && reader.size().width() * qint64(reader.size().height()) <= 4096ll * 4096)
				image = reader.read();
		}
	}
	if (image.isNull()) {
		m_failed.insert(key);
	} else {
		const int cost = int(qMin<qint64>(image.sizeInBytes(), k_memory_max));
		m_images.insert(key, new QImage(image), cost);
		emit arrived(url);
	}
	pump();
}

QString site_pictures::disk_dir() {
	const QString base = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
	return base.isEmpty() ? QString() : base + QStringLiteral("/site-pictures");
}

void site_pictures::forget_disk(const QString &dir) {
	// Only a directory named site-pictures: a mistaken empty path must not
	// become the cache root, or the home directory.
	if (dir.isEmpty() || QFileInfo(dir).fileName() != QLatin1String("site-pictures"))
		return;
	QDirIterator it(dir, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
	while (it.hasNext())
		QFile::remove(it.next());
}
