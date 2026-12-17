// End-to-end test of torrent_download_source against a real libtorrent swarm:
// a seeder session inside this process, and the source downloading from it over
// loopback. No tracker, no DHT -- the seeder connects to us directly.
#include "download_manager.h"
#include "downloads_dialog.h"
#include "http_download_source.h"
#include "torrent_download_source.h"
#include "scratch_home.h"

#include <QApplication>
#include <QTreeWidget>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QSignalSpy>
#include <QTimer>

#include <libtorrent/add_torrent_params.hpp>
#include <libtorrent/alert_types.hpp>
#include <libtorrent/bencode.hpp>
#include <libtorrent/hex.hpp>
#include <libtorrent/create_torrent.hpp>
#include <libtorrent/file_storage.hpp>
#include <libtorrent/load_torrent.hpp>
#include <libtorrent/magnet_uri.hpp>
#include <libtorrent/session.hpp>
#include <libtorrent/session_params.hpp>
#include <libtorrent/write_resume_data.hpp>
#include <libtorrent/settings_pack.hpp>
#include <libtorrent/torrent_flags.hpp>
#include <libtorrent/torrent_info.hpp>

#include <cstdio>
#include <fstream>
#include <memory>

namespace lt = libtorrent;

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const QString &what) {
	if (ok) { ++g_pass; std::printf("  ok    %s\n", qPrintable(what)); }
	else    { ++g_fail; std::printf("  FAIL  %s\n", qPrintable(what)); }
}
static void section(const char *n) { std::printf("\n== %s ==\n", n); }

static void spin(int ms) {
	QEventLoop loop;
	QTimer::singleShot(ms, &loop, &QEventLoop::quit);
	loop.exec();
}

static const download_job *job_by_id(const download_manager &m, int id) {
	for (const download_job &j : m.jobs())
		if (j.id == id)
			return &j;
	return nullptr;
}

static QByteArray sha(const QString &path) {
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly))
		return {};
	return QCryptographicHash::hash(f.readAll(), QCryptographicHash::Sha256);
}

// --- build a real .torrent for files already on disk -----------------------
struct made_torrent {
	QString torrent_path;
	QString magnet;
	std::shared_ptr<lt::torrent_info> ti;
};

static made_torrent make_torrent(const QString &root, const QString &name,
                                  const QStringList &rel_files,
                                  const QString &out_torrent) {
	lt::file_storage fs;
	for (const QString &rel : rel_files) {
		// The files live under root/<name>/, which is also what the torrent
		// records -- using root/<rel> here silently yields size 0 for every
		// file and libtorrent rejects the result as "invalid length".
		const QString full = QDir(root).filePath(name + "/" + rel);
		fs.add_file((name + "/" + rel).toStdString(),
		             QFileInfo(full).size());
	}
	lt::create_torrent ct(fs, 16 * 1024);
	ct.set_creator("hydra-test");
	// set_piece_hashes wants the directory that *contains* the torrent's name.
	lt::set_piece_hashes(ct, QDir(root).absolutePath().toStdString(),
	                      [](lt::piece_index_t) {});
	const lt::entry e = ct.generate();
	std::vector<char> buf;
	lt::bencode(std::back_inserter(buf), e);
	{
		std::ofstream out(out_torrent.toStdString(), std::ios::binary);
		out.write(buf.data(), std::streamsize(buf.size()));
	}
	made_torrent mt;
	mt.torrent_path = out_torrent;
	mt.ti = std::make_shared<lt::torrent_info>(buf, lt::from_span);
	mt.magnet = QString::fromStdString(lt::make_magnet_uri(*mt.ti));
	return mt;
}

// The same spelling `torrent_download_source::hash_string` uses -- best hash,
// hex -- because the comparison below is between two renderings of a hash and
// is worth nothing if they are rendered differently. That method is private,
// so this is the one place in the tree where the two must be kept in step by
// hand; the resume file's own name is the check that they are, since the
// source writes it and this reads it.
static QString hash_string_of(const std::shared_ptr<lt::torrent_info> &ti) {
	const lt::sha1_hash h = ti->info_hashes().get_best();
	return QByteArray(h.data(), int(h.size())).toHex();
}

// A seeder session that already has the data, listening on a known port.
static std::unique_ptr<lt::session> make_seeder(int port, const QString &data_root,
                                                 const std::shared_ptr<lt::torrent_info> &ti,
                                                 lt::torrent_handle *out) {
	lt::settings_pack sp;
	sp.set_str(lt::settings_pack::listen_interfaces,
	            ("127.0.0.1:" + QString::number(port)).toStdString());
	sp.set_bool(lt::settings_pack::enable_dht, false);
	sp.set_bool(lt::settings_pack::enable_lsd, false);
	sp.set_bool(lt::settings_pack::enable_upnp, false);
	sp.set_bool(lt::settings_pack::enable_natpmp, false);
	sp.set_int(lt::settings_pack::alert_mask, lt::alert_category::error);
	auto ses = std::make_unique<lt::session>(lt::session_params(sp));

	lt::add_torrent_params atp;
	atp.ti        = ti;
	atp.save_path = QDir(data_root).absolutePath().toStdString();
	atp.flags |= lt::torrent_flags::seed_mode;
	*out = ses->add_torrent(atp);
	return ses;
}

