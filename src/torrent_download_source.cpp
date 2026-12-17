#include "torrent_download_source.h"
#include "data_dirs.h"
#include "download_route.h"
#include "reply_cap.h"

#include <QDir>
#include <QElapsedTimer>
#include <QList>
#include <QSet>
#include <QFile>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>

/// @pkg_optional libtorrent-rasterbar defines HYDRA_HAVE_LIBTORRENT
//
// **The qualified name, never the bare `libtorrent`.** Two unrelated
// projects install a .pc by that name and the bare one resolves to
// rakshasa's, which has a different API -- a trap the top-level Makefile
// records as one a build system has to get right. Written beside the
// include, it is right for whichever build system reads it.
#ifdef CONFIG_TORRENT

#include <libtorrent/add_torrent_params.hpp>
#include <libtorrent/alert_types.hpp>
#include <libtorrent/load_torrent.hpp>
#include <libtorrent/magnet_uri.hpp>
#include <libtorrent/operations.hpp>
#include <libtorrent/read_resume_data.hpp>
#include <libtorrent/session.hpp>
#include <libtorrent/session_params.hpp>
#include <libtorrent/settings_pack.hpp>
#include <libtorrent/torrent_flags.hpp>
#include <libtorrent/torrent_handle.hpp>
#include <libtorrent/torrent_info.hpp>
#include <libtorrent/file_storage.hpp>
#include <libtorrent/torrent_info.hpp>
#include <libtorrent/torrent_status.hpp>
#include <libtorrent/write_resume_data.hpp>

#include <memory>
#include <vector>

namespace lt = libtorrent;

struct torrent_download_source::impl {
	std::unique_ptr<lt::session> session;
	// libtorrent identifies a torrent by handle; the manager identifies a job
	// by int. Handles arrive back on alerts, so both directions are needed.
	QHash<quint32, int>          job_of_handle;
	QHash<int, lt::torrent_handle> handle_of_job;
	QHash<int, QString>          save_path;
	QSet<int>                    completed;   // reached seeding, not yet released
	QSet<int>                    files_sent;  // file list emitted once per job
	QSet<int>                    streaming;   // jobs asked to prioritise playback
	QHash<int, lt::file_index_t> primary_file;// which file Watch is aiming at
	QList<int>                   pending;     // async_add_torrent in flight, FIFO
	// Info-hashes whose resume file could not be written. Said once each: the
	// alert arrives on every save and on completion, so a per-alert warning
	// would fill a log with one sentence.
	QSet<QString>                resume_unwritten;
	// Interfaces libtorrent refused to listen on. Said once each, and cleared
	// when the setting changes: `listen_interfaces` is a string somebody typed,
	// so a new value deserves a fresh answer, and a machine with several
	// addresses posts one alert per address per operation.
	QSet<QString>                listen_failed;
	// When the listen setting was last applied, and whether the one-shot
	// "is anything listening at all" check has run for it. Binding is
	// asynchronous, so the question cannot be asked at the moment the setting
	// is applied -- and it has to be asked, because the silent case below
	// produces no alert to hang a warning on.
	QElapsedTimer                listen_since;
	bool                         listen_checked = true;
};

bool torrent_download_source::available() { return true; }

#else   // ------------------------------------------------------------ stub --

struct torrent_download_source::impl {};
bool torrent_download_source::available() { return false; }

#endif

torrent_download_source::torrent_download_source(QObject *parent)
  : download_source(parent) {
	m_d = new impl;
	m_state_dir = QDir(data_dirs::data())
	                   .filePath("torrents");

	m_net = new QNetworkAccessManager(this);
	m_net->setTransferTimeout(60000);   // a bound on silence; Qt sets none

	// libtorrent works on its own threads and reports through alerts. Draining
	// them here keeps every signal on the GUI thread, where the manager lives.
	m_poll = new QTimer(this);
	m_poll->setInterval(500);
	connect(m_poll, &QTimer::timeout, this, &torrent_download_source::poll_alerts);
	if (available())
		m_poll->start();
}

// Not in the constructor, and that is a privacy property rather than a saving.
// A session joins the DHT, multicasts on the LAN and asks the router to open a
// port the moment it exists, and the source is built at every launch: a browser
// nobody has used a torrent in was doing all of it, before the sec 11.4 consent
// that says what a torrent exposes. `start` is reached only past that consent.
bool torrent_download_source::start_session() {
#ifndef CONFIG_TORRENT
	return false;
#else
	if (m_d->session)
		return true;

	lt::settings_pack sp;

	// Only ask for the alerts we act on. The default mask is chatty, and every
	// alert we do not read is work done for nothing.
	sp.set_int(lt::settings_pack::alert_mask,
	            lt::alert_category::status | lt::alert_category::error |
	            lt::alert_category::storage);

	// sec 11.4: the caps are the whole point of the connection-scaling argument,
	// so set them deliberately rather than inheriting a desktop-GUI default.
	sp.set_int(lt::settings_pack::connections_limit, m_global_limit);
	sp.set_int(lt::settings_pack::active_downloads, -1);
	sp.set_int(lt::settings_pack::active_seeds, -1);
	sp.set_int(lt::settings_pack::active_limit, -1);

	// The reason rasterbar was chosen (sec 11.4). uTP's LEDBAT congestion control
	// yields to competing traffic, so a torrent does not starve the browser it
	// is running inside. Explicit because it is load-bearing, not incidental.
	sp.set_bool(lt::settings_pack::enable_outgoing_utp, true);
	sp.set_bool(lt::settings_pack::enable_incoming_utp, true);

	// Peer discovery that makes a magnet link work without configuration.
	sp.set_bool(lt::settings_pack::enable_dht, true);
	sp.set_bool(lt::settings_pack::enable_lsd, true);

	// Port mapping is a security posture change -- asking the router to open a
	// hole (sec 11.4). On by default because inbound connectivity is most of what
	// makes a swarm usable; the consent note says so while it is on, and it is a
	// setting.
	sp.set_bool(lt::settings_pack::enable_upnp, maps_ports());
	sp.set_bool(lt::settings_pack::enable_natpmp, maps_ports());

	sp.set_str(lt::settings_pack::user_agent, "Hydra/0.1 libtorrent/2.0");

	// What the settings already said, so the first socket is the right one:
	// applied afterwards, the session would open on every interface and start
	// the DHT from the default route before hearing about the VPN.
	const QString listen = effective_listen();
	if (!listen.isEmpty()) {
		sp.set_str(lt::settings_pack::listen_interfaces, listen.toStdString());
		sp.set_str(lt::settings_pack::outgoing_interfaces,
		            outgoing_interfaces_for(listen).toStdString());
		m_d->listen_since.restart();
		m_d->listen_checked = false;
	}

	m_d->session = std::make_unique<lt::session>(lt::session_params(sp));
	return bool(m_d->session);
#endif
}

