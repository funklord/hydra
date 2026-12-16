#include "ytdlp_resolver.h"

#include "stored_cookies.h"
#include "json_count.h"
#include "download_route.h"
#include "ytdlp_updater.h"

#include <QCoreApplication>
#include <QDate>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryFile>
#include <QProcess>
#include <QRegularExpression>
#include <QVersionNumber>
#include <QStandardPaths>
#include <QTimeZone>

namespace {

// Where a vendored checkout might be, relative to the running binary. A build
// tree puts the executable in build/, an install puts it in bin/; both are
// covered, and HYDRA_YTDLP overrides everything for anyone who keeps it
// elsewhere.
QStringList candidates() {
	const QString app = QCoreApplication::applicationDirPath();
	QStringList out;
	const QByteArray env = qgetenv("HYDRA_YTDLP");
	if (!env.isEmpty())
		out << QString::fromLocal8Bit(env);
	// `const char *`, not `const QString &`: an initializer list of string
	// literals makes a temporary QString per iteration, and binding a reference
	// to it is the kind of thing that is safe here and is not safe one refactor
	// later. The conversion happens at the call below either way.
	// `../share/hydra/yt-dlp`: where an installed build has it, beside
	// `bin/`, since the package ships the pinned copy.
	for (const char *rel : { "third_party/yt-dlp", "../third_party/yt-dlp",
		                        "../../third_party/yt-dlp",
		                        "../share/hydra/yt-dlp" })
		out << QDir(app).absoluteFilePath(QLatin1String(rel));
	out << QDir::current().absoluteFilePath("third_party/yt-dlp");
	return out;
}

bool looks_like_checkout(const QString &dir) {
	return QFileInfo::exists(QDir(dir).filePath("yt_dlp/__main__.py"));
}

}  // namespace

QStringList ytdlp_resolver::vendored_dirs() {
	return candidates();
}

ytdlp_resolver::ytdlp_resolver(QObject *parent) : QObject(parent) {
	refresh();
}

ytdlp_resolver::~ytdlp_resolver() { cancel(); }

