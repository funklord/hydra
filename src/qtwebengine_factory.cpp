#include "qtwebengine_factory.h"

#include "accept_language.h"
#include "user_agent.h"
#include "qtwebengine_view.h"
#include "request_filter.h"
#include "qtwebengine_interceptor.h"
#include "network_rules.h"
#include "stored_cookies.h"

#include <QtWebEngineCore/qtwebenginecoreglobal.h>
#include <QVersionNumber>
#include <QWebEnginePage>
#include <QWebEngineDownloadRequest>
#include <QStandardPaths>
#include <QFileInfo>
#include <QDir>
#include <QFile>
#include <QNetworkCookie>
#include <QTimer>
#include <QNetworkCookie>
#include <QNetworkCookieJar>
#include <QWebEngineClientHints>
#include <QWebEngineProfile>
#include <QWebEngineSettings>
#include <QWebEngineView>
#include <QWebEngineUrlRequestJob>
#include <QWebEngineUrlScheme>
#include <QWebEngineUrlSchemeHandler>
#include <QWebEngineCookieStore>
#include <QBuffer>

namespace {

// The schemes main() registered, remembered so the constructor knows what to
// install a handler for. A file-scope list is acceptable here because scheme
// registration is itself process-wide and once-only in Qt.
QStringList g_custom_schemes;
bool        g_resource_scheme = false;
const char *k_resource_scheme = "resource";

}  // namespace

// Serves the redirect resources. Every name not in the catalog fails, so the
// scheme cannot be pointed at anything else; a page that asks for one
// directly gets the same stand-in a refused request would, and nothing more.
class resource_scheme_handler : public QWebEngineUrlSchemeHandler {
public:
	void requestStarted(QWebEngineUrlRequestJob *job) override {
		redirect_resources::resource r;
		if (!redirect_resources::find(job->requestUrl().path(), &r)) {
			job->fail(QWebEngineUrlRequestJob::UrlNotFound);
			return;
		}
		auto *body = new QBuffer(job);
		body->setData(r.body);
		body->open(QIODevice::ReadOnly);
		job->reply(r.mime, body);
	}
};

// Receives every request for a registered custom scheme. Chromium calls this on
// the UI thread, so handing the URL straight to the shell is safe.
class magnet_scheme_handler : public QWebEngineUrlSchemeHandler {
public:
	void requestStarted(QWebEngineUrlRequestJob *job) override {
		const QUrl url = job->requestUrl();
		// Abort rather than fail with an error: the navigation must leave no
		// trace in the page, because from the user's point of view clicking the
		// link started a download and did not go anywhere.
		job->fail(QWebEngineUrlRequestJob::RequestAborted);
		if (on_url)
			on_url(url);
	}

	std::function<void(const QUrl &)> on_url;
};

void qtwebengine_factory::register_resource_scheme() {
	if (g_resource_scheme)
		return;
	QWebEngineUrlScheme scheme(k_resource_scheme);
	scheme.setSyntax(QWebEngineUrlScheme::Syntax::Path);
	// **Each flag is what lets a stand-in arrive where the original would
	// have.** Secure, so an https page's script or image is not mixed
	// content; CORS-enabled, so a cross-origin request can read it; and past
	// the page's Content-Security-Policy, which follows a redirect and would
	// otherwise refuse a scheme no site lists -- turning the answer back into
	// the failure it exists to avoid.
	scheme.setFlags(QWebEngineUrlScheme::SecureScheme |
	                QWebEngineUrlScheme::CorsEnabled |
	                QWebEngineUrlScheme::ContentSecurityPolicyIgnored);
	QWebEngineUrlScheme::registerScheme(scheme);
	g_resource_scheme = true;
}

bool qtwebengine_factory::resource_scheme_registered() {
	return g_resource_scheme;
}

QUrl qtwebengine_factory::resource_url(const QString &name) {
	return QUrl(QString::fromLatin1(k_resource_scheme) + QLatin1Char(':') + name);
}

