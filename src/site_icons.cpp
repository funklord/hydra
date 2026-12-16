#include "site_icons.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QLoggingCategory>
#include <QSaveFile>

namespace {
Q_LOGGING_CATEGORY(lc_icons, "hydra.site_icons")

constexpr int k_side = 32;      // a 16 pixel row, at twice the density
// A bound on the directory: some ten megabytes at the very most.
constexpr int k_most = 4000;
}  // namespace

site_icons::site_icons(const QString &dir) : m_dir(dir) {}

QString site_icons::key(const QString &host) {
	const QString h = host.toLower();
	return h.startsWith(QLatin1String("www.")) ? h.mid(4) : h;
}

// Named by a digest, so that a host is never a path.
QString site_icons::path_of(const QString &key) const {
	const QByteArray digest = QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha256).toHex().left(24);
	return QDir(m_dir).filePath(QString::fromLatin1(digest) + QStringLiteral(".png"));
}

QIcon site_icons::icon(const QString &host) const {
	const QString k = key(host);
	if (k.isEmpty())
		return QIcon();
	const auto it = m_icons.constFind(k);
	if (it != m_icons.cend())
		return *it;
	QIcon found;
	const QString path = path_of(k);
	if (QFileInfo::exists(path)) {
		const QPixmap p(path, "PNG");
		if (p.isNull())
			qCWarning(lc_icons, "the icon kept for a site cannot be read from %s; it is learned again when the site is opened",
			          qPrintable(path));
		else
			found = QIcon(p);
	}
	m_icons.insert(k, found);
	return found;
}

bool site_icons::learn(const QString &host, const QIcon &icon) {
	const QString k = key(host);
	if (k.isEmpty() || icon.isNull())
		return false;
	const QPixmap p = icon.pixmap(QSize(k_side, k_side), 1.0);
	if (p.isNull())
		return false;
	const QImage now = p.toImage().convertToFormat(QImage::Format_ARGB32);
	const QIcon before = this->icon(host);
	if (!before.isNull() &&
	    before.pixmap(QSize(k_side, k_side), 1.0).toImage().convertToFormat(QImage::Format_ARGB32) == now)
		return false;
	m_icons.insert(k, QIcon(p));

	// **The first of a run is what is kept.** A site that counts its unread
	// messages in its icon would otherwise be written at each one.
	if (m_seen.contains(k))
		return true;
	m_seen.insert(k);
	if (!QDir().mkpath(m_dir)) {
		qCWarning(lc_icons, "site icons are not kept: no directory can be made at %s", qPrintable(m_dir));
		return true;
	}
	if (before.isNull() && QDir(m_dir).entryList({ QStringLiteral("*.png") }, QDir::Files).size() >= k_most) {
		qCInfo(lc_icons, "a site's icon is shown and not kept: %d are, the most there may be", k_most);
		return true;
	}
	QSaveFile out(path_of(k));
	if (!out.open(QIODevice::WriteOnly) || !now.save(&out, "PNG") || !out.commit())
		qCWarning(lc_icons, "a site's icon could not be written to %s: %s", qPrintable(m_dir),
		          qPrintable(out.errorString()));
	return true;
}

int site_icons::clear() {
	m_icons.clear();
	m_seen.clear();
	int gone = 0;
	const QDir dir(m_dir);
	// By their own kind of name, in a directory of this class's own.
	for (const QString &name : dir.entryList({ QStringLiteral("*.png") }, QDir::Files))
		gone += QFile::remove(dir.filePath(name)) ? 1 : 0;
	qCInfo(lc_icons, "%d site icon(s) forgotten", gone);
	return gone;
}