void ytdlp_resolver::refresh() {
	m_program.clear();
	m_prefix.clear();
	m_origin.clear();
	m_why.clear();
	m_version.clear();

	// **The vendored copy first, because it is pinned.** This used to prefer
	// PATH, on the reasoning that the package manager keeps that one current
	// and staying current is most of what yt-dlp is for. The reasoning was
	// sound and the premise is not: measured on this machine, PATH held
	// 2025.04.30 and the submodule 2026.07.04, fourteen months the other way,
	// and a stable distribution is where that gap is widest rather than an
	// accident. Preferring PATH bought the older extractors.
	//
	// Determinism is the better reason to keep it this way round even where
	// PATH happens to be newer. What this resolver returns is handed to the
	// model as worked reference and used as ground truth, so the same page
	// resolving differently on two machines makes that pipeline's input
	// depend on whatever a distribution shipped. The pin makes the extractor
	// set a fact of the tree, and bumping the submodule is then the one
	// reviewable act that changes it.
	//
	// python3 is what makes the checkout runnable; without an interpreter it
	// is inert source, so fall through to PATH rather than reporting nothing.
	// The private environment where impersonation works, when there is one
	// (`ytdlp_updater::python`); the system's python3 otherwise. Either runs
	// the vendored checkout and an updated release alike.
	const QString python = !ytdlp_updater::python().isEmpty()
	                         ? ytdlp_updater::python()
	                         : QStandardPaths::findExecutable("python3");
	if (!python.isEmpty()) {
		for (const QString &dir : candidates()) {
			if (!looks_like_checkout(dir))
				continue;
			m_program = python;
			m_prefix  = { "-m", "yt_dlp" };
			m_origin  = dir;
			// Read rather than run: the version file says it, and asking
			// costs a Python start-up.
			QFile vf(QDir(dir).filePath("yt_dlp/version.py"));
			if (vf.open(QIODevice::ReadOnly)) {
				static const QRegularExpression v(
				  QStringLiteral("^__version__ = '([^']+)'"),
				  QRegularExpression::MultilineOption);
				m_version = v.match(QString::fromUtf8(vf.readAll())).captured(1);
			}
			break;
		}
		// **A newer release the updater fetched wins over the pin**, by the
		// holder's choice of 2026-10-22, and the determinism argued above is
		// the price. A pinned copy ages after install -- it was three months
		// old that day, and YouTube refuses old releases outright -- and
		// nothing but a new package moved it. `ytdlp_updater` fetches yt-dlp's
		// signed release into the profile, and it is used only when newer
		// than what the package carries, so a package with a newer pin still
		// wins.
		const QString updated = ytdlp_updater::program();
		const QVersionNumber have = QVersionNumber::fromString(m_version);
		const QVersionNumber got  = QVersionNumber::fromString(ytdlp_updater::installed_version());
		if (!updated.isEmpty() && (m_program.isEmpty() || got > have)) {
			m_program = python;
			m_prefix  = { updated };
			m_origin  = updated;
			m_version = ytdlp_updater::installed_version();
		}
		if (!m_program.isEmpty())
			return;
	}

	// Else whatever the machine has, which is what a tree cloned without
	// `--recurse-submodules` falls back to -- easy to do, and the README
	// warns about it.
	const QString on_path = QStandardPaths::findExecutable("yt-dlp");
	if (!on_path.isEmpty()) {
		m_program = on_path;
		m_origin  = "PATH";
		// Asked, bounded: a copy that does not answer in five seconds is
		// reported as of unknown version rather than waited for.
		QProcess p;
		p.start(on_path, { "--version" });
		if (p.waitForFinished(5000))
			m_version = QString::fromUtf8(p.readAllStandardOutput()).trimmed();
		else
			p.kill();
		return;
	}

	// **Nothing runnable, so work out which thing is actually missing.**
	//
	// The message this feeds used to say "clone with --recurse-submodules, or
	// install it" whatever the reason -- and on a tree whose submodule is
	// fully checked out but which has no python3, both of those remedies are
	// already satisfied. The vendored branch above is guarded by python3, so a
	// missing interpreter falls straight through to here and the person is
	// told to fix the one thing that is not wrong. It reaches the status bar,
	// so it is a user reading it rather than a developer.
	for (const QString &dir : candidates()) {
		if (!looks_like_checkout(dir))
			continue;
		if (python.isEmpty())
			m_why = QString("yt-dlp needs python3 to run the vendored copy in "
			                 "%1 — install python3, or install yt-dlp itself")
			          .arg(dir);
		break;
	}
}

QString ytdlp_resolver::description() const {
#ifdef Q_OS_ANDROID
	// A phone runs no yt-dlp (#android-features): what the page plays is
	// still found and played, only the lookup is the desktop's.
	if (m_program.isEmpty())
		return QStringLiteral("Looking a page up with yt-dlp is for the desktop; what this "
		                      "page plays is still listed here");
#endif
	if (m_program.isEmpty())
		return m_why.isEmpty()
		         ? QString("yt-dlp not found — clone with --recurse-submodules, "
		                    "or install it")
		         : m_why;
	const QString v = m_version.isEmpty() ? QString() : " " + m_version;
	if (m_origin == "PATH")
		return QString("yt-dlp%1 from PATH (%2)").arg(v, m_program);
	if (m_origin == ytdlp_updater::program())
		return QString("yt-dlp%1, updated (%2)").arg(v, m_origin);
	return QString("vendored yt-dlp%1 (%2)").arg(v, m_origin);
}