void qtwebengine_factory::register_url_schemes(const QStringList &schemes) {
	for (const QString &name : schemes) {
		QWebEngineUrlScheme scheme(name.toUtf8());
		// A magnet link is all query and no host, so Path is the right syntax.
		scheme.setSyntax(QWebEngineUrlScheme::Syntax::Path);
		// It is not a document and must never be treated as an origin that can
		// reach anything.
		scheme.setFlags(QWebEngineUrlScheme::NoAccessAllowed);
		QWebEngineUrlScheme::registerScheme(scheme);
		g_custom_schemes << name;
	}
}

namespace {

// A name in `dir` that is not taken, keeping the extension where there is one.
//
// Chromium hands over a suggested name and nothing else; writing it blind is
// how a second download of the same file destroys the first. Numbered rather
// than timestamped so that a person can see which came first.
QString free_path(const QString &dir, const QString &suggested) {
	const QString base = suggested.isEmpty() ? QStringLiteral("download")
	                                            : suggested;
	QString path = dir + "/" + base;
	if (!QFile::exists(path))
		return path;
	const int dot = base.lastIndexOf('.');
	// A leading dot is the whole name, not an extension, so `.bashrc` numbers
	// as `.bashrc (1)` rather than growing a suffix in front of itself.
	const QString stem = dot > 0 ? base.left(dot) : base;
	const QString ext  = dot > 0 ? base.mid(dot) : QString();
	for (int n = 1; n < 1000; ++n) {
		path = QString("%1/%2 (%3)%4").arg(dir, stem).arg(n).arg(ext);
		if (!QFile::exists(path))
			return path;
	}
	return dir + "/" + base;
}

// A jar filled at once: `setAllCookies` is protected, and a thousand
// `insertCookie`s each search the whole jar for the one they replace.
class seeded_cookie_jar : public QNetworkCookieJar {
public:
	void seed(const QList<QNetworkCookie> &cookies) { setAllCookies(cookies); }
};

}  // namespace