bool torrent_download_source::session_running() const {
#ifdef CONFIG_TORRENT
	return bool(m_d->session);
#else
	return false;
#endif
}

torrent_download_source::~torrent_download_source() {
#ifdef CONFIG_TORRENT
	if (m_d->session) {
		save_all_resume_data();
		// Draining once gives the save_resume_data alerts a chance to land.
		poll_alerts();
	}
#endif
	delete m_d;
}

QStringList torrent_download_source::url_schemes() {
	return available() ? QStringList{ "magnet" } : QStringList{};
}

source_capabilities torrent_download_source::capabilities() const {
	source_capabilities c;
	c.resumable            = true;
	// pause()/unpause() are overridden here; see `pausable` for why this is
	// not inferred from the line above.
	c.pausable             = true;
	c.seeds                = true;
	c.multi_file           = true;
	c.chooses_files        = true;
	c.public_participation = true;
	// Several swarms at once is the normal case; serializing torrents would
	// mean a swarm that is not connected, which is a swarm not downloading.
	c.max_concurrent       = 8;
	c.streamable           = true;   // sequential + deadlines make it playable
	const QString route = download_route::shared().interface_name();
	c.participation_note   = route.isEmpty()
	  ? "A torrent is not a private download. Your IP address is announced to "
	    "the tracker and to every peer in the swarm, and peers can see what you "
	    "are fetching. " +
	    QString(maps_ports() ? "Hydra asks your router to open a port for it. " : "") +
	    "Hydra does not tunnel this — if you want it hidden, set up a VPN or proxy "
	    "at the system level, and choose it under Settings ▸ Downloads."
	  : QString("A torrent is not a private download. The address of %1, which "
	            "downloads are set to use, is announced to the tracker and to "
	            "every peer in the swarm, and peers can see what you are "
	            "fetching. If %1 is a VPN that address is the VPN's, not "
	            "yours.").arg(route);
	return c;
}

bool torrent_download_source::accepts(const QUrl &url, QString *why_not) const {
	if (!available()) {
		if (why_not)
			*why_not = "This build has no BitTorrent support.";
		return false;
	}
	if (url.scheme().compare("magnet", Qt::CaseInsensitive) == 0)
		return true;
	if (url.path().endsWith(".torrent", Qt::CaseInsensitive))
		return true;
	if (why_not)
		*why_not = "Not a magnet link or .torrent file.";
	return false;
}

bool torrent_download_source::claims_name(const QUrl &url, const QString &file_name) const {
	const QString scheme = url.scheme().toLower();
	return available() && file_name.endsWith(".torrent", Qt::CaseInsensitive) &&
	       (scheme == "http" || scheme == "https");
}

// Resume data is keyed by **info-hash**, never by job id. Job ids are handed
// out by the manager starting from 1 in each session, so a file named after one
// would be loaded by an unrelated torrent after a restart -- resurrecting some
// previous download's piece state onto a new job. The info-hash is the identity
// of the content itself and is the only stable name available.
QString torrent_download_source::resume_path(const QString &info_hash) const {
	return QDir(m_state_dir).filePath(info_hash + ".resume");
}

#ifdef CONFIG_TORRENT
QString torrent_download_source::hash_string(const lt::info_hash_t &ih) {
	const lt::sha1_hash h = ih.get_best();
	return QByteArray(h.data(), int(h.size())).toHex();
}
#endif

void torrent_download_source::set_state_directory(const QString &dir) {
	m_state_dir = dir;
}

void torrent_download_source::set_connection_limits(int global, int per_torrent) {
	m_global_limit  = global;
	m_torrent_limit = per_torrent;
#ifdef CONFIG_TORRENT
	if (m_d->session) {
		lt::settings_pack sp;
		sp.set_int(lt::settings_pack::connections_limit, global);
		m_d->session->apply_settings(sp);
	}
	for (auto it = m_d->handle_of_job.cbegin(); it != m_d->handle_of_job.cend(); ++it)
		if (it.value().is_valid())
			it.value().set_max_connections(per_torrent);
#endif
}