// **"Unsupported URL" is not an old copy.** It is yt-dlp saying it has no
// reader for the site, which a newer release rarely changes, and the
// page's own player is then the way in (sec 11.6's tap). Told "5 months
// old ... a newer one is the likely fix" on the example tree's own video
// page, a new user would go and update a program that was not at fault
// (2026-12-11, the walk). The age stays the advice for every other
// failure, where it is the first thing to look at.
QString ytdlp_resolver::failure_note(const QString &error, const QString &copy, int age) {
	if (error.contains(QLatin1String("Unsupported URL"), Qt::CaseInsensitive))
		return QStringLiteral("yt-dlp does not know this site. If the page "
		                      "has a player, press play: what it plays is "
		                      "listed here as it starts.");
	QString text = QString("yt-dlp could not read this page: %1 It was %2.")
	                 .arg(error.trimmed(), copy);
	if (age > 90)
		text += QString(" That yt-dlp is %1 months old; sites change often "
		                "and a newer one is the likely fix.")
		          .arg(age / 30);
	return text;
}

int ytdlp_resolver::age_days(const QString &version) {
	const QDate d = QDate::fromString(version.left(10), QStringLiteral("yyyy.MM.dd"));
	if (!d.isValid())
		return -1;
	return int(d.daysTo(QDate::currentDate()));
}

bool ytdlp_resolver::busy() const {
	return (m_proc && m_proc->state() != QProcess::NotRunning) || (m_retry && m_retry->isActive());
}

// How long a resolve may take before it is called a failure. yt-dlp on a slow
// site with a big playlist page is a few seconds; ninety is not a performance
// budget but the point past which "it is still working" stops being the
// likeliest explanation. Named so the number is arguable rather than buried.
static constexpr int k_watchdog_ms = 90 * 1000;

// The same lever `HYDRA_YTDLP` is: a bound that cannot be shortened cannot be
// tested, and a test that waits ninety seconds is one nobody runs. Values
// outside a sane range are ignored rather than obeyed, so a stray `0` in an
// environment does not turn every request into an instant failure.
static int watchdog_ms() {
	if (qEnvironmentVariableIsSet("HYDRA_YTDLP_TIMEOUT_MS")) {
		const int ms = qEnvironmentVariableIntValue("HYDRA_YTDLP_TIMEOUT_MS");
		if (ms >= 50 && ms <= 10 * 60 * 1000)
			return ms;
	}
	return k_watchdog_ms;
}

// How long a refused guest waits before the second try; the same lever for a
// test as the bound above.
static int retry_ms() {
	const int ms = qEnvironmentVariableIntValue("HYDRA_YTDLP_RETRY_MS");
	return ms > 0 && ms <= 60 * 1000 ? ms : 4 * 1000;
}

bool ytdlp_resolver::is_bot_check(const QString &error) {
	// Short of the apostrophe, which YouTube writes as a curly one.
	return error.contains(QLatin1String("not a bot"), Qt::CaseInsensitive);
}

// Wherever it wrote them: the answer for a list of videos holds a whole
// answer for each, formats and all.
static QJsonValue bare(const QJsonValue &v) {
	if (v.isArray()) {
		QJsonArray out;
		for (const QJsonValue &each : v.toArray())
			out.append(bare(each));
		return out;
	}
	if (!v.isObject())
		return v;
	QJsonObject o = v.toObject();
	o.remove(QLatin1String("cookies"));
	for (auto it = o.begin(); it != o.end(); ++it)
		if (it.value().isArray() || it.value().isObject())
			it.value() = bare(it.value());
	return o;
}

QByteArray ytdlp_resolver::without_cookies(const QByteArray &json) {
	if (!json.contains("\"cookies\""))
		return json;
	const QJsonObject o = QJsonDocument::fromJson(json).object();
	return o.isEmpty() ? json : QJsonDocument(bare(o).toObject()).toJson(QJsonDocument::Compact);
}

void ytdlp_resolver::fail_with(const QString &reason) {
	// The site and yt-dlp's words: which page it was is the person's.
	qWarning("yt-dlp: %s failed%s: %s", qPrintable(m_page.host()),
	         m_login.isEmpty() ? "" : " with a login", qPrintable(reason));
	m_login.clear();
	emit failed(reason);
}