qtwebengine_factory::qtwebengine_factory(request_filter *filter, bool off_the_record)
  : m_filter(filter) {
	// One shared profile for every view (architecture doc sec 6).
	// **A named profile, because the default one forgets everything.**
	//
	// `QWebEngineProfile::defaultProfile()` is off-the-record in Qt 6: cookies,
	// localStorage, IndexedDB and the http cache all live in memory and die
	// with the process. Nothing here ever asked for that -- it was inherited by
	// taking the default -- and the cost was invisible in the way this project
	// keeps meeting: log in, quit, come back, and you are logged out, with
	// nothing said. It contradicted the tree, which persists tabs and their
	// history, so a restored tab reloaded a site you were signed into and
	// showed you signed out. It also contradicted the consent blocker, whose
	// whole design rests on an answer sticking, and an answer is a cookie.
	//
	// Constructing one with a storage name makes it persistent. The name is
	// the directory: Qt puts it under `AppDataLocation/QtWebEngine/<name>`,
	// which for this app is beside the tree file and the state directory
	// rather than somewhere else on the disk.
	//
	// Owned here, and safe to own: `main()` declares the factory *before* the
	// window, so the window and every page in it are destroyed first. A
	// profile outliving its pages is the requirement, and declaration order is
	// what satisfies it -- that comment in `main()` is load-bearing.
	m_profile = off_the_record ? new QWebEngineProfile
	                           : new QWebEngineProfile(QStringLiteral("hydra"));
	// Stated rather than left to the default, because the default is the thing
	// that was wrong before and a reader deserves to see the intent.
	m_profile->setPersistentCookiesPolicy(
	  off_the_record ? QWebEngineProfile::NoPersistentCookies
	                 : QWebEngineProfile::AllowPersistentCookies);
	m_profile->setHttpCacheType(off_the_record ? QWebEngineProfile::MemoryHttpCache
	                                           : QWebEngineProfile::DiskHttpCache);
	if (off_the_record)
		qInfo("engine: off the record (%s): cookies, site storage and cache are in memory and end with this window",
		      m_profile->isOffTheRecord() ? "the engine agrees" : "THE ENGINE DOES NOT AGREE");
	// The profile's answer as well as each page's, for the pages no policy is
	// applied to: a probe, an extractor's hidden page, a popup's first moments.
	m_profile->settings()->setAttribute(
	  QWebEngineSettings::WebRTCPublicInterfacesOnly, true);
	// **The policy engine is the only decider, and a persistent profile was
	// about to quietly take that away.** `QWebEnginePage::permissionRequested`
	// fires only while a permission's state is `Ask`, and
	// `qtwebengine_view.cpp` answers every one of those by calling the shell's
	// decider and then `grant()`. Off the record, a grant died with the
	// process, so the question came back next time and the engine stored
	// nothing the shield did not know about.
	//
	// A named profile's default is to write that grant to disk. The engine
	// would then stop asking: a site the user later blocks in the shield keeps
	// the camera it was once given, `HYDRA_PERM_DEBUG` prints nothing, and
	// there is no screen anywhere in this app that lists or clears what
	// Chromium decided to remember. Two authorities, one of them invisible.
	//
	// `AskEveryTime` is not a new policy -- it is the behaviour that has always
	// been here, now that it has to be asked for rather than inherited from a
	// profile that could not remember anything.
	m_profile->setPersistentPermissionsPolicy(
	  QWebEngineProfile::PersistentPermissionsPolicy::AskEveryTime);

	// What this browser says it is. The reasoning, the trade and the measured
	// limitation are all in `user_agent.h`, beside the transformation, rather
	// than here -- this is the one line that applies it.
	m_engine_user_agent = m_profile->httpUserAgent();
	m_profile->setHttpUserAgent(
	  user_agent::corrected(m_profile->httpUserAgent()));
	// The hints, to agree with it. **From Qt 6.10 the full version list sets
	// the brand list too** (`PopulateBrandVersionLists`, read in the 6.10.0
	// and 6.12 sources); an older engine keeps its own brands, which contradict
	// the string, so that is worth a word.
	if (QWebEngineClientHints *hints = m_profile->clientHints()) {
		hints->setFullVersion(user_agent::claimed_full_version());
		hints->setFullVersionList(user_agent::claimed_brands(true));
		if (QVersionNumber::fromString(QLatin1String(qWebEngineVersion())) <
		        QVersionNumber(6, 10))
			qWarning("identity: QtWebEngine before 6.10 cannot set the brand list, so "
			         "Sec-CH-UA and navigator.userAgentData.brands still name the "
			         "engine's own Chromium");
	}

	// **And what languages it asks for, which was nothing at all.** Qt sets no
	// default and nothing here called for one, so every request went out
	// without `Accept-Language` -- measured by logging a real request's
	// headers, where every other one was present. `accept_language.h` has what
	// that costs and why the transformation is not a join.
	if (const QString langs = accept_language::system_header(); !langs.isEmpty())
		m_profile->setHttpAcceptLanguage(langs);

	// **A page asking to save something.** Nothing was connected to this, so
	// Chromium asked and got no answer, and Qt cancels an unaccepted request --
	// silently. Every download a page started did nothing at all, which is
	// indistinguishable from a page that ignored the click.
	//
	// The engine keeps the transfer rather than handing the url to
	// `download_manager`. That manager fetches a url itself, which is right
	// for a magnet or a stream the media dialog found, and wrong here: a page
	// download may be a `blob:` the page built in memory, or a url that means
	// nothing without the session's cookies. Refetching from outside the
	// engine gets a login page.
	QObject::connect(m_profile, &QWebEngineProfile::downloadRequested,
	                  m_profile, [this](QWebEngineDownloadRequest *d) {
		if (!d)
			return;

		// A `blob:` or `data:` has no network to leave by, and saving this page
		// is the engine writing what it holds, so neither is diverted.
		const QString scheme = d->url().scheme();
		if (m_download_divert && !d->isSavePageDownload() &&
		    (scheme == QLatin1String("http") || scheme == QLatin1String("https"))) {
			diverted_download out;
			out.url       = d->url();
			out.file_name = d->suggestedFileName();
			out.posted    = m_interceptor && m_interceptor->was_posted(d->url());
			const QString cookies = cookie_header_for(d->url());
			if (!cookies.isEmpty())
				out.headers.insert(QStringLiteral("Cookie"), cookies);
			out.headers.insert(QStringLiteral("User-Agent"), m_profile->httpUserAgent());
			if (QWebEnginePage *page = d->page())
				out.headers.insert(QStringLiteral("Referer"),
				                   page->url().toString(QUrl::FullyEncoded));
			if (m_download_divert(out)) {
				d->cancel();
				return;
			}
		}

		const QString dir =
		  QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
		QDir().mkpath(dir);
		const QString path = free_path(dir, d->suggestedFileName());
		d->setDownloadDirectory(QFileInfo(path).absolutePath());
		d->setDownloadFileName(QFileInfo(path).fileName());

		const QUrl url = d->url();
		// **One id for the whole download**, minted here because the shell
		// needs something that survives both notes and is not the url: two
		// downloads of one address are two downloads. Kept so Cancel in the
		// downloads window can reach this request.
		const quint64 eid = m_next_download_id++;
		m_engine_downloads.insert(eid, d);

		auto note = [this, d, eid, url, path](bool finished, bool ok,
		                                       const QString &why) {
			if (!m_download_note)
				return;
			engine_download e;
			e.id       = eid;
			e.url      = url;
			e.path     = path;
			e.received = d ? d->receivedBytes() : 0;
			e.total    = d && d->totalBytes() > 0 ? d->totalBytes() : -1;
			e.finished = finished;
			e.ok       = ok;
			e.lost     = !finished && d && d->state() == QWebEngineDownloadRequest::DownloadInterrupted;
			e.paused   = e.lost || (!finished && d && d->isPaused());
			e.why      = why;
			m_download_note(e);
		};
		note(/*finished=*/false, /*ok=*/false, QString());

		// **Progress, which the old note could not carry at all.** Without it
		// an adopted job draws a busy bar for the whole transfer: the manager
		// has no bytes to report and the window cannot tell an unknown total
		// from a stalled one.
		QObject::connect(d, &QWebEngineDownloadRequest::receivedBytesChanged, d,
		                  [note] { note(false, false, QString()); });
		QObject::connect(d, &QWebEngineDownloadRequest::isPausedChanged, d, [note] { note(false, false, QString()); });
		// **A connection lost for good is not "finished" to Qt**, as it can be
		// gone on with, so nothing said that the bytes had stopped: after the
		// engine's five tries the row said "Downloading" for ever.
		QObject::connect(d, &QWebEngineDownloadRequest::stateChanged, d,
		                  [note, url](QWebEngineDownloadRequest::DownloadState state) {
			if (state != QWebEngineDownloadRequest::DownloadInterrupted)
				return;
			qInfo("downloads: the engine lost the connection for a file of %s and has stopped trying",
			      qPrintable(url.host()));
			note(false, false, QString());
		});
		// Reported when it ends as well, either way: this feature exists
		// because a download that fails without saying so looks exactly like
		// one that was never started.
		QObject::connect(d, &QWebEngineDownloadRequest::isFinishedChanged, d,
		                  [this, d, eid, note] {
			const bool ok =
			  d->state() == QWebEngineDownloadRequest::DownloadCompleted;
			// **The engine's own sentence, not one composed here.** Qt turns
			// the interrupt reason into text and keeps it in step with its
			// own enum; a switch written here would be a second table to
			// maintain and would go quiet on a reason added later. Read only
			// on failure, since it reads "No error" otherwise and that is
			// not a thing to show anybody.
			note(/*finished=*/true, ok,
			      ok ? QString() : d->interruptReasonString());
			// The request is the profile's and is about to go; dropping the
			// entry keeps `cancel_engine_download` honest about what it can
			// still reach rather than holding a null QPointer for ever.
			m_engine_downloads.remove(eid);
		});
		d->accept();
	});

	m_interceptor = new qtwebengine_interceptor(m_filter);
	m_interceptor->set_engine_user_agent(m_engine_user_agent.toLatin1());
	m_profile->setUrlRequestInterceptor(m_interceptor);

	// The cookie filter is the same decision as any other request, so it goes
	// through the same shared filter; only unpacking Qt's FilterRequest is
	// specific to this backend.
	request_filter *f = m_filter;
	m_profile->cookieStore()->setCookieFilter(
	  [f](const QWebEngineCookieStore::FilterRequest &r) {
		  return f->allow_cookie(r.firstPartyUrl.host(), r.thirdParty);
	  });

	// **Watch what the engine stores, because it cannot be asked afterwards.**
	// `QWebEngineCookieStore` has `cookieAdded`/`cookieRemoved` and no reader,
	// so a stream's `Cookie` header can only come from having listened. The
	// filter above has already refused anything policy says no to, so what
	// arrives here is what the page was allowed to keep.
	//
	// **The cookie store is the context object, because this class is not a
	// QObject.** It cannot parent the jar or own a connection, so the store --
	// which lives exactly as long as the profile, and is deleted with it in the
	// destructor -- carries both. The lambdas capture `this`, which outlives the
	// profile for the same reason.
	//
	// **Started from what earlier runs kept**, which the store never
	// announces (stored_cookies.h): read from its file here, before a page
	// has made the engine open it.
	if (off_the_record) {
		m_cookies = new QNetworkCookieJar;
	} else {
		QString why;
		auto *jar = new seeded_cookie_jar;
		const QList<QNetworkCookie> kept = stored_cookies::read(
		  QDir(m_profile->persistentStoragePath()).filePath(QStringLiteral("Cookies")), &why);
		jar->seed(kept);
		m_cookies = jar;
		qInfo("cookies: %lld kept from earlier runs%s%s", qlonglong(kept.size()),
		      why.isEmpty() ? "" : "; ", qPrintable(why));
	}
	QWebEngineCookieStore *store = m_profile->cookieStore();
	QObject::connect(store, &QWebEngineCookieStore::cookieAdded, store,
	                  [this](const QNetworkCookie &c) {
		m_cookies->insertCookie(c);
	});
	QObject::connect(store, &QWebEngineCookieStore::cookieRemoved, store,
	                  [this](const QNetworkCookie &c) {
		m_cookies->deleteCookie(c);
	});

	if (g_resource_scheme) {
		m_resource_handler = new resource_scheme_handler;
		m_profile->installUrlSchemeHandler(k_resource_scheme, m_resource_handler);
	}

	// Links that are not pages (sec 11.4). Installed per scheme main() registered;
	// with none registered this does nothing and such links behave as before.
	if (!g_custom_schemes.isEmpty()) {
		m_scheme_handler = new magnet_scheme_handler;
		m_scheme_handler->on_url = [this](const QUrl &u) {
			if (m_external)
				m_external(u);
		};
		for (const QString &name : g_custom_schemes)
			m_profile->installUrlSchemeHandler(name.toUtf8(), m_scheme_handler);
	}
}