// ---------------------------------------------------------------------------

static QString g_tmp;

struct fixture {
	made_torrent mt;
	std::unique_ptr<lt::session> seeder;
	lt::torrent_handle seed_handle;
	QString data_root, dest;
};

static fixture build_fixture(const QString &tag, const QStringList &rel_files,
                              int seed_port, int payload_bytes) {
	fixture fx;
	fx.data_root = QDir(g_tmp).filePath(tag + "-src");
	fx.dest      = QDir(g_tmp).filePath(tag + "-dst");
	const QString name = tag + "-payload";
	QDir().mkpath(QDir(fx.data_root).filePath(name));
	QDir().mkpath(fx.dest);

	for (const QString &rel : rel_files) {
		const QString full = QDir(fx.data_root).filePath(name + "/" + rel);
		QDir().mkpath(QFileInfo(full).path());
		QFile f(full);
		f.open(QIODevice::WriteOnly);
		QByteArray blob(payload_bytes, Qt::Uninitialized);
		for (int i = 0; i < payload_bytes; ++i)
			blob[i] = char((i * 31 + rel.size() * 7) & 0xff);
		f.write(blob);
		f.close();
	}

	fx.mt = make_torrent(fx.data_root, name, rel_files,
	                      QDir(g_tmp).filePath(tag + ".torrent"));
	fx.seeder = make_seeder(seed_port, fx.data_root, fx.mt.ti, &fx.seed_handle);
	return fx;
}

// Drive both event loops until `done` or timeout. The seeder is told to connect
// to us each round: no tracker and no DHT, so somebody has to make the introduction.
static bool pump_until(const std::function<bool()> &done, fixture &fx,
                        int our_port, int timeout_ms) {
	QElapsedTimer t;
	t.start();
	while (!done() && t.elapsed() < timeout_ms) {
		if (fx.seed_handle.is_valid())
			fx.seed_handle.connect_peer(lt::tcp::endpoint(
			  lt::make_address_v4("127.0.0.1"), std::uint16_t(our_port)));
		std::vector<lt::alert *> junk;
		fx.seeder->pop_alerts(&junk);
		spin(250);
	}
	return done();
}

// ---------------------------------------------------------------------------

static void test_single_file_download() {
	section("a real torrent downloads end to end");

	const int our_port = 6899, seed_port = 6898;
	fixture fx = build_fixture("single", {"movie.bin"}, seed_port, 512 * 1024);

	download_manager m;
	auto *tor = new torrent_download_source;
	tor->set_listen_interfaces("127.0.0.1:" + QString::number(our_port));
	tor->set_state_directory(QDir(g_tmp).filePath("state"));
	tor->set_seed_ratio(0.0);          // stop as soon as it completes
	m.add_source(tor);
	m.set_directory(fx.dest);
	m.set_consent("torrent", true);

	// Record every state the job passes through.
	QList<download_state> seen;
	QObject::connect(&m, &download_manager::changed, &m, [&] {
		for (const download_job &j : m.jobs())
			if (seen.isEmpty() || seen.last() != j.status)
				seen << j.status;
	});

	QString err;
	const int id = m.enqueue(QUrl::fromLocalFile(fx.mt.torrent_path), "node-9", &err);
	check(id != 0, QString("a .torrent file is accepted (%1)").arg(err));

	const bool ok = pump_until([&] {
		const download_job *j = job_by_id(m, id);
		return j && j->terminal();
	}, fx, our_port, 60000);

	const download_job *j = job_by_id(m, id);
	check(ok && j->status == download_state::done,
	      QString("it completes (state=%1, detail=%2)")
	          .arg(int(j->status)).arg(j->detail));
	check(seen.contains(download_state::resolving),
	      "it passed through resolving while checking/fetching metadata");
	check(seen.contains(download_state::running), "and through running");
	check(j->received == 512 * 1024,
	      QString("all bytes accounted for (%1)").arg(j->received));
	check(j->total == 512 * 1024, "with the right total");
	check(j->node_id == "node-9", "and it remembers the node it came from");
	check(j->source_id == "torrent", "attributed to the torrent source");

	const QString got = QDir(fx.dest).filePath("single-payload/movie.bin");
	const QString orig = QDir(fx.data_root).filePath("single-payload/movie.bin");
	check(QFile::exists(got), "the file landed in the download directory");
	check(!sha(got).isEmpty() && sha(got) == sha(orig),
	      "and is byte-identical to what the seeder had");

	check(!j->path.isEmpty() && j->path.contains("single-payload"),
	      QString("the job reports a usable path (%1)").arg(j->path));
}