void ytdlp_resolver::cancel() {
	if (m_watchdog)
		m_watchdog->stop();
	if (m_retry)
		m_retry->stop();
	if (!m_proc)
		return;
	m_proc->disconnect(this);
	if (m_proc->state() != QProcess::NotRunning) {
		m_proc->terminate();
		if (!m_proc->waitForFinished(1500))
			m_proc->kill();
	}
	m_proc->deleteLater();
	m_proc = nullptr;
}

void ytdlp_resolver::resolve(const QUrl &page_url, const QList<QNetworkCookie> &login) {
	cancel();
	m_page = page_url;
	m_login = login;
	m_attempt = 0;
	m_refused_as_bot = false;
	if (!available()) {
		fail_with("yt-dlp is not available.");
		return;
	}
	start_attempt();
}

void ytdlp_resolver::start_attempt() {
	++m_attempt;

	auto *proc = new QProcess(this);
	m_proc = proc;
	// The checkout's own directory, or for an updated release -- one file --
	// the directory it is in.
	if (!m_origin.isEmpty() && m_origin != "PATH")
		proc->setWorkingDirectory(QFileInfo(m_origin).isDir()
		                              ? m_origin : QFileInfo(m_origin).absolutePath());

	QStringList args = m_prefix;
	args << "--dump-single-json"
	     << "--no-warnings"
	     << "--no-playlist"        // a watch page's "playlist" is usually related items
	     << "--no-progress"
	     << "--socket-timeout" << "20"
	     // The top comments too, because a tracklist or the real artist is
	     // often in one -- the evidence `media_evidence` gathers for the
	     // model. Twenty, top-ranked, no replies: a bounded addition to
	     // the request rather than the whole thread. YouTube's arguments;
	     // other extractors ignore them.
	     << "--get-comments"
	     << "--extractor-args" << "youtube:max_comments=20,all,0,0;comment_sort=top";
	// **Every JavaScript runtime yt-dlp can solve YouTube's challenge with**,
	// not only deno, which is all it looks for unaided and which Debian does
	// not package. YouTube extraction without one is deprecated upstream;
	// measured 2026-10-12 it still offered all 49 formats without, so this is
	// ahead of need. Naming one that is not installed costs nothing -- yt-dlp
	// skips it -- and node is named for the day it is new enough: 22 is the
	// minimum, Debian 13 has 20.
	//
	// **The pinned copy only.** A yt-dlp older than the option refuses the
	// whole command with a usage error -- measured on Debian's 2025.04.30 --
	// so passing it to a PATH copy would break the fallback outright.
	if (m_origin != "PATH")
		args << "--js-runtimes" << "deno" << "--js-runtimes" << "quickjs"
		     << "--js-runtimes" << "bun" << "--js-runtimes" << "node";
	if (!m_login.isEmpty()) {
		// The session's own directory where there is one: in memory, and
		// nobody else's. The file is the process's child, so it goes when
		// the process does, however that ends.
		const QString run = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
		auto *jar = new QTemporaryFile(QDir(run.isEmpty() ? QDir::tempPath() : run)
		                                 .filePath(QStringLiteral("hydra-cookies-XXXXXX")), proc);
		const QByteArray text = stored_cookies::netscape(m_login);
		if (!jar->open() || jar->write(text) != text.size() || !jar->flush()) {
			const QString why = jar->errorString();
			delete proc;
			m_proc = nullptr;
			fail_with(QStringLiteral("Could not hand yt-dlp the login: ") + why);
			return;
		}
		jar->close();
		args << "--cookies" << jar->fileName();
		qInfo("yt-dlp: asking %s with a login: %lld cookie(s)", qPrintable(m_page.host()),
		      qlonglong(m_login.size()));
	}
	args << m_page.toString();
	proc->setProgram(m_program);
	proc->setArguments(args);

	// **The same way out as the bytes that follow.** A site can tie the address
	// it hands back to the address that asked -- YouTube's name the client's IP
	// in the url -- so a lookup on the ordinary route gives a stream the tunnel
	// is refused. In the environment rather than `--proxy`, because the value
	// holds the route's password and a process's arguments are anybody's to
	// read; yt-dlp takes ALL_PROXY through Python's getproxies().
	const QString route = download_route::shared().proxy_url();
	if (!route.isEmpty()) {
		QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
		env.insert(QStringLiteral("ALL_PROXY"), route);
		env.insert(QStringLiteral("all_proxy"), route);
		proc->setProcessEnvironment(env);
	}

	connect(proc, &QProcess::finished, this,
	         [this, proc](int code, QProcess::ExitStatus) {
		if (m_watchdog)
			m_watchdog->stop();
		const QByteArray out = proc->readAllStandardOutput();
		const QByteArray err = proc->readAllStandardError();
		proc->deleteLater();
		if (m_proc == proc)
			m_proc = nullptr;

		if (code != 0 || out.isEmpty()) {
			// yt-dlp's own message is far more useful than anything invented
			// here -- "Unsupported URL" is the answer that matters, and it is
			// the answer the long-tail paths (sec 11.5, sec 11.6) exist for.
			QString reason = QString::fromUtf8(err).trimmed();
			if (reason.isEmpty())
				reason = QString("yt-dlp exited with %1").arg(code);
			reason = reason.section('\n', 0, 0).left(300);
			m_refused_as_bot = is_bot_check(reason);
			if (m_refused_as_bot && m_login.isEmpty() && m_attempt == 1) {
				qInfo("yt-dlp: %s took this guest for a bot; asking once more in %d ms as a new one",
				      qPrintable(m_page.host()), retry_ms());
				if (!m_retry) {
					m_retry = new QTimer(this);
					m_retry->setSingleShot(true);
					connect(m_retry, &QTimer::timeout, this, &ytdlp_resolver::start_attempt);
				}
				m_retry->start(retry_ms());
				return;
			}
			fail_with(reason);
			return;
		}
		resolved_media m = parse(out);
		m.json = without_cookies(out);
		if (!m.ok) {
			fail_with(m.error.isEmpty() ? QStringLiteral("Could not read yt-dlp's answer.")
			                            : m.error);
			return;
		}
		if (m_attempt > 1 || !m_login.isEmpty())
			qInfo("yt-dlp: %s answered %s", qPrintable(m_page.host()),
			      m_login.isEmpty() ? "the second guest" : "with the login");
		m_login.clear();
		emit resolved(m);
	});
	connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError) {
		if (m_watchdog)
			m_watchdog->stop();
		const QString msg = proc->errorString();
		proc->deleteLater();
		if (m_proc == proc)
			m_proc = nullptr;
		fail_with("Could not run yt-dlp: " + msg);
	});

	// Armed after the connections and before the start, so there is no window
	// in which a process is running unwatched.
	if (!m_watchdog) {
		m_watchdog = new QTimer(this);
		m_watchdog->setSingleShot(true);
		connect(m_watchdog, &QTimer::timeout, this, [this] {
			if (!m_proc)
				return;
			QProcess *proc = m_proc;
			// Disconnected first: `kill()` makes `finished` fire, and letting
			// it through would emit a second answer after this one -- against
			// a `SingleShotConnection` in the shell that has already been
			// spent, so the second answer would go nowhere and the first would
			// be this failure. Cheaper to have one answer than to reason about
			// which of two arrives.
			proc->disconnect(this);
			proc->kill();
			// **Reaped before the object goes.** `kill()` only delivers the
			// signal; destroying a QProcess whose child has not been waited
			// for prints "Destroyed while process is still running" and leaves
			// the child to init. `cancel()` above already waits for this
			// reason, and this path is the same path.
			proc->waitForFinished(1500);
			proc->deleteLater();
			m_proc = nullptr;
			// Rounded up, never zero: the message is a sentence a person
			// reads, and "did not answer in 0 seconds" is what a short bound
			// produced while this said `/ 1000`.
			fail_with(QString("yt-dlp did not answer in %1 second%2; it was "
			                     "stopped.")
			              .arg((watchdog_ms() + 999) / 1000)
			              .arg((watchdog_ms() + 999) / 1000 == 1 ? "" : "s"));
		});
	}
	m_watchdog->start(watchdog_ms());

	proc->start();
}