void qtwebengine_factory::set_external_url_handler(external_url_handler fn) {
	m_external = std::move(fn);
}

void qtwebengine_factory::set_download_handler(download_note fn) {
	m_download_note = std::move(fn);
}

void qtwebengine_factory::set_download_divert(download_divert fn) {
	m_download_divert = std::move(fn);
}

bool qtwebengine_factory::pause_engine_download(quint64 id, bool pause) {
	const auto it = m_engine_downloads.constFind(id);
	if (it == m_engine_downloads.cend() || !*it)
		return false;
	pause ? (*it)->pause() : (*it)->resume();
	return true;
}

bool qtwebengine_factory::cancel_engine_download(quint64 id) {
	// **An unknown id is the ordinary answer, not a failure.** A download that
	// finished a moment before the person pressed Cancel is gone from the map,
	// and so is one whose request the profile has already destroyed -- which
	// is what the QPointer catches. Both are "there is nothing to stop".
	const auto it = m_engine_downloads.constFind(id);
	if (it == m_engine_downloads.cend() || !*it)
		return false;
	(*it)->cancel();
	return true;
}

namespace {

// One clear in flight.
//
// It has to outlive the call that started it, because not one of the three
// stores empties synchronously and the three answer in three different ways:
// `clearHttpCache()` answers with `clearHttpCacheCompleted`, `deleteAllCookies()`
// answers with one `cookieRemoved` per cookie and no "that was the last one",
// and `clearAllVisitedLinks()` answers with nothing whatsoever. So this owns
// the connections, the counting and the two timers, and reports once.
//
// **Counting the removals is what makes the report evidence rather than a
// claim.** "The call returned" says only that Qt accepted the request. A
// number that came from watching cookies leave is a measurement, and it is the
// difference between a dialog that says "cleared" and one that says what went.
class clear_run : public QObject {
public:
	clear_run(QWebEngineProfile *profile, web_view_factory::clear_note done)
	  : QObject(profile), m_profile(profile), m_done(std::move(done)) {}