static void test_multi_file_and_seeding() {
	section("multi-file, and completion that is not the end");

	const int our_port = 6901, seed_port = 6900;
	fixture fx = build_fixture("multi", {"a.bin", "b.bin", "sub/c.bin"},
	                            seed_port, 64 * 1024);

	download_manager m;
	auto *tor = new torrent_download_source;
	tor->set_listen_interfaces("127.0.0.1:" + QString::number(our_port));
	tor->set_state_directory(QDir(g_tmp).filePath("state"));
	tor->set_seed_ratio(1.0);          // seed after completing
	m.add_source(tor);
	m.set_directory(fx.dest);
	m.set_consent("torrent", true);

	QString err;
	const int id = m.enqueue(QUrl::fromLocalFile(fx.mt.torrent_path), QString(), &err);

	const bool reached = pump_until([&] {
		const download_job *j = job_by_id(m, id);
		return j && j->status == download_state::seeding;
	}, fx, our_port, 60000);

	const download_job *j = job_by_id(m, id);
	check(reached, QString("it reaches seeding rather than done (state=%1)")
	                   .arg(int(j->status)));
	check(j->complete(), "seeding counts as complete — the files are usable");
	check(!j->terminal(), "but not terminal — the source has not let go");
	check(j->files.size() == 3,
	      QString("all three files are reported (%1)").arg(j->files.size()));
	// The state already reads "Complete -- seeding"; the detail carries only
	// the specifics, so repeating the word there would be noise.
	check(!j->detail.contains("seeding"),
	      QString("and a detail that does not repeat the state (%1)").arg(j->detail));

	for (const QString &rel : QStringList{"a.bin", "b.bin", "sub/c.bin"}) {
		const QString got  = QDir(fx.dest).filePath("multi-payload/" + rel);
		const QString orig = QDir(fx.data_root).filePath("multi-payload/" + rel);
		check(!sha(got).isEmpty() && sha(got) == sha(orig),
		      "byte-identical: " + rel);
	}

	// Resume data is the torrent equivalent of the HTTP Range resume. It is
	// requested on completion and written when the alert comes back, so give
	// the poll a cycle or two rather than racing it.
	spin(2000);
	// Named by info-hash, not job id -- job ids restart every session.
	const QString rp = QDir(g_tmp).filePath(
	  "state/" + QString::fromStdString(lt::aux::to_hex(
	    fx.mt.ti->info_hashes().get_best())) + ".resume");
	check(QFileInfo(rp).size() > 0,
	      QString("resume data was written, keyed by info-hash (%1)").arg(rp));

	// And cancelling a seeding job releases it.
	m.cancel(id);
	spin(300);
	check(job_by_id(m, id)->status == download_state::cancelled,
	      "cancelling a seeding job stops it");
}

// The files of a torrent, fetched or left one by one (project.md #torrent-files).
static void test_choosing_files() {
	section("only the files asked for");
	const int our_port = 6903, seed_port = 6902;
	fixture fx = build_fixture("chosen", {"a.bin", "b.bin", "sub/c.bin"}, seed_port, 1024 * 1024);
	const auto here = [&](const char *rel) { return QDir(fx.dest).filePath(QString("chosen-payload/") + rel); };
	const auto same = [&](const char *rel) {
		const QString got = sha(here(rel));
		return !got.isEmpty() && got == sha(QDir(fx.data_root).filePath(QString("chosen-payload/") + rel));
	};
	download_manager m;
	auto *tor = new torrent_download_source;
	tor->set_listen_interfaces("127.0.0.1:" + QString::number(our_port));
	tor->set_state_directory(QDir(g_tmp).filePath("state-chosen"));
	tor->set_seed_ratio(5.0);
	m.add_source(tor);
	m.set_directory(fx.dest);
	m.set_consent("torrent", true);
	QString err;
	const int id = m.enqueue(QUrl::fromLocalFile(fx.mt.torrent_path), QString(), &err);
	const auto job = [&] { return job_by_id(m, id); };
	const auto wanted = [&](const char *file) {
		for (const download_file &f : job()->files)
			if (f.path.endsWith(file))
				return f.wanted;
		return false;
	};
	const auto path_of = [&](const char *file) {
		for (const download_file &f : job()->files)
			if (f.path.endsWith(file))
				return f.path;
		return QString();
	};
	// Listed before a peer is met, so the choice comes before the bytes.
	for (int i = 0; i < 100 && job()->files.isEmpty(); ++i)
		spin(100);
	check(job()->files.size() == 3 && wanted("a.bin") && wanted("c.bin"), "all three are listed, and all wanted");
	downloads_dialog dlg(&m, nullptr, nullptr);
	dlg.show();
	auto *list = dlg.findChild<QTreeWidget *>();
	QTreeWidgetItem *row = list->topLevelItem(0);
	const auto box = [&](const char *file) -> QTreeWidgetItem * {
		for (int i = 0; row && i < row->childCount(); ++i)
			if (row->child(i)->text(0).endsWith(file))
				return row->child(i);
		return nullptr;
	};
	check(box("a.bin") && box("a.bin")->checkState(0) == Qt::Checked && (box("a.bin")->flags() & Qt::ItemIsUserCheckable),
	      "each with a box in the window, ticked");
	for (const char *leave : { "a.bin", "c.bin" })
		if (box(leave))
			box(leave)->setCheckState(0, Qt::Unchecked);
	spin(300);
	check(!wanted("a.bin") && !wanted("c.bin") && wanted("b.bin"), "unticked, a file is left");
	if (box("b.bin"))
		box("b.bin")->setCheckState(0, Qt::Unchecked);
	spin(300);
	check(wanted("b.bin") && box("b.bin") && box("b.bin")->checkState(0) == Qt::Checked,
	      "but not the last one, whose box goes back");

	const bool one = pump_until([&] { return job()->status == download_state::seeding; }, fx, our_port, 60000);
	check(one && same("b.bin"), "complete with the one that was asked for");
	check(!same("a.bin") && !same("sub/c.bin"), "and the others were not fetched");
	check(job()->total > 0 && job()->total < 2 * 1024 * 1024, QString("its size is what was asked for: %1").arg(job()->total));

	if (box("a.bin"))
		box("a.bin")->setCheckState(0, Qt::Checked);
	spin(300);
	check(job()->status != download_state::seeding || wanted("a.bin"), "ticked afterwards, it is under way again");
	const bool two = pump_until([&] { return job()->status == download_state::seeding && same("a.bin"); }, fx, our_port, 60000);
	check(two && !same("sub/c.bin"), "until that one is there too, and still not the third");
	m.cancel(id);
	spin(300);
}