void torrent_download_source::set_listen_interfaces(const QString &interfaces) {
	m_listen_interfaces = interfaces;
#ifdef CONFIG_TORRENT
	// A new setting gets a fresh answer, including the same complaint again if
	// it is still wrong. Without this, fixing the value and then breaking it
	// the same way in one session would be silent the second time.
	m_d->listen_failed.clear();
	const QString listen = effective_listen();
	if (m_d->session && (!listen.isEmpty() || m_applied_route)) {
		m_d->listen_since.restart();
		m_d->listen_checked = false;
		// Leaving a route with no setting of its own to fall back on is
		// libtorrent's default again, which is not the same as saying nothing.
		const QString wanted = listen.isEmpty()
		  ? QStringLiteral("0.0.0.0:6881,[::]:6881") : listen;
		m_applied_route = !download_route::shared().interface_name().isEmpty();
		lt::settings_pack sp;
		sp.set_str(lt::settings_pack::listen_interfaces, wanted.toStdString());
		// `listen_interfaces` covers incoming connections, outgoing uTP,
		// trackers and the DHT. Outgoing TCP, which is how most peers are
		// reached, is this setting, and left empty it takes the system's route:
		// the settings page promises a named VPN keeps the traffic on it, and
		// where the tunnel is not the default route peers were dialled from the
		// real address. test_torrent reads the address a seeder sees.
		sp.set_str(lt::settings_pack::outgoing_interfaces,
		            outgoing_interfaces_for(wanted).toStdString());
		sp.set_bool(lt::settings_pack::enable_upnp, maps_ports());
		sp.set_bool(lt::settings_pack::enable_natpmp, maps_ports());
		m_d->session->apply_settings(sp);
	}
#endif
}

void torrent_download_source::route_changed() {
	set_listen_interfaces(m_listen_interfaces);
}

QString torrent_download_source::effective_listen() const {
	const QString device = download_route::shared().interface_name();
	return device.isEmpty() ? m_listen_interfaces
	                        : download_route::listen_on(device, m_listen_interfaces);
}

// **Never through a route.** The router a port mapping asks is the one on the
// ordinary connection, so it would open a hole for traffic that does not come
// that way, and tell that router a torrent is running.
bool torrent_download_source::maps_ports() const {
	return m_port_mapping && !download_route::shared().bound();
}

QString torrent_download_source::outgoing_interfaces_for(const QString &listen) {
	QStringList out;
	for (const QString &entry : listen.split(',', Qt::SkipEmptyParts)) {
		QString name = entry.trimmed();
		if (name.startsWith('[')) {
			// `[::1]:6881`: the outgoing list takes IPv6 without its brackets.
			const qsizetype close = name.indexOf(']');
			name = name.mid(1, close < 0 ? -1 : close - 1);
		} else {
			name = name.section(':', 0, 0);
		}
		if (name == "0.0.0.0" || name == "::")
			return {};
		if (!name.isEmpty() && !out.contains(name))
			out << name;
	}
	return out.join(',');
}

void torrent_download_source::set_port_mapping(bool on) {
	m_port_mapping = on;
#ifdef CONFIG_TORRENT
	if (m_d->session) {
		lt::settings_pack sp;
		sp.set_bool(lt::settings_pack::enable_upnp, maps_ports());
		sp.set_bool(lt::settings_pack::enable_natpmp, maps_ports());
		m_d->session->apply_settings(sp);
	}
#endif
}

bool torrent_download_source::session_maps_ports() const {
#ifdef CONFIG_TORRENT
	return m_d->session && m_d->session->get_settings().get_bool(
	                         lt::settings_pack::enable_upnp);
#else
	return false;
#endif
}

QString torrent_download_source::session_listen() const {
#ifdef CONFIG_TORRENT
	if (m_d->session)
		return QString::fromStdString(m_d->session->get_settings().get_str(
		                                lt::settings_pack::listen_interfaces));
#endif
	return {};
}

QString torrent_download_source::session_outgoing() const {
#ifdef CONFIG_TORRENT
	if (m_d->session)
		return QString::fromStdString(m_d->session->get_settings().get_str(
		                                lt::settings_pack::outgoing_interfaces));
#endif
	return {};
}

void torrent_download_source::set_seed_ratio(double ratio) { m_seed_ratio = ratio; }

void torrent_download_source::set_sequential(bool on) {
	m_sequential = on;
#ifdef CONFIG_TORRENT
	for (auto it = m_d->handle_of_job.cbegin(); it != m_d->handle_of_job.cend(); ++it) {
		if (!it.value().is_valid())
			continue;
		if (on)
			it.value().set_flags(lt::torrent_flags::sequential_download);
		else
			it.value().unset_flags(lt::torrent_flags::sequential_download);
	}
#endif
}

void torrent_download_source::report(int job_id, download_state state,
                                      const QString &detail) {
	download_progress p;
	p.state  = state;
	p.detail = detail;
	emit progressed(job_id, p);
}

// ---------------------------------------------------------------------------