// ---------------------------------------------------------------------------

resolved_media ytdlp_resolver::parse(const QByteArray &json) {
	resolved_media out;
	QJsonParseError err{};
	const QJsonDocument doc = QJsonDocument::fromJson(json, &err);
	if (doc.isNull() || !doc.isObject()) {
		out.error = "yt-dlp did not return JSON: " + err.errorString();
		return out;
	}
	QJsonObject o = doc.object();

	// A page that yields a playlist is nearly always one video plus related
	// items, so take the first entry rather than refusing.
	if (o.value("_type").toString() == "playlist") {
		const QJsonArray entries = o.value("entries").toArray();
		if (entries.isEmpty()) {
			out.error = "yt-dlp found a playlist with nothing in it.";
			return out;
		}
		o = entries.first().toObject();
	}

	out.title       = o.value("title").toString();
	out.id          = o.value("id").toString();
	out.artist      = o.value("artist").toString();
	if (out.artist.isEmpty())
		out.artist = o.value("creator").toString();
	out.track       = o.value("track").toString();
	out.uploader    = o.value("uploader").toString();
	out.channel     = o.value("channel").toString();
	out.upload_date = o.value("upload_date").toString();

	if (o.value("timestamp").isDouble())
		out.timestamp = json_count(o.value("timestamp"));
	out.extractor   = o.value("extractor_key").toString();
	if (out.extractor.isEmpty())
		out.extractor = o.value("extractor").toString();
	out.webpage_url = QUrl(o.value("webpage_url").toString());

	const QJsonArray formats = o.value("formats").toArray();
	auto read_format = [](const QJsonObject &f) {
		media_format m;
		m.format_id = f.value("format_id").toString();
		m.url       = QUrl(f.value("url").toString());
		m.ext       = f.value("ext").toString();
		m.protocol  = f.value("protocol").toString();
		m.note      = f.value("format_note").toString();
		m.height    = f.value("height").toInt();
		// filesize is often absent and filesize_approx present; either is
		// better than claiming not to know.
		if (f.value("filesize").isDouble())
			m.filesize = json_count(f.value("filesize"));
		else if (f.value("filesize_approx").isDouble())
			m.filesize = json_count(f.value("filesize_approx"));
		m.vcodec = f.value("vcodec").toString();
		m.acodec = f.value("acodec").toString();
		m.fps    = f.value("fps").toDouble();
		// The sound's own bitrate, or the whole stream's where that is all
		// there is; for a sound-only format the two are the same thing.
		m.abr = f.value("abr").toDouble();
		if (m.abr <= 0)
			m.abr = f.value("tbr").toDouble();
		// "none" is yt-dlp's way of saying this rendition has no such stream.
		m.has_video = f.value("vcodec").toString() != "none";
		m.has_audio = f.value("acodec").toString() != "none";
		const QJsonObject hs = f.value("http_headers").toObject();
		for (auto it = hs.begin(); it != hs.end(); ++it)
			m.headers.insert(it.key(), it.value().toString());
		m.chunk_size = json_count(f.value("downloader_options").toObject()
		                            .value("http_chunk_size"));
		return m;
	};

	for (const QJsonValue &v : formats) {
		const media_format m = read_format(v.toObject());
		if (m.url.isValid() && !m.url.isEmpty())
			out.formats << m;
	}
	// Some extractors report a single URL and no formats array at all.
	if (out.formats.isEmpty() && !o.value("url").toString().isEmpty())
		out.formats << read_format(o);

	if (out.formats.isEmpty()) {
		out.error = "yt-dlp reported no playable formats.";
		return out;
	}
	out.ok = true;
	return out;
}