static void test_magnet_and_errors() {
	section("magnet links and refusals");

	download_manager m;
	auto *tor = new torrent_download_source;
	tor->set_listen_interfaces("127.0.0.1:6903");
	tor->set_state_directory(QDir(g_tmp).filePath("state"));
	m.add_source(tor);
	m.set_directory(QDir(g_tmp).filePath("magnet-dst"));
	m.set_consent("torrent", true);

	const int our_port = 6903, seed_port = 6902;
	fixture fx = build_fixture("magnet", {"m.bin"}, seed_port, 64 * 1024);

	QString err;
	const int id = m.enqueue(QUrl(fx.mt.magnet), QString(), &err);
	check(id != 0, QString("a magnet link is accepted (%1)").arg(err));
	spin(1200);
	const download_job *j = job_by_id(m, id);
	check(j->status == download_state::resolving,
	      QString("a magnet starts in resolving (state=%1)").arg(int(j->status)));
	check(j->detail.contains("metadata"),
	      QString("fetching metadata (%1)").arg(j->detail));
	check(j->total == -1, "with no size yet — a magnet has no metadata");
	// The name comes from the magnet's dn= parameter, reported by the source
	// so the downloads list never has to parse a magnet link itself.
	check(j->path.contains("magnet-payload"),
	      QString("a name is reported before metadata arrives (%1)").arg(j->path));

	// It should get metadata from the seeder, since that is the ut_metadata
	// extension doing exactly what a magnet link relies on.
	const bool got_meta = pump_until([&] {
		const download_job *k = job_by_id(m, id);
		return k && k->total > 0;
	}, fx, our_port, 60000);
	check(got_meta, QString("metadata arrives from a peer (total=%1)")
	                    .arg(job_by_id(m, id)->total));

	QString e2;
	const int bad = m.enqueue(QUrl("magnet:?xt=urn:btih:nonsense"), QString(), &e2);
	check(bad == 0 || job_by_id(m, bad)->status == download_state::failed,
	      QString("a malformed magnet is rejected (%1)").arg(e2));

	QString e3;
	check(m.enqueue(QUrl("https://example.invalid/page.html"), QString(), &e3) == 0,
	      "a plain web page is not offered to the torrent source");
}

static void test_consent_with_real_source() {
	section("the consent gate holds a real torrent");

	download_manager m;
	auto *tor = new torrent_download_source;
	tor->set_state_directory(QDir(g_tmp).filePath("state"));
	m.add_source(tor);
	m.set_directory(QDir(g_tmp).filePath("consent-dst"));

	QSignalSpy asked(&m, &download_manager::consent_required);
	QString err;
	const int id = m.enqueue(QUrl("magnet:?xt=urn:btih:"
	                               "0123456789abcdef0123456789abcdef01234567"),
	                          QString(), &err);
	check(id != 0, "the job is accepted");
	check(asked.count() == 1, "consent is demanded before anything starts");
	check(asked.value(0).value(1).toString().contains("announced to"),
	      "the note says what leaks");
	check(asked.value(0).value(1).toString().contains("router"),
	      "and that the router is asked for a port, which is not silently on");
	check(asked.value(0).value(1).toString().contains("VPN"),
	      "and points at the system layer, since we ship no tunnel");
	check(job_by_id(m, id)->status == download_state::queued,
	      "the torrent waits");
	check(job_by_id(m, id)->public_participation,
	      "and the row is marked for the UI");
	tor->set_port_mapping(false);
	check(!tor->capabilities().participation_note.contains("router"),
	      "and with port mapping off the note does not claim it");
	tor->set_port_mapping(true);
	// The source is built at every launch, so this is the whole of what a person
	// who never answered the question has exposed: a session joins the DHT and
	// asks the router for a port the moment it exists.
	check(!tor->session_running(),
	      "and nothing has joined the DHT or asked the router for a port");
}