bool torrent_download_source::start(const download_request &req, QString *error) {
#ifndef CONFIG_TORRENT
	Q_UNUSED(req)
	if (error)
		*error = "This build has no BitTorrent support.";
	return false;
#else
	// libtorrent would only sit there with no peers, which reads as a dead
	// swarm: nothing leaves, and nothing says why.
	if (!download_route::shared().ready(error))
		return false;

	if (!start_session()) {
		if (error)
			*error = "The BitTorrent session failed to start.";
		return false;
	}
	QDir().mkpath(m_state_dir);
	QDir().mkpath(req.directory);

	// A .torrent behind an http(s) URL has to be fetched before it can be
	// added -- libtorrent 2.0 does not fetch them itself. A magnet needs no
	// fetch, which is why it is the fast path.
	if (req.url.scheme().compare("magnet", Qt::CaseInsensitive) != 0 &&
	    (req.url.scheme().startsWith("http"))) {
		fetch_torrent_file(req);
		report(req.id, download_state::resolving, "fetching .torrent");
		return true;
	}

	lt::add_torrent_params atp;
	if (!add_params(req, &atp, error))
		return false;

	m_d->save_path.insert(req.id, req.directory);
	m_d->pending.push_back(req.id);

	// Report a name now if the URI carried one. A magnet's `dn` parameter is
	// exactly that, and without it the list has nothing to show but the raw
	// magnet string until metadata arrives -- which can be a long wait on a
	// cold swarm. Naming is the source's job, not the UI's: the window must
	// not have to know what a magnet link looks like.
	download_progress p;
	p.state  = download_state::resolving;
	p.detail = req.url.scheme() == "magnet" ? "fetching metadata" : "checking files";
	if (!atp.name.empty())
		p.path = QDir(req.directory).filePath(QString::fromStdString(atp.name));

	m_d->session->async_add_torrent(std::move(atp));
	emit progressed(req.id, p);
	return true;
#endif
}

// Fills an add_torrent_params for `req`. `atp_ptr` is void* so the header does
// not have to name a libtorrent type -- the seam's rule is that nothing above
// download_source knows what transport this is, and that is cheapest to keep
// true if the header stays clean.
bool torrent_download_source::add_params(const download_request &req,
                                          void *atp_ptr, QString *error) {
#ifndef CONFIG_TORRENT
	Q_UNUSED(req) Q_UNUSED(atp_ptr) Q_UNUSED(error)
	return false;
#else
	auto *atp = static_cast<lt::add_torrent_params *>(atp_ptr);

	// Parse first. The info-hash the URI yields is what names the resume file,
	// so it has to be known before there is anywhere to look.
	{
		if (req.url.scheme().compare("magnet", Qt::CaseInsensitive) == 0) {
			lt::error_code ec;
			*atp = lt::parse_magnet_uri(req.url.toString().toStdString(), ec);
			if (ec) {
				if (error)
					*error = QString("Bad magnet link: %1")
					              .arg(QString::fromStdString(ec.message()));
				return false;
			}
		} else {
			// A local .torrent file.
			const QString path = req.url.isLocalFile() ? req.url.toLocalFile()
			                                           : req.url.toString();
			if (!QFile::exists(path)) {
				if (error)
					*error = "No such .torrent file: " + path;
				return false;
			}
			try {
				*atp = lt::load_torrent_file(path.toStdString());
			} catch (const std::exception &e) {
				if (error)
					*error = QString("Unreadable .torrent: %1").arg(e.what());
				return false;
			}
		}
	}

	// Now that the identity is known, layer any saved state on top. Resume
	// data carries the info-hash, the file priorities and what is already on
	// disk, so it wins over the freshly parsed URI where they overlap.
	const QString hash = hash_string(atp->info_hashes);
	const QString rp   = resume_path(hash);
	if (!hash.isEmpty() && QFile::exists(rp)) {
		QFile f(rp);
		if (f.open(QIODevice::ReadOnly)) {
			const QByteArray blob = f.readAll();
			lt::error_code ec;
			lt::add_torrent_params resumed =
			  lt::read_resume_data({blob.constData(), blob.size()}, ec);
			// Only accept it if it is genuinely the same content. A corrupt or
			// stale file must not silently redirect the download.
			if (!ec && hash_string(resumed.info_hashes) == hash) {
				if (!resumed.ti && atp->ti)
					resumed.ti = atp->ti;
				*atp = std::move(resumed);
			}
		}
	}

	atp->save_path = req.directory.toStdString();
	if (m_sequential)
		atp->flags |= lt::torrent_flags::sequential_download;
	return true;
#endif
}

void torrent_download_source::fetch_torrent_file(const download_request &req) {
#ifdef CONFIG_TORRENT
	// **With what the page's request carried** -- its cookie, referer and
	// agent -- since a .torrent is as often behind a sign-in as any download;
	// fetched bare, the sign-in page came back and was "not a torrent".
	QNetworkRequest get(req.url);
	for (auto it = req.headers.cbegin(); it != req.headers.cend(); ++it)
		get.setRawHeader(it.key().toUtf8(), it.value().toUtf8());
	// A server that accepts and never answers would otherwise leave the
	// download waiting for its .torrent for ever: Qt sets no bound.
	get.setTransferTimeout(30000);
	download_route::shared().apply(m_net);
	QNetworkReply *reply = m_net->get(get);
	// The timeout above ends a server that stops; this ends one that does not.
	// libtorrent refuses a .torrent past ten million bytes anyway
	// (`load_torrent_limits::max_buffer_size`), so reading more is only memory.
	cap_reply(reply, 10000000);
	const download_request copy = req;
	connect(reply, &QNetworkReply::finished, this, [this, reply, copy] {
		reply->deleteLater();
		if (reply->error() != QNetworkReply::NoError) {
			emit finished(copy.id, false,
			               "Could not fetch the .torrent: " + reply_error(reply));
			return;
		}
		const QByteArray blob = reply->readAll();
		lt::add_torrent_params atp;
		try {
			atp = lt::load_torrent_buffer({blob.constData(), blob.size()});
		} catch (const std::exception &e) {
			emit finished(copy.id, false,
			               QString("That file is not a torrent: %1").arg(e.what()));
			return;
		}
		atp.save_path = copy.directory.toStdString();
		if (m_sequential)
			atp.flags |= lt::torrent_flags::sequential_download;
		m_d->save_path.insert(copy.id, copy.directory);
		m_d->pending.push_back(copy.id);
		m_d->session->async_add_torrent(std::move(atp));
		report(copy.id, download_state::resolving, "checking files");
	});
#else
	Q_UNUSED(req)
#endif
}

