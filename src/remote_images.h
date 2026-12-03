#pragma once

#include <QCache>
#include <QHash>
#include <QObject>
#include <QPixmap>
#include <QSet>
#include <QStringList>
#include <QUrl>

class QNetworkAccessManager;

// The pictures a site app shows -- a feed story's photos, a video's still, a
// link's picture -- fetched by Qt, not by a page (project.md,
// #site-app-feed-whole).
//
// **Only from Facebook's picture servers, `*.fbcdn.net`, over https.** The
// addresses come from the page's data, which is the site's to write: a
// fetcher that took any address would let a story make this browser ask
// any server for anything, with no page around it and nothing filtering
// it. The picture servers' addresses are signed and need no cookie, so
// none is sent, and nothing is written to disk.
//
// **Bounded three ways**: at most four fetches at once, a picture of more
// than 12 MB is abandoned, and what has arrived is kept decoded in memory up
// to 96 MB, the least recently drawn going first. A picture that failed is
// not asked for again this session.
class remote_images : public QObject {
	Q_OBJECT
public:
	explicit remote_images(QObject *parent = nullptr);

	// The picture if it has arrived; otherwise a null pixmap, and the fetch
	// is started (once). `ready` says when it arrives.
	QPixmap get(const QUrl &url);
	bool failed(const QUrl &url) const { return m_failed.contains(url.toString()); }

	bool allowed(const QUrl &url) const;
	// The header the engine sends, so a picture is asked for as the page
	// would have.
	void set_user_agent(const QString &ua) { m_user_agent = ua; }
	// For a suite, whose pictures come from 127.0.0.1 over http.
	void allow_test_host(const QString &host) { m_test_hosts << host; }

	int fetched() const { return m_fetched; }
	int refused() const { return m_refused; }

	static constexpr int k_parallel = 4;
	static constexpr qint64 k_bytes_max = 12 << 20;
	static constexpr int k_cache_kib = 96 << 10;
	static constexpr int k_side_max = 2048;

signals:
	void ready(const QUrl &url);

private:
	void pump();

	QNetworkAccessManager *m_net = nullptr;
	QCache<QString, QPixmap> m_cache;
	QSet<QString> m_pending, m_failed;
	QList<QUrl> m_queue;
	int m_running = 0, m_fetched = 0, m_refused = 0;
	QString m_user_agent;
	QStringList m_test_hosts;
};