// Resume data: written on completion, read back on the next launch, and
// refused when it is damaged. `add_params` says why the last one matters --
// "a corrupt or stale file must not silently redirect the download" -- and
// nothing was asking.
//
// **What is asserted is the precondition the code checks, not a timing
// difference.** A completed torrent restarted with no seeder finishes either
// way, because the files are on disk and libtorrent re-checks them; that
// makes "it completes" useless for telling resume-used from
// resume-ignored. What discriminates is the file itself -- does it exist,
// does it parse, does it name this torrent -- which is exactly the three
// things `add_params` tests before using it.
static void test_resume_data() {
	section("resume data is written, and a damaged one is refused");

	const int our_port = 6903, seed_port = 6902;
	fixture fx = build_fixture("resume", {"movie.bin"}, seed_port, 256 * 1024);
	const QString state = QDir(g_tmp).filePath("resume-state");

	QString hash;
	{
		download_manager m;
		auto *tor = new torrent_download_source;
		tor->set_listen_interfaces("127.0.0.1:" + QString::number(our_port));
		tor->set_state_directory(state);
		tor->set_seed_ratio(0.0);
		m.add_source(tor);
		m.set_directory(fx.dest);
		m.set_consent("torrent", true);

		QString err;
		const int id = m.enqueue(QUrl::fromLocalFile(fx.mt.torrent_path),
		                          "node-r", &err);
		check(id != 0, QString("the torrent is accepted (%1)").arg(err));
		const bool ok = pump_until([&] {
			const download_job *j = job_by_id(m, id);
			return j && j->terminal();
		}, fx, our_port, 60000);
		const download_job *j = job_by_id(m, id);
		check(ok && j && j->status == download_state::done,
		      "and completes, which is when resume data is last written");

		// The alert that writes the file is drained by the poll, so give it a
		// turn: the save is asked for on completion and answered later.
		tor->save_all_resume_data();
		for (int i = 0; i < 12; ++i)
			spin(150);
	}

	const QStringList left = QDir(state).entryList({ "*.resume" }, QDir::Files);
	check(left.size() == 1,
	      QString("one resume file was written (%1)")
	        .arg(left.isEmpty() ? QStringLiteral("none") : left.join(", ")));
	QString rp;
	if (!left.isEmpty()) {
		rp = QDir(state).filePath(left.first());
		hash = QFileInfo(left.first()).completeBaseName();
		check(QFileInfo(rp).size() > 0,
		      QString("and it is not empty (%1 bytes)")
		        .arg(QFileInfo(rp).size()));
		// The name is the info-hash, which is how `add_params` finds it at
		// all: a file under any other name is a file nothing will ever read.
		check(hash.size() == 40 || hash.size() == 64,
		      QString("named by the info-hash (%1)").arg(hash));
	}

	// **A resume file that parses and belongs to a different torrent**, which
	// is what `add_params`' guard is actually for: "a corrupt or stale file
	// must not silently redirect the download".
	//
	// The first fixture here was 23 bytes of prose, and it was a check whose
	// pass included the failure: `read_resume_data` returns empty params for
	// garbage, and the `if (!resumed.ti && atp->ti)` line inside the branch
	// hands the real `torrent_info` straight back, so the download works with
	// the guard **deleted**. Sabotaged exactly that way and all eight checks
	// stayed green. What discriminates is a file that parses, because then
	// the params it carries are real and are somebody else's.
	if (!rp.isEmpty()) {
		const QString other_root = QDir(g_tmp).filePath("resume-other-src");
		QDir().mkpath(QDir(other_root).filePath("other-payload"));
		{
			QFile o(QDir(other_root).filePath("other-payload/other.bin"));
			o.open(QIODevice::WriteOnly);
			o.write(QByteArray(64 * 1024, 'o'));
		}
		const made_torrent other =
		  make_torrent(other_root, "other-payload", { "other.bin" },
		                QDir(g_tmp).filePath("resume-other.torrent"));
		check(other.ti && hash_string_of(other.ti) != hash,
		      "a second torrent exists, with a different info-hash");

		lt::add_torrent_params stale;
		stale.info_hashes = other.ti->info_hashes();
		stale.save_path   = QDir(g_tmp).filePath("nowhere").toStdString();
		const std::vector<char> blob = lt::write_resume_data_buf(stale);
		QFile f(rp);
		f.open(QIODevice::WriteOnly | QIODevice::Truncate);
		f.write(blob.data(), qint64(blob.size()));
		f.close();
		check(QFileInfo(rp).size() > 0,
		      "and its resume data is written under this torrent's name");

		const QString dest2 = QDir(g_tmp).filePath("resume-again");
		QDir().mkpath(dest2);

		// **A second seeder rather than the first one again**, from the same
		// `torrent_info` so the info-hash -- and therefore the resume file's
		// name -- is unchanged. Reusing `fx.seeder` after its first transfer
		// completed never produced a peer: sixty seconds of `connect_peer`
		// every 250 ms and `0 peer(s)` throughout. That was established with
		// a control rather than guessed at, by removing the resume file
		// instead of damaging it and watching the run fail identically --
		// which is what says the fixture was at fault and not the guard
		// under test.
		fixture fx2;
		fx2.mt        = fx.mt;
		fx2.data_root = fx.data_root;
		fx2.dest      = dest2;
		fx2.seeder    = make_seeder(seed_port + 10, fx.data_root, fx.mt.ti,
		                             &fx2.seed_handle);

		download_manager m2;
		auto *tor2 = new torrent_download_source;
		tor2->set_listen_interfaces("127.0.0.1:" +
		                             QString::number(our_port + 10));
		tor2->set_state_directory(state);
		tor2->set_seed_ratio(0.0);
		m2.add_source(tor2);
		m2.set_directory(dest2);
		m2.set_consent("torrent", true);

		QString err;
		const int id2 = m2.enqueue(QUrl::fromLocalFile(fx.mt.torrent_path),
		                            "node-r2", &err);
		check(id2 != 0, QString("it is accepted again (%1)").arg(err));
		const bool ok2 = pump_until([&] {
			const download_job *j = job_by_id(m2, id2);
			return j && j->terminal();
		}, fx2, our_port + 10, 60000);
		const download_job *j2 = job_by_id(m2, id2);
		check(ok2 && j2 && j2->status == download_state::done,
		      QString("a resume file naming another torrent is refused, not "
		               "followed (state=%1, detail=%2)")
		        .arg(j2 ? int(j2->status) : -1)
		        .arg(j2 ? j2->detail : QStringLiteral("(no job)")));
		check(j2 && j2->received == 256 * 1024,
		      QString("with every byte fetched afresh (%1)")
		        .arg(j2 ? j2->received : -1));
	}
}

