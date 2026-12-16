#include "private_session.h"

#include "data_dirs.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QLockFile>
#include <QLoggingCategory>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUrl>

namespace {

Q_LOGGING_CATEGORY(lc_private, "hydra.private")

const char k_prefix[]   = "hydra-private-";
const char k_open[]     = "HYDRA_PRIVATE_OPEN";
const char k_tree_dir[] = "HYDRA_PRIVATE_FROM";
bool g_active = false;

QString base() {
	return QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
}

QString lock_in(const QString &dir) { return QDir(dir).filePath(QStringLiteral("lock")); }

// `from`, a file or a directory of files, to the same name under `to`. What
// is not there is no failure: most people have written no channel rules.
bool copy_over(const QString &from, const QString &to) {
	const QFileInfo what(from);
	if (!what.exists())
		return true;
	if (!what.isDir())
		return QFile::copy(from, to);
	if (!QDir().mkpath(to))
		return false;
	QDirIterator it(from, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
	while (it.hasNext()) {
		const QString path = it.next();
		const QString at = QDir(to).filePath(QDir(from).relativeFilePath(path));
		if (!QDir().mkpath(QFileInfo(at).path()) || !QFile::copy(path, at))
			return false;
	}
	return true;
}

}  // namespace

private_session::private_session() = default;

private_session::~private_session() {
	if (m_dir.isEmpty())
		return;
	if (m_lock)
		m_lock->unlock();
	if (QDir(m_dir).removeRecursively())
		qCInfo(lc_private, "the private window is closed, and what it kept is gone");
	else
		qCWarning(lc_private, "the private window is closed, and not all it kept could be removed from %s",
		          qPrintable(m_dir));
}

bool private_session::active() { return g_active; }

QStringList private_session::carried() {
	// Not here, on purpose: the tree and the tabs' states, the histories of
	// downloads, lookups, readings and annoyances, zoom levels (kept by tab),
	// what the site apps have read, and the folds and widths of the window.
	return { QStringLiteral("policy.ini"),       QStringLiteral("site-rules.ini"),
	         QStringLiteral("filters-ai.txt"),   QStringLiteral("filters-subscribed.json"),
	         QStringLiteral("filters-subscribed.json.offered"),
	         QStringLiteral("filters-subscribed"), QStringLiteral("channel-rules.ini") };
}

bool private_session::begin(const QString &app_data, const QString &tree_dir, QString *why) {
	sweep();
	QTemporaryDir made(QDir(base()).filePath(QLatin1String(k_prefix) + QStringLiteral("XXXXXX")));
	if (!made.isValid()) {
		*why = QStringLiteral("no directory for it can be made in %1: %2").arg(base(), made.errorString());
		return false;
	}
	made.setAutoRemove(false);
	m_dir = made.path();
	m_lock = std::make_unique<QLockFile>(lock_in(m_dir));
	m_lock->setStaleLockTime(0);   // held for hours, and not stale for it
	if (!m_lock->tryLock(0)) {
		*why = QStringLiteral("its directory %1 cannot be locked").arg(m_dir);
		return false;
	}
	const QDir dir(m_dir);
	const QString data = dir.filePath(QStringLiteral("data")), cache = dir.filePath(QStringLiteral("cache")),
	              config = dir.filePath(QStringLiteral("config"));
	if (!dir.mkpath(data) || !dir.mkpath(cache) || !dir.mkpath(config + QStringLiteral("/hydra"))) {
		*why = QStringLiteral("no directories can be made in %1").arg(m_dir);
		return false;
	}

	// **A protection that did not come along is a reason not to open**: the
	// person has that blocked, and would browse without it unawares.
	for (const QString &name : carried()) {
		if (!copy_over(QDir(tree_dir).filePath(name), QDir(data).filePath(name))) {
			*why = QStringLiteral("%1 could not be copied from %2").arg(name, tree_dir);
			return false;
		}
	}
	// Kept in the data directory, wherever the tree is.
	for (const char *name : { "extractors.json", "feed-lists" }) {
		const QString n = QLatin1String(name);
		if (!copy_over(QDir(app_data).filePath(n), QDir(data).filePath(n)))
			qCWarning(lc_private, "%s could not be copied, and is left out", name);
	}
	// A program and not a record, 54 MB of it: used where it is.
	const QString updated = QDir(app_data).filePath(QStringLiteral("yt-dlp"));
	if (QFileInfo(updated).isDir() && !QFile::link(updated, QDir(data).filePath(QStringLiteral("yt-dlp"))))
		qCWarning(lc_private, "the updated yt-dlp cannot be reached; the one Hydra came with is used");

	const QString theirs = QSettings(QSettings::IniFormat, QSettings::UserScope, "hydra", "hydra").fileName();
	const QString ours = config + QStringLiteral("/hydra/hydra.ini");
	if (!copy_over(theirs, ours)) {
		*why = QStringLiteral("the settings could not be copied from %1").arg(theirs);
		return false;
	}
	{
		QSettings s(ours, QSettings::IniFormat);
		// What works by itself for the person's own Hydra, which still does
		// it: this one is signed in nowhere and paired with nothing.
		s.setValue(QStringLiteral("siteApps/messengerBackground"), false);
		s.setValue(QStringLiteral("sites/pushMessages"), false);
		s.setValue(QStringLiteral("ytdlp/auto_update"), false);
		s.remove(QStringLiteral("phoneLink"));
		s.sync();
		if (s.status() != QSettings::NoError) {
			*why = QStringLiteral("the settings could not be written to %1").arg(ours);
			return false;
		}
	}
	// The native ones are Qt's own: the last directories its file chooser
	// was in, among others.
	QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, config);
	QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, config);
	// The graphics driver keeps the programs it compiles, a page's WebGL ones
	// with the rest, in the person's own cache: Mesa's and NVIDIA's.
	qputenv("MESA_SHADER_CACHE_DISABLE", "true");
	qputenv("__GL_SHADER_DISK_CACHE", "0");
	QCoreApplication::setAttribute(Qt::AA_DisableShaderDiskCache);   // and Qt its own
	data_dirs::redirect(data, cache);
	g_active = true;
	qCInfo(lc_private, "a private window, its files in %s until it closes", qPrintable(m_dir));
	return true;
}