	void start(const web_view_factory::browsing_data &what) {
		using state = web_view_factory::clear_state;

		// Both timers exist before anything is asked to clear. A removal
		// notification arriving during `deleteAllCookies()` would otherwise
		// reach a null settle timer, and the ordering that makes that
		// impossible is Chromium's rather than ours.
		m_settle = new QTimer(this);
		m_settle->setSingleShot(true);
		connect(m_settle, &QTimer::timeout, this, [this] {
			m_settled = true;
			m_cookies_pending = false;
			m_report.cookies = m_report.cookies_removed > 0
			  ? web_view_factory::clear_state::done
			  // Nothing was seen to go. That is the truthful answer whether the
			  // jar was empty or the store never told us, and the two cannot be
			  // told apart from here, so the note says so rather than the state
			  // claiming more than was observed.
			  : web_view_factory::clear_state::unconfirmed;
			if (m_report.cookies_removed == 0)
				m_report.notes << QStringLiteral(
				  "Cookies: none were seen to go. Either there were none, or "
				  "the store had none loaded to report on.");
			maybe_report();
		});

		// **A deadline, so that a report always arrives.** A clear that never
		// answers leaves a dialog saying "Clearing..." for ever, which is the
		// silence this feature was added to remove, wearing a progress
		// message.
		auto *deadline = new QTimer(this);
		deadline->setSingleShot(true);
		connect(deadline, &QTimer::timeout, this, [this] { report_now(); });
		deadline->start(k_deadline_ms);

		if (what.visited_links) {
			// No completion signal and no count anywhere in the Qt API, so
			// this is `unconfirmed` for ever. Saying `done` would be inventing
			// a fact about work nobody can observe.
			m_profile->clearAllVisitedLinks();
			m_report.visited_links = state::unconfirmed;
			m_report.notes << QStringLiteral(
			  "Visited links: the engine was told to drop them. Qt reports no "
			  "completion for this one, so it is not confirmed here.");
		}

		if (what.cache) {
			m_cache_pending = true;
			connect(m_profile, &QWebEngineProfile::clearHttpCacheCompleted,
			         this, [this] {
				m_cache_pending = false;
				m_report.cache = state::done;
				maybe_report();
			});
			m_profile->clearHttpCache();
		}

		if (what.cookies) {
			m_cookies_pending = true;
			m_report.cookies_removed = 0;
			QWebEngineCookieStore *store = m_profile->cookieStore();
			connect(store, &QWebEngineCookieStore::cookieRemoved, this,
			         [this](const QNetworkCookie &) {
				++m_report.cookies_removed;
				// Each removal pushes the settle window out, so a long jar
				// does not get cut off part-way through being counted.
				m_settle->start(k_settle_ms);
			});
			// The store only notifies about a jar it has loaded; a profile
			// whose pages have not been visited this run may not have loaded
			// one yet, and deleting from it would then be silent and
			// uncountable.
			store->loadAllCookies();
			store->deleteAllCookies();
		}

		if (m_cookies_pending)
			m_settle->start(k_settle_ms);
		else
			m_settled = true;

		// Nothing asked for, or nothing that waits: answer at once rather than
		// after the settle window, so a caller is not made to wait on work that
		// was never started.
		if (!m_cookies_pending && !m_cache_pending)
			QTimer::singleShot(0, this, [this] { report_now(); });
	}

private:
	// Long enough that a jar of a few hundred cookies is counted in one window
	// -- the removals arrive in a burst -- and short enough that a person who
	// pressed a button gets an answer while still looking at it.
	static constexpr int k_settle_ms   = 500;
	static constexpr int k_deadline_ms = 10000;