media_format ytdlp_resolver::best(const resolved_media &m) {
	auto progressive = [](const media_format &f) {
		return f.has_video && f.has_audio &&
		       (f.protocol == "https" || f.protocol == "http");
	};

	// Progressive first, tallest of those. It needs no assembly, resumes with a
	// Range request and plays in anything -- worth more than extra pixels behind
	// a manifest this build cannot yet assemble for every player.
	media_format pick;
	for (const media_format &f : m.formats) {
		if (!progressive(f))
			continue;
		if (pick.url.isEmpty() || f.height > pick.height)
			pick = f;
	}
	if (!pick.url.isEmpty())
		return pick;

	// Otherwise the tallest rendition that at least carries both streams.
	for (const media_format &f : m.formats) {
		if (!f.has_video || !f.has_audio)
			continue;
		if (pick.url.isEmpty() || f.height > pick.height)
			pick = f;
	}
	if (!pick.url.isEmpty())
		return pick;

	return m.formats.isEmpty() ? media_format{} : m.formats.last();
}

namespace {

// One part of a file name: whitespace to `_`, what a filesystem refuses gone,
// runs of `_` folded, and no `_` or `.` at either end.
QString name_part(const QString &raw) {
	QString out;
	for (const QChar c : raw) {
		if (c.isSpace())
			out += QLatin1Char('_');
		else if (c.unicode() < 0x20 || QStringLiteral("/\\:*?\"<>|").contains(c))
			continue;
		else
			out += c;
	}
	while (out.contains(QLatin1String("__")))
		out.replace(QLatin1String("__"), QLatin1String("_"));
	while (out.startsWith(QLatin1Char('_')) || out.startsWith(QLatin1Char('.')))
		out.remove(0, 1);
	while (out.endsWith(QLatin1Char('_')) || out.endsWith(QLatin1Char('.')))
		out.chop(1);
	return out;
}

}  // namespace