void torrent_download_source::cancel(int id) {
#ifdef CONFIG_TORRENT
	auto it = m_d->handle_of_job.find(id);
	if (it == m_d->handle_of_job.end()) {
		// Cancelled before the add landed. The pending entry must go too, or
		// every later add_torrent_alert is matched to the wrong job.
		m_d->pending.removeAll(id);
		m_d->save_path.remove(id);
		emit finished(id, false, "Cancelled.");
		return;
	}
	if (it.value().is_valid()) {
		m_d->job_of_handle.remove(it.value().id());
		// Keep the partial data: cancel means "stop", and a half-finished
		// download the user might resume is worth more than a tidy directory.
		m_d->session->remove_torrent(it.value());
	}
	m_d->handle_of_job.erase(it);
	m_d->completed.remove(id);
	emit finished(id, false, "Cancelled.");
#else
	emit finished(id, false, "This build has no BitTorrent support.");
#endif
}

void torrent_download_source::pause(int id) {
#ifdef CONFIG_TORRENT
	auto it = m_d->handle_of_job.find(id);
	if (it != m_d->handle_of_job.end() && it.value().is_valid()) {
		it.value().unset_flags(lt::torrent_flags::auto_managed);
		it.value().pause();
		report(id, download_state::paused, "paused");
	}
#else
	Q_UNUSED(id)
#endif
}

void torrent_download_source::unpause(int id) {
#ifdef CONFIG_TORRENT
	auto it = m_d->handle_of_job.find(id);
	if (it != m_d->handle_of_job.end() && it.value().is_valid()) {
		it.value().set_flags(lt::torrent_flags::auto_managed);
		it.value().resume();
		report(id, download_state::running, QString());
	}
#else
	Q_UNUSED(id)
#endif
}

#ifdef CONFIG_TORRENT
namespace {

// Map one of the job's reported file paths back to its index. The reported
// paths come from file_storage::file_path(), so comparing against the same
// call is exact rather than a guess at path normalisation.
lt::file_index_t file_index_for(const lt::file_storage &fs, const QString &file) {
	if (file.isEmpty())
		return lt::file_index_t(0);
	for (lt::file_index_t i : fs.file_range()) {
		if (QString::fromStdString(fs.file_path(i)) == file)
			return i;
	}
	return lt::file_index_t(0);
}

}  // namespace
#endif

void torrent_download_source::prioritize_streaming(int id, const QString &file,
                                                    bool on) {
#ifdef CONFIG_TORRENT
	auto it = m_d->handle_of_job.find(id);
	if (it == m_d->handle_of_job.end() || !it.value().is_valid())
		return;
	lt::torrent_handle h = it.value();
	if (!on) {
		h.unset_flags(lt::torrent_flags::sequential_download);
		m_d->streaming.remove(id);
		return;
	}

	// Sequential order alone gets the front of the file first, but it does not
	// promise *when*. Deadlines do: they tell libtorrent these pieces are
	// wanted soon, which is what turns "downloads in order" into "starts
	// playing quickly" on a swarm that would otherwise trickle.
	h.set_flags(lt::torrent_flags::sequential_download);
	m_d->streaming.insert(id);

	const std::shared_ptr<const lt::torrent_info> ti = h.torrent_file();
	if (!ti)
		return;   // magnet with no metadata yet; the flag applies when it lands
	const lt::file_storage &fs = ti->files();
	const lt::file_index_t idx = file_index_for(fs, file);
	if (idx < lt::file_index_t(0) || idx >= fs.end_file())
		return;
	m_d->primary_file.insert(id, idx);

	// Deadline the first slice of the chosen file, in ascending order, so the
	// player has something to open almost immediately.
	const lt::peer_request first = fs.map_file(idx, 0, 1);
	const int piece_len = fs.piece_length();
	const qint64 lead   = qint64(piece_len) * 24;   // ~a few seconds of video
	const lt::peer_request last = fs.map_file(
	  idx, qMin<qint64>(lead, qMax<qint64>(0, fs.file_size(idx) - 1)), 1);
	int deadline = 0;
	for (lt::piece_index_t p = first.piece; p <= last.piece; ++p)
		h.set_piece_deadline(p, (deadline += 200));
#else
	Q_UNUSED(id) Q_UNUSED(on)
#endif
}

qint64 torrent_download_source::contiguous_bytes(int id, const QString &file) const {
#ifdef CONFIG_TORRENT
	auto it = m_d->handle_of_job.constFind(id);
	if (it == m_d->handle_of_job.constEnd() || !it.value().is_valid())
		return -1;
	const lt::torrent_handle h = it.value();
	const std::shared_ptr<const lt::torrent_info> ti = h.torrent_file();
	if (!ti)
		return 0;

	const lt::file_storage &fs = ti->files();
	const lt::file_index_t idx = file_index_for(fs, file);
	if (idx < lt::file_index_t(0) || idx >= fs.end_file())
		return -1;

	const qint64 file_off  = fs.file_offset(idx);
	const qint64 file_size = fs.file_size(idx);
	const int    piece_len = fs.piece_length();

	// Walk forward from the piece the file starts in and stop at the first hole.
	// Everything past that point is a sparse gap that reads as zeros, and a
	// player told it exists will render the zeros rather than wait for them.
	const lt::piece_index_t first = fs.map_file(idx, 0, 1).piece;
	lt::piece_index_t p = first;
	while (p < ti->end_piece() && h.have_piece(p))
		++p;

	// Absolute byte just past the last complete piece, converted to an offset
	// within this file. A partial first piece cannot count: the file may start
	// mid-piece, so the usable prefix begins where the file does.
	const qint64 have_to = qint64(static_cast<int>(p)) * qint64(piece_len);
	return qBound<qint64>(0, have_to - file_off, file_size);
#else
	Q_UNUSED(id)
	return -1;
#endif
}