	void maybe_report() {
		if (m_settled && !m_cache_pending)
			report_now();
	}

	void report_now() {
		if (m_reported)
			return;
		m_reported = true;
		using state = web_view_factory::clear_state;
		// Whatever was still in flight when the deadline arrived is reported
		// as unconfirmed, not as done. It may well have finished afterwards;
		// what is certain is that nobody here saw it.
		if (m_cache_pending) {
			m_report.cache = state::unconfirmed;
			m_report.notes << QStringLiteral(
			  "Cached files: the engine did not report the clear finished "
			  "within ten seconds. It may still be running.");
		}
		if (m_cookies_pending) {
			m_report.cookies = state::unconfirmed;
			m_report.notes << QStringLiteral(
			  "Cookies: still being removed after ten seconds; the count is "
			  "what had gone by then.");
		}
		if (m_done)
			m_done(m_report);
		deleteLater();
	}

	QWebEngineProfile           *m_profile = nullptr;
	web_view_factory::clear_note m_done;
	web_view_factory::clear_report m_report;
	QTimer *m_settle = nullptr;
	bool m_cache_pending   = false;
	bool m_cookies_pending = false;
	bool m_settled         = false;
	bool m_reported        = false;
};

}  // namespace

void qtwebengine_factory::clear_browsing_data(const browsing_data &what,
                                               clear_note done) {
	if (!m_profile) {
		clear_report r;
		r.notes << QStringLiteral("There is no web engine profile to clear.");
		if (done)
			done(r);
		return;
	}

	// **What this does not clear, said out loud rather than left to be
	// discovered.** localStorage, IndexedDB and service-worker storage are
	// where a lot of what people mean by "still logged in" actually lives, and
	// Qt 6.8 exposes no call that empties them: `QWebEngineProfile` offers
	// exactly `clearHttpCache`, `clearAllVisitedLinks` and `clearVisitedLinks`,
	// and `QWebEngineCookieStore` offers `deleteAllCookies` and
	// `deleteSessionCookies`. Chromium's own BrowsingDataRemover is not
	// wrapped. Deleting the files instead was rejected: on Linux an unlink
	// succeeds against a database the engine still has open, so the engine
	// keeps writing to a file nothing can reach and the directory comes back
	// inconsistent -- a corrupted profile in exchange for a checkbox.
	//
	// So the note names the gap and the directory, because a person who needs
	// it gone can quit and delete it, and cannot do that without being told.
	if (what.cookies) {
		auto *run = new clear_run(m_profile, [this, done](
		    const clear_report &r) {
			clear_report out = r;
			out.notes << QString(
			  "Site data (localStorage, IndexedDB, service workers) is not "
			  "cleared: Qt 6.8 has no call for it, and deleting the files "
			  "under a running engine corrupts the profile. It is in %1.")
			  .arg(m_profile ? m_profile->persistentStoragePath() : QString());
			if (done)
				done(out);
		});
		run->start(what);
		return;
	}

	auto *run = new clear_run(m_profile, std::move(done));
	run->start(what);
}