// A listen that cannot succeed, and the complaint libtorrent makes about it
// through an alert that was being dropped.
static void test_listen_refused() {
	section("a listen the machine refuses is said out loud");

	// **An address this machine does not have**, rather than a privileged port:
	// 203.0.113.0/24 is TEST-NET-3 and is assigned to nobody, so binding it
	// fails with "Cannot assign requested address" for every user including
	// root. A low port would have needed a `geteuid` guard, and a guarded check
	// goes quiet exactly where somebody runs the suite privileged.
	QStringList said;
	QtMessageHandler prev = qInstallMessageHandler(nullptr);
	qInstallMessageHandler(prev);
	static QStringList *sink = &said;
	static QtMessageHandler chain = prev;
	qInstallMessageHandler([](QtMsgType t, const QMessageLogContext &c,
	                           const QString &m) {
		if (t == QtWarningMsg)
			*sink << m;
		if (chain)
			chain(t, c, m);
	});

	{
		auto *tor = new torrent_download_source;
		tor->set_state_directory(QDir(g_tmp).filePath("listen-state"));
		tor->set_listen_interfaces("203.0.113.1:6881");
		tor->start_session();
		// The alerts are drained by a 500 ms timer on the GUI thread, so this
		// has to let the event loop run rather than sleeping.
		QElapsedTimer t;
		t.start();
		while (said.filter("could not listen").isEmpty() && t.elapsed() < 8000)
			spin(100);

		const QStringList hits = said.filter("could not listen");
		check(!hits.isEmpty(),
		       QString("the refusal is reported (%1)")
		         .arg(hits.isEmpty() ? QString("nothing said") : hits.first()));
		check(hits.isEmpty() || hits.first().contains("203.0.113.1:6881"),
		       QString("naming the address and port that were refused (%1)")
		         .arg(hits.isEmpty() ? QString() : hits.first()));
		check(hits.isEmpty() || hits.first().contains("seed nothing"),
		       "and what it costs, since the session goes on working outbound");

		// Said once, not once per poll: the alert arrives again on every
		// attempt, and a warning per poll fills a log with one sentence.
		const int after_first = said.filter("could not listen").size();
		spin(1500);
		check(said.filter("could not listen").size() == after_first,
		       QString("and said once rather than once per poll (%1 then %2)")
		         .arg(after_first).arg(said.filter("could not listen").size()));

		// **A new setting gets a fresh answer, and the case that proves it is
		// the SAME value twice.** The first version of this set a *different*
		// address the second time -- and a different address is a different
		// key, so it warned whether or not the memory was ever cleared. The
		// sabotage said so: removing the clear left the suite green. What the
		// clear is for is somebody fixing the setting and then putting the
		// broken one back, which is what a person does while working out why
		// their torrents are slow.
		const int first_round = said.filter("203.0.113.1:6881").size();
		tor->set_listen_interfaces("127.0.0.1:0");   // any port, always bindable
		spin(1500);
		check(said.filter("could not listen").size() == first_round,
		       QString("a value that works says nothing (%1)")
		         .arg(said.filter("could not listen").size()));

		tor->set_listen_interfaces("203.0.113.1:6881");
		t.restart();
		while (said.filter("203.0.113.1:6881").size() == first_round &&
		        t.elapsed() < 8000)
			spin(100);
		check(said.filter("203.0.113.1:6881").size() > first_round,
		       QString("and the same wrong value put back is reported again "
		                "rather than swallowed by the memory of the first "
		                "(%1 then %2)")
		         .arg(first_round)
		         .arg(said.filter("203.0.113.1:6881").size()));

		// **The silent case, which no alert covers.** A device name that does
		// not exist produces no alert at all -- measured with a probe -- and
		// the session ends up listening on nothing. It is also the shape the
		// settings page recommends, which offers `tun0:6881` for keeping
		// torrent traffic on a VPN: a VPN that is down is a device that is not
		// there. So this is asked of `is_listening()` rather than of an alert,
		// two seconds after the setting, because binding is asynchronous.
		tor->set_listen_interfaces("nosuchdev0:6881");
		t.restart();
		while (said.filter("nothing is listening").isEmpty() && t.elapsed() < 8000)
			spin(100);
		const QStringList silent = said.filter("nothing is listening");
		check(!silent.isEmpty(),
		       QString("a device that does not exist is reported, though "
		                "libtorrent says nothing about it (%1)")
		         .arg(silent.isEmpty() ? QString("nothing said") : silent.first()));
		check(silent.isEmpty() || silent.first().contains("nosuchdev0"),
		       "naming the setting, which is the only identifying thing there is");
		const int once = said.filter("nothing is listening").size();
		spin(1500);
		check(said.filter("nothing is listening").size() == once,
		       QString("and asked once rather than on every poll (%1 then %2)")
		         .arg(once).arg(said.filter("nothing is listening").size()));
		delete tor;
	}
	qInstallMessageHandler(prev);
}

