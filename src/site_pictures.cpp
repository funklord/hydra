#include "site_pictures.h"

#include <QImageReader>
#include <QBuffer>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QTimer>
#include <algorithm>
#include <QNetworkAccessManager>
#include <QNetworkDiskCache>
#include <QNetworkReply>
#include <QNetworkRequest>

site_pictures::site_pictures(const QString &cache_dir, QObject *parent)
  : QObject(parent), m_net(new QNetworkAccessManager(this)), m_images(k_memory_max) {
	m_net->setTransferTimeout(30000);   // a bound on silence; Qt sets none
	if (!cache_dir.isEmpty()) {
		// The pictures got another way, kept as files with an index of
		// their addresses (put): the network's own cache keeps only what it
		// fetched itself.
		m_kept_dir = cache_dir + QStringLiteral("/kept");
		QDir().mkpath(m_kept_dir);
		QFile f(m_kept_dir + QStringLiteral("/index.json"));
		if (f.size() < (8 << 20) && f.open(QIODevice::ReadOnly)) {
			const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
			for (auto it = o.begin(); it != o.end() && m_kept.size() < k_kept_max; ++it)
				m_kept.insert(it.key().left(2000), qint64(it.value().toDouble()));
		}
		m_index_save = new QTimer(this);
		m_index_save->setSingleShot(true);
		m_index_save->setInterval(2000);
		connect(m_index_save, &QTimer::timeout, this, &site_pictures::save_index);
		auto *disk = new QNetworkDiskCache(m_net);
		disk->setCacheDirectory(cache_dir);
		disk->setMaximumCacheSize(k_disk_max);
		m_net->setCache(disk);
	}
	// No cookie jar of the person's: a picture's address is signed by the
	// site and needs none, and nothing of the account goes with the ask.
	m_net->setRedirectPolicy(QNetworkRequest::NoLessSafeRedirectPolicy);
}

site_pictures::~site_pictures() {
	if (m_index_save && m_index_save->isActive())
		save_index();
}

QImage site_pictures::get(const QUrl &url) {
	if (!url.isValid() || url.isEmpty())
		return {};
	const QString key = url.toString();
	if (const QImage *have = m_images.object(key))
		return *have;
	// Kept on disk: used at once, and asked for again once stale.
	if (m_kept.contains(key)) {
		QImage kept(kept_path(key));
		if (!kept.isNull()) {
			m_images.insert(key, new QImage(kept), int(qMin<qint64>(kept.sizeInBytes(), k_memory_max)));
			if (stale(key) && !m_asked.contains(key) && (!m_fetchable || m_fetchable(url))) {
				m_asked.insert(key);
				m_queue << url;
				pump();
			}
			return kept;
		}
		m_kept.remove(key);
	}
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
	keep(url.toString(), image);
	emit arrived(url);
}

QString site_pictures::kept_path(const QString &key) const {
	return m_kept_dir + QLatin1Char('/') +
	       QString::fromLatin1(QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha1).toHex()) +
	       QStringLiteral(".png");
}

bool site_pictures::stale(const QString &key) const {
	return QDateTime::currentSecsSinceEpoch() - m_kept.value(key) > k_stale_secs;
}

void site_pictures::keep(const QString &key, const QImage &image) {
	if (m_kept_dir.isEmpty() || key.size() > 2000)
		return;
	// The oldest let go past the bound, its file with it.
	if (!m_kept.contains(key) && m_kept.size() >= k_kept_max) {
		auto oldest = std::min_element(m_kept.begin(), m_kept.end());
		QFile::remove(kept_path(oldest.key()));
		m_kept.erase(oldest);
	}
	QSaveFile f(kept_path(key));
	if (!f.open(QIODevice::WriteOnly) || !image.save(&f, "PNG") || !f.commit())
		return;
	m_kept.insert(key, QDateTime::currentSecsSinceEpoch());
	m_index_save->start();
}

void site_pictures::save_index() {
	if (m_kept_dir.isEmpty())
		return;
	QJsonObject o;
	for (auto it = m_kept.constBegin(); it != m_kept.constEnd(); ++it)
		o.insert(it.key(), double(it.value()));
	QSaveFile f(m_kept_dir + QStringLiteral("/index.json"));
	if (f.open(QIODevice::WriteOnly)) {
		f.write(QJsonDocument(o).toJson(QJsonDocument::Compact));
		f.commit();
	}
}

QStringList site_pictures::kept_fresh(int max) const {
	QList<QPair<qint64, QString>> fresh;
	for (auto it = m_kept.constBegin(); it != m_kept.constEnd(); ++it)
		if (!stale(it.key()))
			fresh.append({ it.value(), it.key() });
	std::sort(fresh.begin(), fresh.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
	QStringList out;
	for (const auto &f : fresh) {
		if (out.size() >= max)
			break;
		out << f.second;
	}
	return out;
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
		// A kept one that could not be fetched again stays in use.
		if (!m_kept.contains(key))
			m_failed.insert(key);
	} else {
		const int cost = int(qMin<qint64>(image.sizeInBytes(), k_memory_max));
		m_images.insert(key, new QImage(image), cost);
		if (m_kept.contains(key))
			keep(key, image);   // fetched again once stale: kept afresh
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