qtwebengine_factory::~qtwebengine_factory() {
	// Hooks off first: the interceptor is about to be deleted and the profile
	// must not be left holding a pointer to it for even one statement.
	if (m_profile) {
		m_profile->setUrlRequestInterceptor(nullptr);
		m_profile->cookieStore()->setCookieFilter(nullptr);
	}
	delete m_interceptor;

	// **The scheme handler was leaked, and it held a pointer to this.**
	// `installUrlSchemeHandler` does not take ownership -- it watches the
	// handler's `destroyed` and forgets it then -- so nothing deleted this and
	// one object per factory stayed for the life of the process. Harmless on
	// its own; less so because its `on_url` captures `this`, so after the
	// factory goes the handler is an object with a dangling capture that
	// nothing can reach only because the profile that dispatched to it is
	// about to go too. Deleting it here removes both, and it goes before the
	// profile so the profile is still there to notice.
	delete m_scheme_handler;
	m_scheme_handler = nullptr;

	// **Ours now, so we delete it** -- it used to be Qt's default profile,
	// which must not be deleted. It is only safe once every page using it has
	// gone, and what makes that true is not the order two locals happen to be
	// declared in: `main_window`'s constructor takes the factory, so a window
	// cannot be declared before one. All 31 call sites in the tree are locals
	// in that shape, and locals are destroyed in reverse order, so the window
	// goes first by construction rather than by convention.
	//
	// The comment here used to credit `main()`'s declaration order, which reads
	// as something a person could reverse and get wrong. They cannot, while the
	// constructor takes a pointer. What would break it is a factory allocated
	// on the heap and deleted early, or one whose scope is narrower than a view
	// it made -- and no caller does either.
	delete m_profile;
	m_profile = nullptr;

	// **After the profile, because the cookie handlers read the jar until the
	// store goes.** Deleted first, a cookie the engine dropped on the way out
	// reached `m_cookies->deleteCookie` through a null pointer: Hydra died with
	// 139 on exit after three of six visits to a real site (2026-11-06).
	// Unparented, as this class is not a QObject, so nothing else deletes it.
	delete m_cookies;
	m_cookies = nullptr;
}

