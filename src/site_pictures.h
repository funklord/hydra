#pragma once

#include <QCache>
#include <QHash>
#include <QImage>
#include <QObject>
#include <QSet>
#include <QUrl>
#include <functional>

class QNetworkAccessManager;
class QNetworkReply;

// **The pictures a site app draws beside its words** (project.md,
// #messenger-pictures): people's pictures, stickers, a conversation's
// background. The hidden page is kept from loading images (its diet), so
// the addresses it shows are fetched here, once each, by Hydra itself: no
// cookie is sent, only addresses a site app allowed are asked for, a reply
// past k_max_bytes or that is not a picture is dropped, and a few are
// fetched at a time. Kept in a disk cache of bounded size, as a browser
// keeps them, and decoded ones in memory, bounded too.
class site_pictures : public QObject {
	Q_OBJECT
public:
	// `cache_dir` empty: memory only (a suite).
	explicit site_pictures(const QString &cache_dir = {}, QObject *parent = nullptr);

	// The picture at `url` if it has arrived; otherwise a null image, and it
	// is asked for unless it already failed or is on its way.
	QImage get(const QUrl &url);
	// A picture got another way -- the page fetched it with its own
	// session -- kept as if it had been fetched here.
	void put(const QUrl &url, const QImage &image);
	// Which addresses this may ask the network for; the rest wait for put.
	// All, until set.
	void set_fetchable(const std::function<bool(const QUrl &)> &fetchable) { m_fetchable = fetchable; }

	// Where the window keeps them, and Clear browsing data's half: every
	// file in that directory, by name, and nothing outside it.
	static QString disk_dir();
	static void forget_disk(const QString &dir);
	// How many have been asked of the network, for a suite.
	int fetched() const { return m_fetched; }

	static constexpr qint64 k_max_bytes = 4 << 20;
	static constexpr int k_parallel = 4;
	static constexpr qint64 k_disk_max = 64ll << 20;
	static constexpr int k_memory_max = 48 << 20;   // decoded bytes

signals:
	void arrived(const QUrl &url);

private:
	void pump();
	void done(QNetworkReply *reply);

	QNetworkAccessManager *m_net = nullptr;
	QCache<QString, QImage> m_images;
	QList<QUrl> m_queue;
	QSet<QString> m_asked;     // queued or on its way
	QSet<QString> m_failed;
	int m_running = 0;
	std::function<bool(const QUrl &)> m_fetchable;
	int m_fetched = 0;
};