QString ytdlp_resolver::file_name_for(const resolved_media &m,
                                      const QString &ext) {
	return file_name_for(m, ext,
	                     !m.artist.isEmpty() ? m.artist
	                     : !m.uploader.isEmpty() ? m.uploader : m.channel,
	                     !m.track.isEmpty() ? m.track : m.title);
}

QString ytdlp_resolver::file_name_for(const resolved_media &m, const QString &ext,
                                      const QString &name_in,
                                      const QString &track_in) {
	QString when;
	if (m.timestamp > 0)
		when = QDateTime::fromSecsSinceEpoch(m.timestamp, QTimeZone::UTC)
		         .toString(QStringLiteral("yyyyMMdd'T'HHmmss'Z'"));
	else if (m.upload_date.size() == 8)
		when = m.upload_date;
	const QString name = name_part(name_in);
	QString track = name_part(track_in);
	const QString id = name_part(m.id);
	const QString dot_ext = ext.isEmpty() ? QString()
	                                      : QLatin1Char('.') + name_part(ext);

	const auto build = [&](const QString &t) {
		QStringList head;
		if (!when.isEmpty())
			head << when;
		QString who_what = name;
		if (!name.isEmpty() && !t.isEmpty())
			who_what += QStringLiteral("_-_") + t;
		else if (name.isEmpty())
			who_what = t;
		if (!who_what.isEmpty())
			head << who_what;
		if (!id.isEmpty())
			head << QLatin1Char('[') + id + QLatin1Char(']');
		const QString base = head.join(QLatin1Char('_'));
		return (base.isEmpty() ? QStringLiteral("download") : base) + dot_ext;
	};
	// 255 bytes is the common limit, and UTF-8 counts bytes, not letters;
	// 200 leaves room for the `.part` a transfer may add while it runs.
	QString out = build(track);
	while (out.toUtf8().size() > 200 && !track.isEmpty()) {
		track.chop(1);
		while (track.endsWith(QLatin1Char('_')))
			track.chop(1);
		out = build(track);
	}
	return out;
}