QString qtwebengine_factory::cookie_header_for(const QUrl &url) const {
	if (!m_cookies)
		return QString();
	// `cookiesForUrl` is what makes the jar worth using: it applies the domain
	// suffix, the path prefix, `secure` and expiry, which is the fiddly part and
	// not this project's to re-implement.
	const QList<QNetworkCookie> ours = cookies_for(url);
	QStringList pairs;
	for (const QNetworkCookie &c : ours)
		pairs << QString::fromUtf8(c.name()) + QLatin1Char('=') +
		          QString::fromUtf8(c.value());
	return pairs.join(QStringLiteral("; "));
}

QList<QNetworkCookie> qtwebengine_factory::cookies_for(const QUrl &url) const {
	return m_cookies ? m_cookies->cookiesForUrl(url) : QList<QNetworkCookie>();
}

void qtwebengine_factory::forget_cookies() {
	if (!m_cookies)
		return;
	// **Replaced rather than emptied**, because `setAllCookies` is protected --
	// it is there for subclasses -- and a fresh jar is unarguably empty where a
	// subclass written to reach one method would be a class to explain. The
	// handlers above read `m_cookies` when they run, so they follow the new one.
	delete m_cookies;
	m_cookies = new QNetworkCookieJar;
}

web_view_backend *qtwebengine_factory::create_view(QWidget *parent) {
	return new qtwebengine_view(m_profile, parent);
}

// The profile's, rather than recomputing it: this is the string the engine
// actually sends, so anything fetching alongside it says the same thing even
// if the transformation above changes.
QString qtwebengine_factory::user_agent() const {
	return m_profile ? m_profile->httpUserAgent() : QString();
}

void qtwebengine_factory::set_push_enabled(bool on) {
	if (!m_profile || m_profile->isPushServiceEnabled() == on)
		return;
	m_profile->setPushServiceEnabled(on);
	qInfo("push: the push service is %s", on ? "on: a site allowed notifications may subscribe, "
	                                           "and Google's push service is reached once one does"
	                                         : "off: no site is woken while none of its pages is open");
}

void qtwebengine_factory::set_spelling(const QStringList &dictionaries) {
	if (!m_profile || (m_profile->isSpellCheckEnabled() == !dictionaries.isEmpty() &&
	                   m_profile->spellCheckLanguages() == dictionaries))
		return;
	m_profile->setSpellCheckLanguages(dictionaries);
	m_profile->setSpellCheckEnabled(!dictionaries.isEmpty());
	qInfo("spelling: %s", dictionaries.isEmpty() ? "not checked"
	                                             : qPrintable("checked with " + dictionaries.join(", ")));
}

bool qtwebengine_factory::push_enabled() const {
	return m_profile && m_profile->isPushServiceEnabled();
}