// **The interface named in Listen on is the address the swarm sees.** The settings
// page says naming a VPN's device keeps torrent traffic on it, and
// `listen_interfaces` alone does not: outgoing TCP leaves by the system's route, so
// where the tunnel is not the default route, peers are dialled from the real
// address. 127.0.0.2 stands in for the tunnel and the seeder's peer list is what a
// stranger in the swarm sees; the magnet's x.pe makes us the side that dials.
static void test_outgoing_stays_on_the_interface() {
	section("the named interface is the address the swarm sees");

	using ts = torrent_download_source;
	check(ts::outgoing_interfaces_for("tun0:6881") == "tun0", "a device loses its port");
	check(ts::outgoing_interfaces_for("tun0:6881,10.8.0.2:6881s") == "tun0,10.8.0.2",
	      "a list stays a list, and a flag goes with the port");
	check(ts::outgoing_interfaces_for("[fd00::2]:6881") == "fd00::2",
	      "IPv6 loses its brackets, which this list does not take");
	check(ts::outgoing_interfaces_for("tun0:6881,tun0:6882") == "tun0", "and is said once");
	check(ts::outgoing_interfaces_for("0.0.0.0:6881,[::]:6881").isEmpty(),
	      "a wildcard confines nothing, so nothing is bound");
	check(ts::outgoing_interfaces_for("tun0:6881,0.0.0.0:6881").isEmpty(),
	      "and one beside a device still means every interface");
	check(ts::outgoing_interfaces_for("").isEmpty(), "an empty setting is no binding");

	const auto dial_out = [](const QString &tag, int seed_port,
	                         const QString &interfaces, int wait_ms,
	                         bool already_running = false) {
		struct result { bool done; int seeder_peers; QString seen_from; };
		fixture fx = build_fixture(tag, {"movie.bin"}, seed_port, 256 * 1024);
		// Slowly enough for the peer to be read while it is there: at full speed
		// the transfer ends between two polls and the list is already empty.
		fx.seed_handle.set_upload_limit(64 * 1024);
		// And over TCP. uTP is tried first and leaves by the listen socket, which
		// `listen_interfaces` already binds, so a seeder that takes uTP passes
		// this with the binding removed. A peer that refuses it is the fallback
		// the binding is for.
		lt::settings_pack tcp_only;
		tcp_only.set_bool(lt::settings_pack::enable_incoming_utp, false);
		fx.seeder->apply_settings(tcp_only);
		download_manager m;
		auto *tor = new torrent_download_source;
		if (already_running)
			tor->start_session();
		tor->set_listen_interfaces(interfaces);
		tor->set_state_directory(QDir(g_tmp).filePath(tag + "-state"));
		tor->set_seed_ratio(0.0);
		m.add_source(tor);
		m.set_directory(fx.dest);
		m.set_consent("torrent", true);
		QString err;
		const QString magnet = fx.mt.magnet + "&x.pe=127.0.0.1:" +
		                       QString::number(seed_port);
		const int id = m.enqueue(QUrl(magnet), "node", &err);
		check(id != 0, QString("the magnet is accepted (%1)").arg(err));
		check(tor->session_running(), "consent given, the session has started");
		check(tor->session_maps_ports() || tag != "out-tun",
		      "asking the router by default, as the consent note says");
		if (tag == "out-tun") {
			tor->set_port_mapping(false);
			check(!tor->session_maps_ports(), "and not once it is turned off");
		}

		int peers = 0;
		QElapsedTimer t;
		t.start();
		bool done = false;
		QString seen_from;
		while (!done && t.elapsed() < wait_ms) {
			peers = qMax(peers, fx.seed_handle.status().num_peers);
			std::vector<lt::peer_info> info;
			fx.seed_handle.get_peer_info(info);
			for (const lt::peer_info &p : info)
				seen_from = QString::fromStdString(p.ip.address().to_string());
			std::vector<lt::alert *> junk;
			fx.seeder->pop_alerts(&junk);
			const download_job *j = job_by_id(m, id);
			done = j && j->status == download_state::done;
			spin(100);
		}
		return result{ done, peers, seen_from };
	};

	const auto bound = dial_out("out-tun", 6930, "127.0.0.2:6931", 30000);
	check(bound.done, "dialling out through the named address reaches the seeder");
	check(bound.seen_from == "127.0.0.2",
	      QString("and the seeder sees that address, not the default route's (%1)")
	          .arg(bound.seen_from));

	const auto changed = dial_out("out-late", 6934, "127.0.0.2:6935", 30000, true);
	check(changed.seen_from == "127.0.0.2",
	      QString("and so does a setting changed under a running session (%1)")
	          .arg(changed.seen_from));

	// Held by libtorrent rather than by the binding: with nothing listening the
	// session dials nobody, measured by taking the binding out and watching this
	// stay green. It is here because it is the promise's other half.
	const auto down = dial_out("out-down", 6932, "nosuchdev0:6933", 8000);
	check(!down.done && down.seeder_peers == 0,
	      QString("with the named device gone nothing reaches the swarm "
	              "(done=%1, the seeder saw %2 peers)")
	          .arg(down.done).arg(down.seeder_peers));
}