int ytdlp_resolver::best_sound_format(const QList<media_format> &formats) {
	int best = -1;
	auto direct = [](const media_format &f) {
		return !f.protocol.startsWith("m3u8") && !f.protocol.startsWith("http_dash");
	};
	for (int i = 0; i < formats.size(); ++i) {
		const media_format &f = formats.at(i);
		if (f.has_video || !f.has_audio)
			continue;
		if (best < 0) {
			best = i;
			continue;
		}
		const media_format &b = formats.at(best);
		if (f.abr != b.abr) {
			if (f.abr > b.abr)
				best = i;
			continue;
		}
		if (direct(f) != direct(b)) {
			if (direct(f))
				best = i;
			continue;
		}
		if (f.filesize > b.filesize)
			best = i;
	}
	return best;
}

QString ytdlp_resolver::picture_group(const media_format &f) {
	if (!f.has_video || f.height <= 0)
		return QString();
	// The rate only where it is more than ordinary, as YouTube says it.
	const int fps = qRound(f.fps);
	return QString("%1p%2").arg(f.height).arg(fps > 30 ? QString::number(fps) : QString());
}

QString ytdlp_resolver::codec_name(const QString &vcodec) {
	const QString c = vcodec.toLower();
	if (c.startsWith("avc"))
		return QStringLiteral("H.264");
	if (c.startsWith("vp09") || c.startsWith("vp9"))
		return QStringLiteral("VP9");
	if (c.startsWith("av01"))
		return QStringLiteral("AV1");
	if (c.startsWith("hev") || c.startsWith("hvc") || c.startsWith("h265"))
		return QStringLiteral("H.265");
	if (c.startsWith("vp8"))
		return QStringLiteral("VP8");
	return vcodec.section('.', 0, 0);
}

QSet<int> ytdlp_resolver::picture_leads(const QList<media_format> &formats) {
	auto score = [](const media_format &f) {
		const bool direct = !f.protocol.startsWith("m3u8") &&
		                    !f.protocol.startsWith("http_dash");
		const QString c = codec_name(f.vcodec);
		const int codec = c == "H.264" ? 3 : c == "VP9" ? 2 : c == "AV1" ? 1 : 0;
		return (direct ? 10 : 0) + codec;
	};
	QHash<QString, int> lead;
	for (int i = 0; i < formats.size(); ++i) {
		const QString g = picture_group(formats.at(i));
		if (g.isEmpty())
			continue;
		const auto it = lead.find(g);
		if (it == lead.end() || score(formats.at(i)) > score(formats.at(*it)))
			lead.insert(g, i);
	}
	return QSet<int>(lead.cbegin(), lead.cend());
}

QString ytdlp_resolver::audio_codec_name(const QString &acodec) {
	const QString c = acodec.toLower();
	if (c.isEmpty() || c == QLatin1String("none"))
		return QString();
	if (c.startsWith("opus"))
		return QStringLiteral("Opus");
	if (c == QLatin1String("mp4a.40.34") || c == QLatin1String("mp4a.6b"))
		return QStringLiteral("MP3");
	if (c.startsWith("mp4a") || c.startsWith("aac"))
		return QStringLiteral("AAC");
	if (c.startsWith("vorbis"))
		return QStringLiteral("Vorbis");
	if (c.startsWith("mp3"))
		return QStringLiteral("MP3");
	if (c.startsWith("flac"))
		return QStringLiteral("FLAC");
	if (c.startsWith("ac-3") || c.startsWith("ac3"))
		return QStringLiteral("AC-3");
	if (c.startsWith("ec-3") || c.startsWith("eac3"))
		return QStringLiteral("E-AC-3");
	return acodec.section('.', 0, 0);
}