int private_session::sweep() {
	int gone = 0;
	const QDir in(base());
	for (const QFileInfo &left : in.entryInfoList({ QLatin1String(k_prefix) + QLatin1Char('*') },
	                                              QDir::Dirs | QDir::NoSymLinks | QDir::NoDotAndDotDot)) {
		const QString dir = left.absoluteFilePath();
		// Just made, and not locked yet.
		if (!QFileInfo::exists(lock_in(dir)) && left.lastModified().secsTo(QDateTime::currentDateTime()) < 60)
			continue;
		QLockFile lock(lock_in(dir));
		lock.setStaleLockTime(0);
		if (!lock.tryLock(0))
			continue;   // its window is open
		lock.unlock();
		if (QDir(dir).removeRecursively()) {
			qCInfo(lc_private, "removed what a private window that did not close left in %s", qPrintable(dir));
			++gone;
		} else {
			qCWarning(lc_private, "what a private window left in %s could not all be removed", qPrintable(dir));
		}
	}
	return gone;
}

bool private_session::launch(const QUrl &open, const QString &tree_dir, QString *why) {
	QProcess p;
	p.setProgram(QCoreApplication::applicationFilePath());
	p.setArguments({ QStringLiteral("--private") });
	QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
	env.remove(QLatin1String(k_open));
	if (open.isValid() && !open.isEmpty())
		env.insert(QLatin1String(k_open), open.toString(QUrl::FullyEncoded));
	if (!tree_dir.isEmpty())
		env.insert(QLatin1String(k_tree_dir), tree_dir);
	p.setProcessEnvironment(env);
	if (p.startDetached()) {
		qCInfo(lc_private, "a private window was started%s", open.isEmpty() ? "" : " with an address");
		return true;
	}
	*why = p.errorString();
	qCWarning(lc_private, "a private window could not be started: %s", qPrintable(*why));
	return false;
}

static QString taken(const char *name) {
	const QString v = qEnvironmentVariable(name);
	qunsetenv(name);
	return v;
}

QString private_session::take_open() { return taken(k_open); }
QString private_session::take_tree_dir() { return taken(k_tree_dir); }