// **A torrent is known by the name it arrives with, not only by its path.**
// Sites serve them from `/download?id=...` as `application/x-bittorrent`; the
// page's download names it `... .torrent` (Android's URLUtil.guessFileName
// derives that from the type, the desktop engine from its own guess), and the
// address alone said nothing -- so it was saved as a file rather than started.
// Asked in the window's own source order: http before torrent.
static void test_named_torrent() {
	section("a torrent is known by the name it arrives with");
	download_manager m;
	m.add_source(new http_download_source);
	m.add_source(new torrent_download_source);
	QString err;
	auto source_of = [&](const QString &url, const QString &name, bool vouched = false) {
		download_hints hints;
		hints.known_media = vouched;   // what a page's own download is passed as
		const int id = m.enqueue(QUrl(url), QString(), &err, {}, name, hints);
		for (const download_job &j : m.jobs())
			if (j.id == id)
				return j.source_id;
		return QStringLiteral("none: ") + err;
	};
	check(source_of("https://t.example/files/ubuntu.iso.torrent", QString()) == "torrent",
	      "a .torrent path is a torrent");
	check(source_of("https://t.example/download.php?id=1", "ubuntu.iso.torrent") == "torrent",
	      QString("an address named .torrent by its download is a torrent (%1)")
	        .arg(source_of("https://t.example/download.php?id=2", "x.torrent")));
	check(source_of("https://t.example/download.php?id=3", "ubuntu.torrent", true) == "torrent",
	      "and so is one a page handed over, which http would otherwise take first");
	check(source_of("https://t.example/files/notes.pdf", "notes.pdf") == "http",
	      "and a file that is not is still the http source's");
}

int main(int argc, char **argv) {
	scratch_home();
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	QApplication app(argc, argv);

	check(torrent_download_source::available(),
	      "built with libtorrent support");

	// **Per-process, and checked, for the reason `test_settings` records.** This
	// was `hydra-torrent-test`, a fixed name in a shared /tmp, and on a machine
	// where two accounts build this tree the second account cannot remove or
	// write in the first's directory -- `/tmp` is sticky, so `removeRecursively`
	// fails, `mkpath` is a no-op on a path that already exists, and every write
	// afterwards fails with nothing reading the status. It arrives as failures
	// in the code under test rather than as a word about the directory.
	//
	// Met while running this suite by hand to check a claim in the architecture
	// document, which is the way it is met: `make test-one` sets `TMPDIR` into
	// the tree and the wrapper therefore guards only the way somebody did not
	// run it.
	g_tmp = QDir::temp().filePath(
	  QString("hydra-torrent-test-%1").arg(QCoreApplication::applicationPid()));
	QDir(g_tmp).removeRecursively();
	if (!QDir().mkpath(g_tmp)) {
		std::fprintf(stderr, "cannot create %s -- refusing to run\n",
		              qPrintable(g_tmp));
		return 2;
	}
	{
		// mkpath succeeding is not being able to write, and the original failure
		// was a write rather than a create.
		QFile probe(QDir(g_tmp).filePath(".writable"));
		if (!probe.open(QIODevice::WriteOnly)) {
			std::fprintf(stderr, "cannot write in %s (%s) -- refusing to run\n",
			              qPrintable(g_tmp), qPrintable(probe.errorString()));
			return 2;
		}
		probe.close();
		QFile::remove(probe.fileName());
	}

	test_outgoing_stays_on_the_interface();
	test_consent_with_real_source();
	test_single_file_download();
	test_multi_file_and_seeding();
	test_choosing_files();
	test_magnet_and_errors();
	test_resume_data();
	test_listen_refused();
	test_named_torrent();

	// **Counted, not merely attempted**, and this suite used not to remove its
	// tree at all: six swarms' worth of seeded data and resume state stayed in
	// /tmp after every run. A cleanup whose failure is invisible is how a green
	// suite fills a disk, so the removal's result is a check like any other.
	const bool swept = QDir(g_tmp).removeRecursively();
	check(swept && !QDir(g_tmp).exists(),
	      QString("the scratch tree is gone afterwards (%1)").arg(g_tmp));

	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail == 0 ? 0 : 1;
}