void torrent_download_source::want_file(int id, const QString &file, bool on) {
#ifdef CONFIG_TORRENT
	const lt::torrent_handle h = m_d->handle_of_job.value(id);
	if (!h.is_valid())
		return;
	const std::shared_ptr<const lt::torrent_info> ti = h.torrent_file();
	if (!ti)
		return;
	const lt::file_index_t idx = file_index_for(ti->files(), file);
	if (idx < lt::file_index_t(0) || idx >= ti->files().end_file())
		return;
	qInfo("torrent: job %d %s one of its files", id, on ? "fetches" : "leaves");
	h.file_priority(idx, on ? lt::default_priority : lt::dont_download);
	// One asked for after the rest had come: it is under way again, and ends
	// with the same alert as the first time.
	if (on)
		m_d->completed.remove(id);
	// Sent again with the next status, and kept for the next start.
	m_d->files_sent.remove(id);
	h.save_resume_data(lt::torrent_handle::save_info_dict);
#else
	Q_UNUSED(id) Q_UNUSED(file) Q_UNUSED(on)
#endif
}

void torrent_download_source::save_all_resume_data() {
#ifdef CONFIG_TORRENT
	for (auto it = m_d->handle_of_job.cbegin(); it != m_d->handle_of_job.cend(); ++it) {
		if (!it.value().is_valid())
			continue;
		const lt::torrent_status st = it.value().status();
		if (st.has_metadata)
			it.value().save_resume_data(lt::torrent_handle::save_info_dict);
	}
#endif
}

// ---------------------------------------------------------------------------

#ifdef CONFIG_TORRENT
// The torrent's files, without padding: libtorrent inserts zero-content files
// to align pieces in hybrid torrents, an encoding detail that would otherwise
// be listed as ".pad/98304". Empty while a magnet has no metadata.
static QList<download_file> files_of(const lt::torrent_handle &h) {
	QList<download_file> out;
	const std::shared_ptr<const lt::torrent_info> ti = h.torrent_file();
	if (!ti)
		return out;
	const lt::file_storage &fs = ti->files();
	for (lt::file_index_t i : fs.file_range())
		if (!fs.pad_file_at(i))
			out << download_file{ QString::fromStdString(fs.file_path(i)), fs.file_size(i),
			                      h.file_priority(i) != lt::dont_download };
	return out;
}

// The last word on a job: every byte accounted for, with the path and file
// list, so a completed row is fully populated no matter when it completed
// relative to the status poll.
download_progress torrent_download_source::final_progress(int job,
                                                           const lt::torrent_handle &h) {
	const lt::torrent_status st = h.status();
	download_progress p;
	p.state    = download_state::done;
	p.received = st.total_wanted_done;
	p.total    = st.total_wanted;
	if (!st.name.empty())
		p.path = QDir(m_d->save_path.value(job))
		              .filePath(QString::fromStdString(st.name));
	p.files = files_of(h);
	return p;
}
#endif

void torrent_download_source::poll_alerts() {
#ifdef CONFIG_TORRENT
	if (!m_d->session)
		return;

	std::vector<lt::alert *> alerts;
	m_d->session->pop_alerts(&alerts);

	for (lt::alert *a : alerts) {
		if (auto *added = lt::alert_cast<lt::add_torrent_alert>(a)) {
			// add_torrent_alert carries no id of ours, so the job it belongs to
			// has to be recovered. libtorrent posts these in the same order the
			// async_add_torrent calls were made, so a FIFO of pending job ids
			// is exact -- and unlike matching on info-hash it still works for a
			// magnet, whose hash we would have to parse twice to know.
			if (m_d->pending.isEmpty())
				continue;
			const int job = m_d->pending.takeFirst();
			if (added->error) {
				emit finished(job, false,
				               QString::fromStdString(added->error.message()));
				m_d->save_path.remove(job);
				continue;
			}
			m_d->handle_of_job.insert(job, added->handle);
			m_d->job_of_handle.insert(added->handle.id(), job);
			added->handle.set_max_connections(m_torrent_limit);
			continue;
		}

		if (auto *upd = lt::alert_cast<lt::state_update_alert>(a)) {
			for (const lt::torrent_status &st : upd->status) {
				if (!st.handle.is_valid())
					continue;
				const int job = m_d->job_of_handle.value(st.handle.id(), 0);
				if (!job)
					continue;

				download_progress p;
				p.received = st.total_wanted_done;
				p.total    = st.has_metadata ? st.total_wanted : -1;
				if (!st.name.empty())
					p.path = QDir(m_d->save_path.value(job))
					              .filePath(QString::fromStdString(st.name));

				// The file list is available as soon as there is metadata,
				// which for a .torrent is immediately and for a magnet is
				// later. Reporting it here rather than off
				// metadata_received_alert covers both, since that alert only
				// fires when metadata arrived from a *peer*. Sent once: the
				// list does not change and walking it every poll is waste.
				if (st.has_metadata && !m_d->files_sent.contains(job)) {
					p.files = files_of(st.handle);
					if (!p.files.isEmpty())
						m_d->files_sent.insert(job);
				}

				if (st.state == lt::torrent_status::downloading_metadata) {
					p.state  = download_state::resolving;
					p.detail = "fetching metadata";
				} else if (st.state == lt::torrent_status::checking_files ||
				           st.state == lt::torrent_status::checking_resume_data) {
					p.state  = download_state::resolving;
					p.detail = "checking files";
				} else if (m_d->completed.contains(job)) {
					p.state  = download_state::seeding;
					p.detail = QString("%1 peer(s), ratio %2")
					                .arg(st.num_peers)
					                .arg(st.all_time_download > 0
					                         ? double(st.all_time_upload) /
					                               double(st.all_time_download)
					                         : 0.0, 0, 'f', 2);
				} else if (st.flags & lt::torrent_flags::paused) {
					p.state  = download_state::paused;
					p.detail = "paused";
				} else {
					p.state  = download_state::running;
					p.detail = QString("%1 peer(s), %2 KiB/s")
					                .arg(st.num_peers)
					                .arg(st.download_payload_rate / 1024);
				}
				emit progressed(job, p);

				// Seeding stops when the ratio is met -- sec 11.4 makes this a
				// policy question, and this is where the policy lands.
				if (m_d->completed.contains(job) && m_seed_ratio > 0.0 &&
				    st.all_time_download > 0 &&
				    double(st.all_time_upload) / double(st.all_time_download)
				        >= m_seed_ratio) {
					st.handle.save_resume_data(lt::torrent_handle::save_info_dict);
					emit progressed(job, final_progress(job, st.handle));
					m_d->job_of_handle.remove(st.handle.id());
					m_d->handle_of_job.remove(job);
					m_d->completed.remove(job);
					m_d->files_sent.remove(job);
					m_d->session->remove_torrent(st.handle);
					emit finished(job, true, QString());
				}
			}
			continue;
		}

		if (auto *fin = lt::alert_cast<lt::torrent_finished_alert>(a)) {
			const int job = m_d->job_of_handle.value(fin->handle.id(), 0);
			if (!job)
				continue;
			fin->handle.save_resume_data(lt::torrent_handle::save_info_dict);

			if (m_seed_ratio <= 0.0) {
				// "Do not seed" -- the transfer is over the moment it completes.
				// Report the final tally first: finished() carries no numbers,
				// and a torrent that completed between two polls would
				// otherwise be left showing whatever the last poll saw.
				emit progressed(job, final_progress(job, fin->handle));
				m_d->job_of_handle.remove(fin->handle.id());
				m_d->handle_of_job.remove(job);
				m_d->files_sent.remove(job);
				m_d->session->remove_torrent(fin->handle);
				emit finished(job, true, QString());
			} else {
				// Complete, but the source has not let go. This is exactly the
				// state the seam grew `seeding` for (sec 11.4).
				m_d->completed.insert(job);
				const lt::torrent_status st = fin->handle.status();
				download_progress p;
				p.state    = download_state::seeding;
				p.received = st.total_wanted_done;
				p.total    = st.total_wanted;
				// No detail: the state label already says "Complete -- seeding",
				// and repeating the word produced "Complete -- seeding --
				// seeding". The next status poll fills in peers and ratio.
				p.detail   = QString();
				if (!st.name.empty())
					p.path = QDir(m_d->save_path.value(job))
					              .filePath(QString::fromStdString(st.name));
				emit progressed(job, p);
			}
			continue;
		}

		if (auto *md = lt::alert_cast<lt::metadata_received_alert>(a)) {
			const int job = m_d->job_of_handle.value(md->handle.id(), 0);
			if (!job)
				continue;
			// A magnet has files only now. Report them, so a multi-file job
			// stops looking like a single one.
			const lt::torrent_status st = md->handle.status();
			download_progress p;
			p.state    = download_state::running;
			p.received = st.total_wanted_done;
			p.total    = st.total_wanted;
			p.detail   = "metadata received";
			if (auto ti = md->handle.torrent_file()) {
				p.files = files_of(md->handle);
				p.path = QDir(m_d->save_path.value(job))
				              .filePath(QString::fromStdString(ti->name()));
			}
			emit progressed(job, p);
			continue;
		}

		if (auto *saved = lt::alert_cast<lt::save_resume_data_alert>(a)) {
			// **What a lost resume file costs, which is why it is said.**
			// `add_params` reads this back and, when it is there and matches,
			// hands libtorrent what is already on disk. Without it the next
			// launch re-checks every piece of every torrent -- which on a
			// finished film is minutes of disk for a file that was complete,
			// and looks from outside like the browser having forgotten it.
			//
			// QFile buffers, so the write count alone answers nothing and the
			// flush is what can fail. Once per info-hash: this alert arrives
			// on every periodic save and again at completion.
			const std::vector<char> buf = lt::write_resume_data_buf(saved->params);
			const QString hash = hash_string(saved->params.info_hashes);
			const QString path = resume_path(hash);
			QFile f(path);
			const bool wrote =
			  f.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
			  f.write(buf.data(), qint64(buf.size())) == qint64(buf.size()) &&
			  f.flush();
			if (!wrote && !m_d->resume_unwritten.contains(hash)) {
				m_d->resume_unwritten.insert(hash);
				qWarning("torrent: could not write %s (%s); this torrent will "
				          "re-check every piece after a restart",
				          qUtf8Printable(path), qUtf8Printable(f.errorString()));
			} else if (wrote) {
				m_d->resume_unwritten.remove(hash);
			}
			continue;
		}

		if (auto *lf = lt::alert_cast<lt::listen_failed_alert>(a)) {
			// **Reading the routing table is not listening.** On Android from
			// API 24 libtorrent answers route enumeration with "not
			// supported" on purpose -- apps may not read the routing table
			// there since Android 11 -- and posts it as this alert, then
			// listens on the interfaces it did find. Measured on the emulator
			// 2026-10-31: the alert arrived and port 6881 was listening on
			// both families, so reporting it said "incoming peers cannot
			// arrive" about a session they could reach.
			if (lf->op == lt::operation_t::enum_route)
				continue;
			// **What a refused listen costs, which is why it is said.**
			// `listen_interfaces` is a setting somebody typed, and libtorrent
			// reports a refusal through this alert and through nothing else --
			// the session goes on making outgoing connections, so a typo, an
			// address this machine does not have, or a port already taken
			// looks like a slow swarm rather than like a setting that did not
			// take. Nothing incoming can arrive, which is most of what seeding
			// is, and on a swarm with few seeds it is most of downloading too.
			//
			// This was subscribed to and dropped: the session asks for
			// `alert_category::error`, so the alert was already arriving and
			// being thrown away with the ones nothing reads.
			// **Composed from the address, not from `listen_interface()`,
			// because that is empty for the case somebody types.** Measured
			// with a probe against this libtorrent rather than read off the
			// header, which describes it as "the network device libtorrent
			// attempted to listen on, or the IP address":
			//
			//     203.0.113.1:6881  device []      address [203.0.113.1]
			//     127.0.0.1:22      device [lo]    address [127.0.0.1]
			//
			// So the device is filled in only when the address belongs to one
			// of this machine's, which is exactly not the typo case. The
			// address is what the person recognises either way, and the device
			// is added when there is one.
			//
			// **And a device name that does not exist produces no alert at
			// all** -- `nosuchdev0:6881` was measured silent -- so that class
			// of mistake stays unreported and this cannot help it.
			QString where;
			if (!lf->address.is_unspecified() || lf->port != 0) {
				where = QString::fromStdString(lf->address.to_string()) + ":" +
				        QString::number(lf->port);
			}
			const QString device = QString::fromUtf8(lf->listen_interface())
			                         .trimmed();
			if (!device.isEmpty())
				where += (where.isEmpty() ? QString() : QStringLiteral(" "))
				          + "on " + device;
			// Nothing identifying in the alert: name the setting instead, which
			// is the thing that would have to change.
			if (where.isEmpty())
				where = effective_listen();
			if (!m_d->listen_failed.contains(where)) {
				m_d->listen_failed.insert(where);
				// Keyed by the setting as well, so the one-shot check at the
				// bottom of this function does not say the same thing a second
				// time in different words when the two spellings differ --
				// `127.0.0.1:22 on lo` against `127.0.0.1:22`.
				m_d->listen_failed.insert(effective_listen());
				// The operation, because the error alone does not say which
				// step refused: "operation not supported" on Android came with
				// no address, no port and no device to go on.
				qWarning("torrent: could not listen on %s (%s, at %s); incoming "
				          "peers cannot arrive, so this will seed nothing and may "
				          "download slowly",
				          qUtf8Printable(where),
				          qUtf8Printable(QString::fromStdString(
				            lf->error.message())),
				          lt::operation_name(lf->op));
			}
			continue;
		}

		if (auto *err = lt::alert_cast<lt::torrent_error_alert>(a)) {
			const int job = m_d->job_of_handle.value(err->handle.id(), 0);
			if (!job)
				continue;
			m_d->job_of_handle.remove(err->handle.id());
			m_d->handle_of_job.remove(job);
			m_d->completed.remove(job);
			emit finished(job, false, QString::fromStdString(err->error.message()));
			continue;
		}
	}

	// **The silent case, which no alert covers.** Measured with a probe
	// against this libtorrent: a `listen_interfaces` naming a device that does
	// not exist -- `nosuchdev0:6881` -- produces **no alert of any kind**, and
	// the session ends up with `listen_port() == 0` and `is_listening() ==
	// false`. So nothing incoming can arrive and nothing was said. That is
	// exactly the shape the settings page recommends: its own description
	// offers `tun0:6881` for keeping torrent traffic on a VPN, and a VPN that
	// is down is a device that is not there.
	//
	// It does not fall back to every interface, which is the one good part --
	// measured, not assumed, because the alternative would be a privacy
	// failure rather than a quiet one.
	//
	// Asked once per setting and two seconds after it was applied, because
	// binding is asynchronous: the answer does not exist at the moment
	// `apply_settings` returns, and the first poll can arrive before it does.
	// `is_listening()` is documented for precisely this question.
	const QString listen = effective_listen();
	if (!m_d->listen_checked && !listen.isEmpty() &&
	    m_d->listen_since.isValid() && m_d->listen_since.elapsed() > 2000) {
		m_d->listen_checked = true;
		if (!m_d->session->is_listening() &&
		    !m_d->listen_failed.contains(listen)) {
			m_d->listen_failed.insert(listen);
			qWarning("torrent: nothing is listening after asking for %s; "
			          "no peer can arrive or be reached, so this will neither "
			          "seed nor download. A device name that does not exist is "
			          "refused without an error.",
			          qUtf8Printable(listen));
		}
	}

	// Ask for the next round of status. Without this there are no
	// state_update_alerts at all, and the UI would sit at zero forever.
	m_d->session->post_torrent_updates();
#endif
}
