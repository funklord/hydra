// Does an assembled stream outlive the dialog that started it?
//
// `media_dialog` is opened with `exec()` from a stack object, and it used to
// own both the `hls_assembler` and the `QTemporaryDir` the assembled bytes were
// written into. So closing the picker destroyed the assembly part-way and
// removed the file underneath a player that had been handed the growing file
// and told, in the dialog's own words, that "playback continues locally".
//
// The property under test is therefore about a *lifetime*, and it is checked
// the way a user meets it: build the real dialog, click its real Watch button,
// wait for a segment to land, destroy the dialog, and then ask the filesystem.
//
// The CDN is in-process and answers each segment after a delay, because an
// assembly that has already finished cannot demonstrate surviving anything --
// a fixture fast enough to complete before the dialog closes would pass with
// the defect present.
#include "download_manager.h"
#include "download_route.h"
#include "fake_sources.h"
#include "hls_assembler.h"
#include "media_remux.h"
#include "local_proxy.h"
#include "media_detector.h"
#include "media_dialog.h"
#include "media_sheet.h"
#include "media_lookup.h"
#include "list_columns.h"
#include "mse_tap.h"
#include <limits>
#include <cmath>
#include "player_launcher.h"
#include "stream_assembly.h"

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPair>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QPushButton>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QLabel>
#include <QTimeZone>
#include <QHeaderView>
#include <QTreeWidget>
#include <QTimer>
#include <cstdio>
#include <unistd.h>   // geteuid, for the check root cannot fail

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const QString &w) {
	if (ok) { ++g_pass; std::printf("  ok    %s\n", qPrintable(w)); }
	else    { ++g_fail; std::printf("  FAIL  %s\n", qPrintable(w)); }
}
static void section(const char *n) { std::printf("\n== %s ==\n", n); }
static void spin(int ms) {
	QEventLoop l;
	QTimer::singleShot(ms, &l, &QEventLoop::quit);
	l.exec();
}

// One GET against the proxy, with an optional Range header exactly as written.
// The reply is read after spinning for the same reason `post_capture` does: the
// proxy answering lives in this process and needs the event loop to run.
static QByteArray fetch(const QUrl &url, const QByteArray &range = QByteArray()) {
	QTcpSocket s;
	s.connectToHost(url.host(), quint16(url.port()));
	if (!s.waitForConnected(3000))
		return "no connection";
	QByteArray req = "GET " + url.path().toUtf8() + " HTTP/1.1\r\n"
	                  "Host: " + url.host().toUtf8() + "\r\n";
	if (!range.isEmpty())
		req += "Range: " + range + "\r\n";
	req += "\r\n";
	s.write(req);
	s.waitForBytesWritten(3000);
	QByteArray all;
	QElapsedTimer t;
	t.start();
	while (t.elapsed() < 3000) {
		spin(60);
		all += s.readAll();
		if (s.state() == QAbstractSocket::UnconnectedState)
			break;
	}
	return all;
}

// The status line's code, and one header's value, from a whole response.
static int status_of(const QByteArray &response) {
	const QList<QByteArray> parts = response.left(64).split(' ');
	return parts.size() > 1 ? parts.at(1).toInt() : -1;
}
static QByteArray header_value(const QByteArray &response, const char *name) {
	const int head_end = response.indexOf("\r\n\r\n");
	const QByteArray head = head_end < 0 ? response : response.left(head_end);
	for (const QByteArray &line : head.split('\n')) {
		const QByteArray l = line.trimmed();
		if (l.startsWith(QByteArray(name) + ":"))
			return l.mid(int(strlen(name)) + 1).trimmed();
	}
	return {};
}
static QByteArray body_of(const QByteArray &response) {
	const int head_end = response.indexOf("\r\n\r\n");
	return head_end < 0 ? QByteArray() : response.mid(head_end + 4);
}

// One capture chunk, posted the way the injected script posts it. The reply
// is read after spinning rather than with waitForReadyRead, because the proxy
// answering lives in this same process and needs the event loop to run.
static QByteArray post_capture(const QUrl &url, const QByteArray &body) {
	QTcpSocket s;
	s.connectToHost(url.host(), quint16(url.port()));
	if (!s.waitForConnected(3000))
		return "no connection";
	QByteArray req = "POST " + url.path().toUtf8() + " HTTP/1.1\r\n"
	                  "Host: " + url.host().toUtf8() + "\r\n"
	                  "Content-Length: " + QByteArray::number(body.size()) +
	                  "\r\n\r\n" + body;
	s.write(req);
	s.waitForBytesWritten(3000);
	spin(250);
	return s.readAll();
}

// Six segments of distinguishable bytes, answered slowly enough that the
// dialog can be closed while the assembly is still running.
static constexpr int k_segments = 6;
static constexpr int k_seg_size = 4096;
static constexpr int k_delay_ms = 120;

static QByteArray segment_bytes(int i) {
	return QByteArray(k_seg_size, char('a' + i));
}
static QByteArray whole_stream() {
	QByteArray all;
	for (int i = 0; i < k_segments; ++i)
		all += segment_bytes(i);
	return all;
}

class slow_cdn : public QTcpServer {
public:
	quint16 port = 0;
	QHash<QString, QByteArray> files;
	// **A path that answers differently the second time**, which is what a
	// growing live playlist is. Set `then[path]` and the first request gets
	// `files[path]` while every later one gets `then[path]`; without it a
	// fixture cannot express the only interesting property of a live list.
	QHash<QString, QByteArray> then;
	QHash<QString, int>        asked;
	// Which cookies each path's request carried, empty when it carried none.
	QHash<QString, QByteArray> cookie_seen;
	// An opt-in 302, to ask what the assembler and Qt do with a hop.
	QString    redirect_from;
	QByteArray redirect_to;

	void incomingConnection(qintptr fd) override {
		auto *s = new QTcpSocket(this);
		s->setSocketDescriptor(fd);
		connect(s, &QTcpSocket::readyRead, this, [this, s] {
			const QByteArray head = s->readAll();
			if (!head.contains("\r\n\r\n"))
				return;
			const QByteArray target = head.mid(4, head.indexOf(' ', 4) - 4);
			const QString path = QString::fromUtf8(target);
			// **What came with it**, for the one question a fixture that only
			// counts requests cannot answer: which cookies a segment fetch
			// carried. Recorded per path, empty string when the header is
			// absent, so "no Cookie" and "never asked for" stay apart.
			cookie_seen[path] = QByteArray();
			for (const QByteArray &line : head.split('\n')) {
				const QByteArray l = line.trimmed();
				if (l.toLower().startsWith("cookie:"))
					cookie_seen[path] = l.mid(7).trimmed();
			}
			if (!redirect_from.isEmpty() && path.startsWith(redirect_from)) {
				++asked[path];
				s->write("HTTP/1.1 302 Found\r\nLocation: " + redirect_to +
				          "\r\nContent-Length: 0\r\n"
				          "Connection: close\r\n\r\n");
				s->flush();
				s->disconnectFromHost();
				return;
			}
			// The manifest answers at once; segments are what is paced, so
			// that the assembly is demonstrably mid-flight and not merely
			// slow to start.
			// A manifest answers at once whichever grammar it is in; segments
			// are what is paced, so that an assembly is demonstrably
			// mid-flight and not merely slow to start.
			const int wait = (path.endsWith(".m3u8") || path.endsWith(".mpd"))
			                   ? 0 : k_delay_ms;
			QTimer::singleShot(wait, s, [this, s, path] {
				if (!files.contains(path)) {
					s->write("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n"
					          "Connection: close\r\n\r\n");
				} else {
					const int n = ++asked[path];
					const QByteArray body =
					  (n > 1 && then.contains(path)) ? then.value(path)
					                                 : files.value(path);
					s->write("HTTP/1.1 200 OK\r\nContent-Type: "
					          "application/octet-stream\r\nContent-Length: " +
					          QByteArray::number(body.size()) +
					          "\r\nConnection: close\r\n\r\n" + body);
				}
				s->flush();
				s->disconnectFromHost();
			});
		});
	}
};

static QString slurp_text(const QString &path) {
	QFile f(path);
	f.open(QIODevice::ReadOnly);
	return QString::fromUtf8(f.readAll());
}

int main(int argc, char **argv) {
	// **The live stall bound, shortened so cases can reach it.** A live
	// playlist that stops growing ends the assembly after
	// `HYDRA_LIVE_STALL_MS`, thirty seconds by default -- the right answer for
	// a stream that is merely slow and impossible for a suite to wait out. Set
	// before anything runs, so the rolling-playlist section below exercises the
	// stall path rather than only the `#EXT-X-ENDLIST` one.
	qputenv("HYDRA_LIVE_STALL_MS", "1500");

	QApplication app(argc, argv);

	slow_cdn cdn;
	if (!cdn.listen(QHostAddress::LocalHost, 0)) {
		std::printf("cannot listen: %s\n", qPrintable(cdn.errorString()));
		return 2;
	}
	cdn.port = cdn.serverPort();
	const QString base = QString("http://127.0.0.1:%1").arg(cdn.port);

	QByteArray manifest = "#EXTM3U\n#EXT-X-TARGETDURATION:4\n";
	for (int i = 0; i < k_segments; ++i) {
		manifest += "#EXTINF:4.0,\n/seg" + QByteArray::number(i) + ".ts\n";
		cdn.files["/seg" + QString::number(i) + ".ts"] = segment_bytes(i);
	}
	manifest += "#EXT-X-ENDLIST\n";
	cdn.files["/live.m3u8"] = manifest;

	// A player that exists and does nothing. "Custom" is deliberately treated
	// as unable to take a manifest, which is exactly the branch that assembles.
	player_launcher players;
	players.refresh();
	players.set_selected(player_launcher::custom_id());
	players.set_custom_command("/bin/true %U");

	QTemporaryDir downloads_dir;
	download_manager downloads;
	downloads.set_directory(downloads_dir.path());

	local_proxy proxy;
	proxy.start();
	media_detector detector;
	mse_tap tap;

	media_item item;
	item.kind     = media_kind::hls;
	item.label    = "live.m3u8";
	item.url      = QUrl(base + "/live.m3u8");
	detector.add_item("example.invalid", item);

	stream_assembly assembly(&players, &downloads, &proxy, nullptr);
	QSignalSpy said(&assembly, &stream_assembly::status);

	// **What a page says it played is clamped as a number, before it is an
	// integer.** The report comes over postMessage from any frame, so 1e300,
	// an infinity and NaN are all one call away, and converting a double out
	// of range is undefined: on x86 a huge claim came out as the minimum and
	// was shown as nothing played at all.
	section("an absurd count from a page is clamped, not turned into nothing");
	{
		mse_tap t;
		t.report("absurd.example", "video/mp4", 1e300, 1e300, 1.0, 2.0);
		t.report("absurd.example", "audio/mp4", std::nan(""), -1e300,
		         std::nan(""), -std::numeric_limits<double>::infinity());
		t.report("absurd.example", "video/webm", std::numeric_limits<double>::infinity(),
		         4.0, 3.0, 9.0);
		mse_stream big, junk, inf;
		for (const mse_stream &m : t.streams_for("absurd.example")) {
			if (m.mime == "video/mp4") big = m;
			if (m.mime == "audio/mp4") junk = m;
			if (m.mime == "video/webm") inf = m;
		}
		check(big.bytes == 9007199254740992LL && big.appends == std::numeric_limits<int>::max(),
		      QString("a claim past the range is the largest kept (%1 bytes, %2 appends)")
		          .arg(big.bytes).arg(big.appends));
		check(inf.bytes == 9007199254740992LL,
		      QString("an infinity likewise (%1)").arg(inf.bytes));
		check(junk.bytes == 0 && junk.appends == 0 && junk.position == 0 &&
		          junk.duration == 0,
		      "NaN and negatives are nothing");
		check(t.active_for("absurd.example"), "and the site reads as playing");
	}

	section("the dialog offers Refresh whatever detection found, and stays open");
	{
		// **The lookup runs when the dialog opens now**, and Refresh is
		// how somebody asks again. Asserted in two states rather than one,
		// since a list detection filled can still be missing the stream
		// somebody wants, so making it conditional on an empty list is the
		// plausible wrong turn. And the dialog stays: the rows of a lookup
		// arrive in it, where it used to close and be reopened.
		const auto offer = [&](media_detector *det, const QString &host) {
			media_dialog dlg(det, &players, &downloads, &proxy, &tap,
			                  &assembly, nullptr);
			dlg.set_site(host, "n1", stream_context{});
			QPushButton *refresh = dlg.findChild<QPushButton *>("media_refresh");
			if (!refresh)
				return QStringLiteral("no such button");
			int fired = 0;
			QObject::connect(&dlg, &media_dialog::refresh_requested,
			                  [&fired] { ++fired; });
			refresh->click();
			return QString("fired=%1 accepted=%2").arg(fired)
			           .arg(dlg.result() == QDialog::Accepted ? 1 : 0);
		};

		check(offer(&detector, "example.invalid") == "fired=1 accepted=0",
		       QString("with rows in the list (%1)")
		           .arg(offer(&detector, "example.invalid")));
		media_detector empty;
		check(offer(&empty, "nothing.invalid") == "fired=1 accepted=0",
		       QString("and with nothing detected at all (%1)")
		           .arg(offer(&empty, "nothing.invalid")));
	}

	// **A second video on a site listed the first one's streams**: rows were
	// kept per site and nothing took a lookup's away. Now a page's rows
	// replace the site's vouched ones, and what detection found stays.
	// **A long title stayed cut off whatever anybody did**: the column that
	// held it was stretched, and a stretched column cannot be dragged. The
	// holder, 2026-10-22.
	section("every column can be dragged, and one fills what is left");
	{
		QTreeWidget list;
		list.setHeaderLabels({ "Type", "Name", "Host" });
		list_columns::resizable(&list, 1);
		list.resize(600, 300);
		list.show();
		QCoreApplication::processEvents();
		QHeaderView *h = list.header();
		check(h->sectionResizeMode(1) == QHeaderView::Interactive &&
		          h->sectionResizeMode(0) == QHeaderView::Interactive,
		      "the filling column is draggable like the rest");
		const int room = list.viewport()->width();
		check(h->sectionSize(0) + h->sectionSize(1) + h->sectionSize(2) == room,
		      QString("and fills the width (%1 of %2)")
		          .arg(h->sectionSize(0) + h->sectionSize(1) + h->sectionSize(2)).arg(room));
		h->resizeSection(0, h->sectionSize(0) + 40);
		check(h->sectionSize(0) + h->sectionSize(1) + h->sectionSize(2) == room,
		      "widening a neighbour takes the width from it");
		h->resizeSection(1, 90);
		list.resize(800, 300);
		QCoreApplication::processEvents();
		check(h->sectionSize(1) == 90, "and once dragged itself, it keeps its width");
	}

	section("a page's looked-up rows replace another page's, and only those");
	{
		media_detector det;
		media_item seen;
		seen.url = QUrl("https://cdn.invalid/seen.m3u8");
		det.add_item("v.invalid", seen);
		auto vouched = [](const QString &url) {
			media_item m;
			m.url         = QUrl(url);
			m.known_media = true;
			return m;
		};
		det.replace_vouched("v.invalid", { vouched("https://cdn.invalid/a1"),
		                                   vouched("https://cdn.invalid/a2") });
		check(det.items_for("v.invalid").size() == 3, "the first video's two rows join it");
		det.replace_vouched("v.invalid", { vouched("https://cdn.invalid/b1") });
		QStringList urls;
		for (const media_item &m : det.items_for("v.invalid"))
			urls << m.url.toString();
		check(urls == QStringList({ "https://cdn.invalid/b1", "https://cdn.invalid/seen.m3u8" }),
		      QString("the second's replace them, and detection's row stays (%1)")
		          .arg(urls.join(", ")));
		bool updated = false;
		QObject::connect(&det, &media_detector::site_updated, [&] { updated = true; });
		det.replace_vouched("v.invalid", {});
		check(updated && det.items_for("v.invalid").size() == 1,
		      "and an empty answer clears them, saying so");
	}

	// **One row for the video, its sizes under it, each size's formats under
	// that** -- the holder, 2026-10-22, after five formats of every size read
	// as copies. The row shown is the one Save takes for the picture.
	section("a video's sizes and formats fold under one row");
	{
		media_detector det;
		auto row = [](const QString &url, int height, const QString &group, bool lead,
		              const QString &variant) {
			media_item m;
			m.url         = QUrl(url);
			m.known_media = true;
			m.has_audio   = false;
			m.audio       = QUrl("https://cdn.invalid/sound");
			m.height      = height;
			m.group       = group;
			m.group_lead  = lead;
			m.variant     = variant;
			m.label       = "[video] Clip · " + variant;
			m.title       = "Clip";
			return m;
		};
		media_item sound;
		sound.url = QUrl("https://cdn.invalid/sound");
		sound.known_media = true;
		sound.has_video   = false;
		sound.variant     = "opus 160 kbit/s";
		sound.label       = "[video] Clip · opus 160 kbit/s · sound only";
		sound.title       = "Clip";
		// In the order an answer lists them, worst first and mixed.
		det.replace_vouched("v.invalid", {
			row("https://cdn.invalid/720-vp9", 720, "720p60", false, "720p60 · VP9"),
			row("https://cdn.invalid/720-avc", 720, "720p60", true, "720p60 · H.264"),
			row("https://cdn.invalid/1080-av1", 1080, "1080p60", false, "1080p60 · AV1"),
			row("https://cdn.invalid/1080-avc", 1080, "1080p60", true, "1080p60 · H.264"),
			row("https://cdn.invalid/1440-vp9", 1440, "1440p60", true, "1440p60 · VP9"),
			sound });
		media_dialog dlg(&det, &players, &downloads, &proxy, &tap, &assembly, nullptr);
		dlg.set_site("v.invalid", "n1", stream_context{});
		auto *list = dlg.findChild<QTreeWidget *>();
		check(list && list->topLevelItemCount() == 2,
		      QString("two rows: the video and its sound (%1)")
		          .arg(list ? list->topLevelItemCount() : -1));
		QTreeWidgetItem *video = list ? list->topLevelItem(0) : nullptr;
		// **Named for the video, then the version it plays** -- the holder,
		// 2026-10-23, after the title had stood only above the list.
		check(video && video->text(0) == "Clip · 1080p60 · H.264",
		      QString("the video's row is the video, and what Save takes, the best "
		              "up to 1080p (%1)").arg(video ? video->text(0) : QString()));
		check(list && list->topLevelItemCount() > 1 &&
		          list->topLevelItem(1)->text(0) == "Clip · sound only · opus 160 kbit/s",
		      QString("and the sound's row in the same pattern (%1)")
		          .arg(list && list->topLevelItemCount() > 1 ? list->topLevelItem(1)->text(0)
		                                                     : QString()));
		QStringList sizes;
		for (int i = 0; video && i < video->childCount(); ++i)
			sizes << video->child(i)->text(0);
		check(sizes == QStringList({ "1440p60 · VP9", "1080p60 · H.264", "720p60 · H.264" }),
		      QString("under it each size, largest first, by its lead (%1)")
		          .arg(sizes.join(" | ")));
		QTreeWidgetItem *p1080 = video && video->childCount() > 1 ? video->child(1) : nullptr;
		check(p1080 && p1080->childCount() == 1 && p1080->child(0)->text(0) == "1080p60 · AV1",
		      "and under a size its other formats");
		check(video && !video->isExpanded(), "folded until opened");
		// **No Type column, and no Host on a narrow screen** -- the holder,
		// 2026-10-22, from the phone screenshots. The kind is a mark, and
		// both are said in the tooltip.
		check(list && list->columnCount() == 3 && list->headerItem()->text(0) == "Name",
		      "the name is the first column, with no Type before it");
		check(video && !video->icon(0).isNull() &&
		          video->toolTip(0) == "File from cdn.invalid",
		      QString("its kind is a mark, said in the tooltip with the host (%1)")
		          .arg(video ? video->toolTip(0) : QString()));
		// Shown, since a hidden dialog is told of its size only when it is.
		dlg.show();
		dlg.resize(400, 600);
		QCoreApplication::processEvents();
		check(list && list->isColumnHidden(1),
		      QString("Host is hidden on a narrow screen (%1 wide)").arg(dlg.width()));
		auto watch_text = [&] {
			auto *b = dlg.findChild<QPushButton *>("media_watch");
			return b ? b->text() : QString("(none)");
		};
		check(watch_text() == "▶",
		      QString("and the buttons are icons alone (%1)").arg(watch_text()));
		dlg.resize(900, 600);
		QCoreApplication::processEvents();
		check(list && !list->isColumnHidden(1) && watch_text() == "▶ Watch",
		      QString("and on a wide one Host is shown and the buttons have words (%1)")
		          .arg(watch_text()));
		dlg.hide();
		const QList<media_item> items = det.items_for("v.invalid");
		const int pick = media_detector::best_picture(items, 1080);
		check(pick >= 0 && items[pick].url.toString() == "https://cdn.invalid/1080-avc",
		      "and Save takes that same row, the size's lead");
	}

	// **The cache was gone after a restart**: it lived in memory only. The
	// holder, 2026-10-22.
	section("the lookups survive a restart, and lapsed ones do not");
	{
		QTemporaryDir dir;
		const QString path = dir.filePath("media-lookups.json");
		const QDateTime now = QDateTime::fromSecsSinceEpoch(1761100000, QTimeZone::UTC);
		media_item r;
		r.url        = QUrl("https://cdn.invalid/a?expire=" + QString::number(1761100000 + 7200));
		r.label      = "[video] Clip · 1080p60 · H.264";
		r.group      = "1080p60";
		r.group_lead = true;
		r.variant    = "1080p60 · H.264";
		r.known_media = true;
		r.headers.insert("Referer", "https://v.invalid/");
		media_lookups before;
		before.finish(QUrl("https://v.invalid/watch?v=1"), { r }, "found it", now);
		before.fail(QUrl("https://v.invalid/watch?v=2"), "Unsupported URL", now);
		before.start(QUrl("https://v.invalid/watch?v=3"));
		check(before.save(path, now), "written");

		media_lookups after;
		check(after.load(path, now.addSecs(60)), "and read back");
		const media_lookup *e = after.find(QUrl("https://v.invalid/watch?v=1"), now.addSecs(60));
		check(e && e->st == media_lookup::state::done && e->note == "found it" &&
		          e->rows.size() == 1 && e->rows[0].url == r.url &&
		          e->rows[0].group_lead && e->rows[0].variant == r.variant &&
		          e->rows[0].headers.value("Referer") == "https://v.invalid/",
		      "a finished lookup comes back whole");
		check(after.find(QUrl("https://v.invalid/watch?v=2"), now.addSecs(60)),
		      "a failure too, while it is kept");
		check(!after.find(QUrl("https://v.invalid/watch?v=3"), now.addSecs(60)),
		      "but not one that was still running");
		media_lookups later;
		check(later.load(path, now.addSecs(2 * 3600)) &&
		          !later.find(QUrl("https://v.invalid/watch?v=1"), now.addSecs(2 * 3600)),
		      "and one that lapsed while closed is not read back");
		media_lookups none;
		check(none.load(dir.filePath("absent.json"), now), "an absent file is an empty cache");

		// An answer read by an older build is looked up again, not listed:
		// it was read before the rules could tell a mix.
		QFile older(dir.filePath("older.json"));
		older.open(QIODevice::WriteOnly);
		QJsonObject entry;
		entry.insert("page", QStringLiteral("https://v.invalid/watch?v=1"));
		entry.insert("failed", false);
		entry.insert("expires", double(1761100000 + 3600));
		entry.insert("note", QStringLiteral("old"));
		entry.insert("rows", QJsonArray());
		older.write(QJsonDocument(QJsonArray{ entry }).toJson());
		older.close();
		media_lookups stale;
		check(stale.load(older.fileName(), now) &&
		          !stale.find(QUrl("https://v.invalid/watch?v=1"), now),
		      "an answer from an older reading is not read back");
	}

	// **One pattern for every row**, whatever found it -- the holder,
	// 2026-10-23, finding names, addresses and descriptions side by side.
	// **A saved stream is named for what it is.** Most sites call the
	// playlist index.m3u8, so every save was index.ts -- and the second
	// overwrote the first.
	section("a saved stream is named for what it is");
	{
		media_item m;
		m.kind = media_kind::hls;
		m.url = QUrl("https://cdn.invalid/v/123/index.m3u8");
		check(stream_save_name(m, "Rivers rise: a report / part 2") == "Rivers rise a report part 2",
		      QString("index.m3u8 takes the page's title, made safe (%1)")
		        .arg(stream_save_name(m, "Rivers rise: a report / part 2")));
		m.url = QUrl("https://cdn.invalid/v/123/chunklist_w1234.m3u8");
		check(stream_save_name(m, "News at six") == "News at six", "and so does a chunklist");
		m.url = QUrl("https://cdn.invalid/v/eurovision-final-2026.m3u8");
		check(stream_save_name(m, "Some page") == "eurovision-final-2026",
		      "a playlist with a real name keeps it");
		m.url = QUrl("https://cdn.invalid/v/master.m3u8");
		check(stream_save_name(m, QString()) == "master", "with no title, the file's own name");
		m.file_name = "20240101_Artist_-_Track_[x].mp4";
		check(stream_save_name(m, "Some page") == "20240101_Artist_-_Track_[x]",
		      "and the metadata's name wins over both");

		// **And never over an earlier save**, including the .mp4 a rewrap
		// made of it: the .ts goes after a rewrap, so a name free as .ts was
		// written over as .mp4 with ffmpeg's -y.
		auto write = [&](const QString &name) {
			QFile f(QDir(downloads_dir.path()).filePath(name));
			f.open(QIODevice::WriteOnly);
			f.write("an earlier save");
		};
		write("Taken.ts");
		write("Rewrapped.mp4");
		{
			stream_assembly naming(&players, &downloads, &proxy, nullptr);
			media_item one = item;
			one.file_name = "Taken.ts";
			naming.save(one, stream_context{});
			check(QFileInfo(naming.output_path()).fileName() == "Taken (2).ts",
			      QString("a name already saved gets a number (%1)")
			        .arg(QFileInfo(naming.output_path()).fileName()));
		}
		{
			stream_assembly naming(&players, &downloads, &proxy, nullptr);
			media_item two = item;
			two.file_name = "Rewrapped.ts";
			naming.save(two, stream_context{});
			check(QFileInfo(naming.output_path()).fileName() == "Rewrapped (2).ts",
			      QString("and so does one whose rewrap is already there (%1)")
			        .arg(QFileInfo(naming.output_path()).fileName()));
		}
	}

	section("every row is named in one pattern");
	{
		media_item seen;
		seen.kind = media_kind::hls;
		seen.url  = QUrl("https://cdn.invalid/hd/master.m3u8");
		seen.hint = "hd/master.m3u8";
		// **Named by its file, not the page**: the page's title is its
		// video's, and every sound a page loaded was named as that video.
		check(media_row_name(seen, "A page", false) == "master.m3u8 · stream · cdn.invalid",
		      QString("a row seen in the page is named by its file, then kind and "
		              "host (%1)").arg(media_row_name(seen, "A page", false)));
		media_item captured;
		captured.url     = QUrl::fromLocalFile("/tmp/c.webm");
		captured.origin  = "recorded by Capture";
		captured.variant = "12 MB";
		check(media_row_name(captured, "A page", false) == "A page · recorded by Capture · 12 MB",
		      QString("a capture says so after the name (%1)")
		          .arg(media_row_name(captured, "A page", false)));
		media_item learned;
		learned.kind   = media_kind::dash;
		learned.origin = "from this site's extractor";
		check(media_row_name(learned, "A page", false) ==
		          "A page · from this site's extractor · stream",
		      "and so does what this site's extractor found");
		media_item looked;
		looked.known_media = true;
		looked.title   = "Odota mua";
		looked.variant = "1080p60 · H.264 · 258 MB";
		check(media_row_name(looked, "A page", false) == "Odota mua · 1080p60 · H.264 · 258 MB" &&
		          media_row_name(looked, "A page", true) == "1080p60 · H.264 · 258 MB",
		      "a looked-up row by its title, and folded under its video without it");
	}

	// **What is not the video folds away once a lookup found it**, under
	// one closed row -- the holder, 2026-10-23.
	section("a page's other media folds under one row beside a found video");
	{
		media_detector det;
		auto seen_file = [](const QString &url) {
			media_item m;
			m.url  = QUrl(url);
			m.hint = QUrl(url).fileName();
			return m;
		};
		det.add_item("v.invalid", seen_file("https://static.invalid/sfx/click.mp3"));
		det.add_item("v.invalid", seen_file("https://static.invalid/sfx/jingle.mp3"));
		auto top_texts = [&](media_detector *d) {
			media_dialog dlg(d, &players, &downloads, &proxy, &tap, &assembly, nullptr);
			dlg.set_page_title("A video");
			dlg.set_site("v.invalid", "n1", stream_context{});
			QStringList out;
			auto *list = dlg.findChild<QTreeWidget *>();
			for (int i = 0; list && i < list->topLevelItemCount(); ++i)
				out << list->topLevelItem(i)->text(0) +
				         (list->topLevelItem(i)->childCount()
				            ? QString(" [%1 under it]").arg(list->topLevelItem(i)->childCount())
				            : QString());
			return out;
		};
		// Newest first, as `add_item` files them.
		const QStringList alone = { "jingle.mp3 · file · static.invalid",
		                            "click.mp3 · file · static.invalid" };
		check(top_texts(&det) == alone,
		      QString("with nothing looked up, they stand on their own (%1)")
		          .arg(top_texts(&det).join(" | ")));
		media_item video;
		video.url         = QUrl("https://cdn.invalid/v.mp4");
		video.known_media = true;
		video.title       = "A video";
		video.variant     = "720p · H.264";
		det.replace_vouched("v.invalid", { video });
		const QStringList with = top_texts(&det);
		check(with.size() == 2 && with[0] == "A video · 720p · H.264" &&
		          with[1] == "Also on this page (2) [2 under it]",
		      QString("beside a found video they fold under one row (%1)").arg(with.join(" | ")));
	}

	// The cache those rows come from: per page, and only while true.
	section("a lookup is kept per page until its addresses lapse");
	{
		const QDateTime now = QDateTime::fromSecsSinceEpoch(1761100000, QTimeZone::UTC);
		media_lookups cache;
		const QUrl page("https://v.invalid/watch?v=1#t=30");
		media_item signed_row;
		signed_row.url = QUrl(QString("https://cdn.invalid/play?expire=%1&x=1")
		                          .arg(1761100000 + 3 * 3600));
		cache.finish(page, { signed_row }, "found", now);
		check(cache.find(QUrl("https://v.invalid/watch?v=1"), now) != nullptr,
		      "the same page without its fragment is the same entry");
		check(!cache.find(QUrl("https://v.invalid/watch?v=2"), now),
		      "another video is another entry");
		check(cache.find(page, now.addSecs(50 * 60)) != nullptr,
		      "kept within the hour");
		check(!cache.find(page, now.addSecs(61 * 60)),
		      "and not past it, though the address claims three");

		media_item soon;
		soon.url = QUrl("https://cdn.invalid/m/expire/" + QString::number(1761100000 + 20 * 60) + "/x");
		cache.finish(page, { soon }, "found", now);
		check(cache.find(page, now.addSecs(14 * 60)) != nullptr &&
		          !cache.find(page, now.addSecs(16 * 60)),
		      "an address that lapses in twenty minutes is dropped five before it");

		cache.fail(page, "Unsupported URL", now);
		check(cache.find(page, now.addSecs(9 * 60)) &&
		          cache.find(page, now.addSecs(9 * 60))->st == media_lookup::state::failed,
		      "a failure is kept a while, so reopening does not rerun it");
		check(!cache.find(page, now.addSecs(11 * 60)), "and then tried again");

		cache.start(page);
		check(cache.find(page, now.addSecs(100 * 3600)) != nullptr,
		      "one still running never lapses");
		check(cache.clear() == 1 && !cache.find(page, now), "and clearing empties it");
	}

	// **One Save for what yt-dlp found**, asked each time by the holder's
	// choice, the picture capped at 1080p: the 2160p of an hour-long set is
	// 4.2 GB.
	section("one Save picks the sound, the picture up to 1080p, or both");
	{
		media_detector det;
		const QUrl best_sound("https://cdn.invalid/a-best.m4a");
		auto add = [&](const QString &url, bool v, bool a, int h, int rank,
		               const QUrl &audio = QUrl()) {
			media_item m;
			m.kind        = media_kind::direct;
			m.url         = QUrl(url);
			m.label       = url;
			m.file_name   = QUrl(url).fileName();
			m.known_media = true;
			m.has_video   = v;
			m.has_audio   = a;
			m.height      = h;
			m.rank        = rank;
			m.audio       = audio;
			if (!audio.isEmpty())
				m.audio_file_name = audio.fileName();
			det.add_item("yt.invalid", m);
		};
		add("https://cdn.invalid/a-low.m4a", false, true, 0, 100001);
		add(best_sound.toString(), false, true, 0, 100002);
		add("https://cdn.invalid/v2160.mp4", true, false, 2160, 300000, best_sound);
		add("https://cdn.invalid/v1080.mp4", true, false, 1080, 290000, best_sound);
		add("https://cdn.invalid/v720.mp4", true, false, 720, 280000, best_sound);
		add("https://cdn.invalid/both360.mp4", true, true, 360, 270000);

		const QList<media_item> items = det.items_for("yt.invalid");
		const int s = media_detector::best_sound(items);
		const int p = media_detector::best_picture(items, 1080);
		check(s >= 0 && items[s].url == best_sound, "the best sound alone");
		check(p >= 0 && items[p].url.fileName() == "v1080.mp4",
		      QString("the tallest heard picture at or below the cap (%1)")
		          .arg(p >= 0 ? items[p].url.fileName() : QString("none")));
		const int over = media_detector::best_picture(items, 240);
		check(over >= 0 && items[over].url.fileName() == "both360.mp4",
		      "and the smallest there is when nothing fits under it");

		download_manager dm;
		auto *src = new fake_plain_source;
		dm.add_source(src);
		media_dialog dlg(&det, &players, &dm, &proxy, &tap, &assembly, nullptr);
		dlg.set_site("yt.invalid", "n1", stream_context{});
		auto *save = dlg.findChild<QPushButton *>("media_save");
		check(save && !save->isHidden(), "the Save button is offered on yt-dlp's rows");
		auto choose = [&](const char *name) {
			for (QAction *a : dlg.findChildren<QAction *>())
				if (a->objectName() == name)
					a->trigger();
		};
		auto urls = [&] {
			QStringList out;
			for (const download_job &j : dm.jobs())
				out << j.url.fileName() + (j.sound_job ? "+pair" : "");
			return out;
		};

		choose("media_save_sound");
		check(urls() == QStringList{ "a-best.m4a" },
		      QString("Sound only saves the best sound (%1)").arg(urls().join(", ")));
		choose("media_save_picture");
		check(urls().size() == 3 && urls().contains("v1080.mp4+pair") &&
		      urls().count("a-best.m4a") == 2,
		      QString("Picture and sound pairs 1080p with its own sound, leaving "
		               "the sound already saving alone (%1)").arg(urls().join(", ")));
		choose("media_save_picture");
		check(urls().size() == 3, "and asked again is the pair already running");

		download_manager dm2;
		dm2.add_source(new fake_plain_source);
		media_dialog dlg2(&det, &players, &dm2, &proxy, &tap, &assembly, nullptr);
		dlg2.set_site("yt.invalid", "n1", stream_context{});
		for (QAction *a : dlg2.findChildren<QAction *>())
			if (a->objectName() == "media_save_both")
				a->trigger();
		QStringList both;
		for (const download_job &j : dm2.jobs())
			both << j.url.fileName() + (j.sound_job ? "+pair" : "");
		check(both.size() == 3 && both.contains("v1080.mp4+pair") &&
		      both.count("a-best.m4a") == 2,
		      QString("Both is the pair and the sound alone, as two files (%1)")
		          .arg(both.join(", ")));

		media_detector plain;
		media_item seen;
		seen.kind = media_kind::hls;
		seen.url  = QUrl("https://cdn.invalid/seen.m3u8");
		plain.add_item("plain.invalid", seen);
		media_dialog dlg3(&plain, &players, &dm2, &proxy, &tap, &assembly, nullptr);
		dlg3.set_site("plain.invalid", "n1", stream_context{});
		auto *save3 = dlg3.findChild<QPushButton *>("media_save");
		check(save3 && save3->isHidden(),
		      "and not where nothing was vouched for, where it could not choose");
	}

	// **Hidden where saving is against a service's terms**, on the holder's
	// ruling of 2026-10-22: deactivate only what is against policy. So on
	// YouTube in the Android build the row and its Watch stay, and Download
	// and Save are not shown; elsewhere, and on the desktop, nothing changes.
	section("on Android, saving is hidden on YouTube and nowhere else");
	{
		media_detector det;
		auto add = [&](const QString &site, const QString &url) {
			media_item m;
			m.kind        = media_kind::direct;
			m.url         = QUrl(url);
			m.label       = url;
			m.known_media = true;
			det.add_item(site, m);
		};
		add("www.youtube.com", "https://rr1.googlevideo.com/videoplayback?itag=18");
		add("video.example", "https://cdn.example/clip.mp4");
		download_manager dm;
		dm.add_source(new fake_plain_source);
		auto shown = [&](const QString &site, const QString &name) {
			media_dialog dlg(&det, &players, &dm, &proxy, &tap, &assembly, nullptr);
			dlg.set_site(site, "n1", stream_context{});
			for (QPushButton *b : dlg.findChildren<QPushButton *>())
				if (b->text().contains(name))
					return !b->isHidden();
			return false;
		};
		media_saving_as_android(true);
		check(!shown("www.youtube.com", "Download") && !shown("www.youtube.com", "Save"),
		      "Download and Save are not shown on YouTube");
		check(shown("www.youtube.com", "Watch"), "while the row and its Watch stay");
		check(shown("video.example", "Download") && shown("video.example", "Save"),
		      "and another site keeps both");
		media_saving_as_android(false);
		check(shown("www.youtube.com", "Download"),
		      "and the desktop hides nothing on YouTube");
	}

	section("an assembly outlives the dialog that started it");

	QString out;
	qint64  at_close = 0;
	int     said_at_close = 0;
	{
		media_dialog dlg(&detector, &players, &downloads, &proxy, &tap,
		                  &assembly, nullptr);
		dlg.set_site("example.invalid", "n1", stream_context{});

		QPushButton *watch = nullptr;
		for (QPushButton *b : dlg.findChildren<QPushButton *>())
			if (b->text().contains("Watch"))
				watch = b;
		check(watch && watch->isEnabled(),
		       "the dialog offers Watch on an HLS row");
		if (!watch) {
			std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
			return g_fail ? 1 : 0;
		}
		watch->click();

		// Wait for the first segment to be on disk, which is the moment the
		// player is handed the file and the moment the defect can bite.
		QElapsedTimer t;
		t.start();
		while (t.elapsed() < 8000) {
			out = assembly.output_path();
			if (!out.isEmpty() && QFileInfo(out).size() > 0)
				break;
			spin(25);
		}
		at_close      = QFileInfo(out).size();
		said_at_close = said.count();
		check(at_close > 0, "a segment lands while the dialog is open");
		check(assembly.running(),
		       "and the assembly is still running when it is closed");
	}

	// The dialog is gone. Everything below is about what it took with it.
	check(QFileInfo::exists(out),
	       "the assembled file survives the dialog closing");

	QElapsedTimer t;
	t.start();
	while (assembly.running() && t.elapsed() < 12000)
		spin(50);

	const qint64 final_size = QFileInfo(out).size();
	check(final_size > at_close,
	       "and goes on growing once nobody is watching it");
	check(said.count() > said_at_close,
	       "and goes on saying so, which is all the window has left to show");

	QFile f(out);
	QByteArray got;
	if (f.open(QIODevice::ReadOnly))
		got = f.readAll();
	check(got == whole_stream(),
	       "the whole stream is there, in order, with nothing repeated");

	// The scratch directory belongs to the assembly, so it is still there for
	// the next stream too -- a second Watch after the first dialog has closed
	// must have somewhere to write.
	check(!assembly.scratch_path().isEmpty() &&
	       QFileInfo(assembly.scratch_path()).isDir(),
	       "and the scratch directory is still there for the next one");

	section("a player that vanishes mid-stream does not take the proxy with it");

	// **Not a regression test, and labelled so it is not mistaken for one.**
	// It passes with the guards and without them, and an instrumented guard
	// never fired against it, so it does not demonstrate the hazard below --
	// it is a smoke test that a player vanishing mid-stream leaves the proxy
	// serving. The section after this one reaches the free.
	//
	// `serve_file` holds a raw pointer to the client
	// across `processEvents` and `waitForBytesWritten`, both of which run the
	// event loop, while `on_connection` wires `disconnected` to
	// `deleteLater()`. A player that closes mid-stream -- which is what one
	// does every time it probes or seeks -- destroyed the socket under the
	// loop, and the next `state()`, `write()` or `disconnectFromHost()` read
	// freed memory.
	//
	// **Driven by signals under one pump, and the first version of this was
	// not** -- which is the part of this worth keeping. Client and server share a thread here, so a sequential
	// `waitForReadyRead` lets `serve_file` run to completion inside it: the
	// abort then lands after the stream rather than during it, and the defect
	// is never touched. Worse, the parked client drains nothing, so the
	// server's `waitForBytesWritten` times out on every chunk and the test
	// deadlocks on flow control -- which is how that version failed against
	// the fixed code and gave the game away.
	//
	// A survived crash is not observable from inside the process, so the
	// assertion is that the proxy still serves afterwards: that says the loop
	// came out, not merely that this run happened not to fault.
	{
		QTemporaryDir served;
		const QString path = served.filePath("stream.bin");
		{
			QFile f(path);
			f.open(QIODevice::WriteOnly);
			f.write(QByteArray(256 * 1024, 'x'));   // several passes of the loop
		}

		local_proxy p2;
		check(p2.start(), "a proxy with a file to serve");
		const QUrl u = p2.publish_file(path, "application/octet-stream");
		check(u.isValid() && u.port() > 0, "which published it");

		const QByteArray req = ("GET " + u.path() + " HTTP/1.1\r\nHost: "
		                         + u.host() + "\r\n\r\n").toUtf8();
		auto pump = [](int ms) {
			QElapsedTimer t;
			t.start();
			while (t.elapsed() < ms)
				QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
		};

		QTcpSocket first;
		bool gone = false;
		QObject::connect(&first, &QTcpSocket::connected,
		                  [&] { first.write(req); });
		QObject::connect(&first, &QTcpSocket::readyRead, [&] {
			// Inside the server's own processEvents: this is the moment the
			// socket is destroyed under the serving loop.
			if (!gone) {
				gone = true;
				first.abort();
			}
		});
		first.connectToHost(u.host(), quint16(u.port()));
		QElapsedTimer t;
		t.start();
		while (t.elapsed() < 5000 && !gone)
			QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
		check(gone, "a player connects and goes away mid-stream");
		pump(1500);

		QTcpSocket second;
		QByteArray got;
		QObject::connect(&second, &QTcpSocket::connected,
		                  [&] { second.write(req); });
		QObject::connect(&second, &QTcpSocket::readyRead,
		                  [&] { got += second.readAll(); });
		second.connectToHost(u.host(), quint16(u.port()));
		t.restart();
		while (t.elapsed() < 8000 && !got.contains("200"))
			QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
		check(got.contains("200"),
		       QString("and the proxy still serves afterwards (%1 bytes back)")
		         .arg(got.size()));
		second.abort();
		pump(800);
	}

	section("a player that leaves during a nested event loop takes nothing with it");

	// **This reaches the free the section above could not.** The difference is a
	// loop deeper than `serve_file`'s own. A deferred delete runs only on coming
	// back out to a shallower loop than the one it was posted from, so a
	// disconnect heard at `serve_file`'s depth waits for the stack to unwind, and
	// nothing happens. Heard inside anything deeper -- a dialog, a menu, a spin
	// like this one -- the socket is deleted the moment control is back in
	// `serve_file`. `alive` covers that frame. It cannot cover Qt's own above it:
	// `serve_file` ran inside the socket's `readyRead`, and on the way out Qt goes
	// on to emit `channelReadyRead` on the object just freed. SIGSEGV, in
	// `QIODevice::channelReadyRead`, which is how `try_watch` died 2 runs in 3.
	{
		QTemporaryDir served;
		const QString path = served.filePath("arriving.bin");
		{
			QFile f(path);
			f.open(QIODevice::WriteOnly);
			f.write(QByteArray(64 * 1024, 'x'));
		}
		local_proxy p3;
		check(p3.start(), "a proxy serving a file that is still arriving");
		// Promised larger than it is, so the reader catches up and the loop waits.
		const QUrl u = p3.publish_file(path, "application/octet-stream",
		                               [] { return qint64(64 * 1024); },
		                               [] { return qint64(1024 * 1024); });
		const QByteArray req = ("GET " + u.path() + " HTTP/1.1\r\nHost: "
		                         + u.host() + "\r\n\r\n").toUtf8();

		QTcpSocket player;
		QByteArray seen;
		bool gone = false;
		QObject::connect(&player, &QTcpSocket::connected, [&] { player.write(req); });
		QObject::connect(&player, &QTcpSocket::readyRead, [&] {
			seen += player.readAll();
			if (gone || seen.size() < 64 * 1024)
				return;
			gone = true;
			player.abort();
			QEventLoop deeper;
			QTimer::singleShot(400, &deeper, &QEventLoop::quit);
			deeper.exec();
		});
		player.connectToHost(u.host(), quint16(u.port()));
		QElapsedTimer t;
		t.start();
		while (t.elapsed() < 8000 && !gone)
			QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
		check(gone, "the player read what there was and left");
		t.restart();
		while (t.elapsed() < 800)
			QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
		check(true, "and the process is still here to say so");
	}

	section("a retry pending from one assembly does not wake into the next");

	// **Press-scoped work outliving the press**, which is the same family as
	// the `Qt::UniqueConnection` defect above it: a failed segment schedules a
	// retry up to 1200 ms out, guarded by `if (!m_stopped)` -- and `start()`
	// sets that flag true through `stop()` and then straight back to false.
	// A retry pending from the previous press therefore passes its own guard
	// and drives the new run, racing its chain: both call `next_segment()`,
	// both advance `m_index`, and segments are duplicated or skipped.
	//
	// Asserted on the bytes rather than on a count, because the corruption is
	// in which segments landed and in what order.
	{
		// Stream A has a hole, so fetching it schedules a retry. Stream B is
		// whole. Disjoint bytes, so a mix-up is visible in the output.
		QByteArray want_b;
		cdn.files["/A0.ts"] = QByteArray(k_seg_size, 'p');
		// /A1.ts deliberately absent -> 404 -> retry scheduled
		QByteArray man_a = "#EXTM3U\n#EXT-X-TARGETDURATION:4\n"
		                    "#EXTINF:4.0,\n/A0.ts\n#EXTINF:4.0,\n/A1.ts\n"
		                    "#EXT-X-ENDLIST\n";
		cdn.files["/a.m3u8"] = man_a;

		QByteArray man_b = "#EXTM3U\n#EXT-X-TARGETDURATION:4\n";
		for (int i = 0; i < 4; ++i) {
			const QByteArray seg(k_seg_size, char('q' + i));
			cdn.files["/B" + QString::number(i) + ".ts"] = seg;
			man_b += "#EXTINF:4.0,\n/B" + QByteArray::number(i) + ".ts\n";
			want_b += seg;
		}
		man_b += "#EXT-X-ENDLIST\n";
		cdn.files["/b.m3u8"] = man_b;

		QTemporaryDir work;
		const QString out_a = work.filePath("a.ts");
		const QString out_b = work.filePath("b.ts");

		auto pump = [](int ms) {
			QElapsedTimer t;
			t.start();
			while (t.elapsed() < ms)
				QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
		};

		hls_assembler asmb(nullptr);
		bool b_done = false;
		QObject::connect(&asmb, &hls_assembler::completed,
		                  [&] { b_done = true; });

		stream_context ctx;
		asmb.start(QUrl(base + "/a.m3u8"), ctx, out_a);
		// A0 lands (120 ms), A1 answers 404 (120 ms), a retry is booked for
		// 400 ms after that. Start the next run inside that window.
		pump(350);
		asmb.start(QUrl(base + "/b.m3u8"), ctx, out_b);

		QElapsedTimer t;
		t.start();
		while (t.elapsed() < 8000 && !b_done)
			QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
		check(b_done, "the second assembly finishes");

		QFile f(out_b);
		f.open(QIODevice::ReadOnly);
		const QByteArray got = f.readAll();
		check(got == want_b,
		       QString("and holds exactly its own four segments (%1 of %2 bytes)")
		         .arg(got.size()).arg(want_b.size()));
		check(!got.contains('p'),
		       "with nothing from the assembly it replaced");
	}

	section("a capture the proxy cannot write is reported, not counted");
	{
		// The bytes were dropped and `received` simply stopped moving, so the
		// window's watchdog said "the page has stopped feeding its player" --
		// blaming the page for a file the browser could not write. Nothing
		// else in the path can tell those two apart, and the page keeps
		// posting either way because it is answered 204 regardless.
		//
		// `open_capture` refuses a path it cannot create, so the failure this
		// covers is the one that arrives AFTER a capture is open: a disk that
		// fills, a permission that changes, a removable volume unmounted.
		QTemporaryDir cdir;
		check(cdir.isValid(), "a scratch directory for the capture");
		local_proxy px;
		check(px.start(), "the proxy is listening");
		const QString cpath = QDir(cdir.path()).filePath("capture.bin");
		const QUrl curl = px.open_capture(cpath);
		check(!curl.isEmpty(), "and a capture is open");

		QStringList said;
		QObject::connect(&px, &local_proxy::failed,
		                  [&said](const QString &m) { said << m; });

		check(post_capture(curl, QByteArray(64, 'x')).startsWith("HTTP/1.1 204"),
		       "a chunk it can write is accepted");
		check(px.captured_bytes(curl) == 64, "and counted");
		check(said.isEmpty(), "with nothing reported");

		if (::geteuid() == 0) {
			std::printf("  --    running as root: a read-only file is still "
			             "writable, so the failed-write checks are skipped\n");
		} else {
			QFile::setPermissions(cpath, QFile::ReadOwner);
			post_capture(curl, QByteArray(64, 'y'));
			check(px.captured_bytes(curl) == 64,
			       "a chunk it cannot write is not counted");
			check(said.size() == 1, "and the failure is reported");
			check(said.size() == 1 && said.first().contains("Could not write"),
			       "naming the write rather than the page");
			// Once per capture, not once per POST: a page feeding a player
			// posts several times a second.
			post_capture(curl, QByteArray(64, 'z'));
			post_capture(curl, QByteArray(64, 'w'));
			check(said.size() == 1,
			       "said once for the capture, not once for every chunk");
			QFile::setPermissions(cpath, QFile::ReadOwner | QFile::WriteOwner);
		}
		px.close_capture(curl);
	}

	section("a capture that opens and then cannot be written is not counted");
	{
		// **The case the section above does not reach.** Making the file
		// read-only makes the *open* fail, which was always handled. What was
		// not is an open that succeeds and a write that does not: the write's
		// result was discarded and `received` advanced by what the page sent
		// rather than by what reached the disk. That removes the one symptom
		// either half has, because the reason a failure is reported at all is
		// that otherwise `received` stops and the watchdog blames the page.
		//
		// `/dev/full` is the portable way to ask for it on Linux: it opens,
		// accepts a truncate, and fails every write with ENOSPC -- a disk that
		// fills, without needing one.
		if (!QFileInfo("/dev/full").isWritable()) {
			std::printf("  --    no writable /dev/full here, so a write "
			             "that fails after a successful open cannot be "
			             "forced\n");
		} else {
			local_proxy fx;
			check(fx.start(), "the proxy is listening");
			const QUrl furl = fx.open_capture("/dev/full");
			check(!furl.isEmpty(), "and a capture opens on /dev/full");

			QStringList said;
			QObject::connect(&fx, &local_proxy::failed,
			                  [&said](const QString &m) { said << m; });

			check(post_capture(furl, QByteArray(64, 'x'))
			          .startsWith("HTTP/1.1 204"),
			       "the page is still answered 204, as it must be");
			check(fx.captured_bytes(furl) == 0,
			       QString("and nothing is counted, because nothing landed "
			                "(%1)").arg(fx.captured_bytes(furl)));
			check(said.size() == 1 && said.first().contains("Could not write"),
			       QString("with the write named rather than the page (%1)")
			           .arg(said.isEmpty() ? QString("nothing said")
			                                : said.first().left(40)));
			fx.close_capture(furl);
		}
	}

	section("a live playlist is asked again, and its new segments are taken");
	{
		// **The window a live list happened to offer was the whole capture.**
		// sec 11.3 promises the tee-to-disk trick gives full backward seek over
		// everything captured; that was true only of one read of the playlist.
		// The list is re-read now and whatever it has grown is appended.
		cdn.files["/g1.ts"] = QByteArray("AAAA");
		cdn.files["/g2.ts"] = QByteArray("BBBB");
		cdn.files["/g3.ts"] = QByteArray("CCCC");
		cdn.files["/g4.ts"] = QByteArray("DDDD");
		// First read: two segments, still live. TARGETDURATION 1 so the poll
		// interval sits on its floor and the case takes seconds.
		cdn.files["/grow.m3u8"] =
		  QByteArray("#EXTM3U\n#EXT-X-TARGETDURATION:1\n"
		              "#EXT-X-MEDIA-SEQUENCE:0\n"
		              "#EXTINF:1,\n/g1.ts\n#EXTINF:1,\n/g2.ts\n");
		// Second read: two more, and an end so the case terminates on the
		// playlist rather than on the stall bound -- thirty seconds of no
		// growth is the right production answer and the wrong test.
		cdn.then["/grow.m3u8"] =
		  QByteArray("#EXTM3U\n#EXT-X-TARGETDURATION:1\n"
		              "#EXT-X-MEDIA-SEQUENCE:0\n"
		              "#EXTINF:1,\n/g1.ts\n#EXTINF:1,\n/g2.ts\n"
		              "#EXTINF:1,\n/g3.ts\n#EXTINF:1,\n/g4.ts\n"
		              "#EXT-X-ENDLIST\n");

		QTemporaryDir gdir;
		check(gdir.isValid(), "a scratch directory for the growing capture");
		const QString gout = QDir(gdir.path()).filePath("grow.ts");

		hls_assembler ga;
		QStringList gfail;
		bool gdone = false;
		QList<int> gsteps;
		QObject::connect(&ga, &hls_assembler::failed,
		                  [&gfail](const QString &m) { gfail << m; });
		QObject::connect(&ga, &hls_assembler::completed,
		                  [&gdone] { gdone = true; });
		QObject::connect(&ga, &hls_assembler::progress,
		                  [&gsteps](qint64, int d, int) { gsteps << d; });
		ga.start(QUrl(QString("http://127.0.0.1:%1/grow.m3u8").arg(cdn.port)),
		          stream_context{}, gout);
		for (int i = 0; i < 200 && !gdone && gfail.isEmpty(); ++i)
			spin(50);

		check(gdone && gfail.isEmpty(),
		       QString("the assembly completes (%1)")
		           .arg(gfail.isEmpty() ? QString("completed") : gfail.first()));
		const QByteArray got = [&gout] {
			QFile f(gout); f.open(QIODevice::ReadOnly); return f.readAll();
		}();
		check(got == QByteArray("AAAABBBBCCCCDDDD"),
		       QString("with the segments the second read added, in order (%1)")
		           .arg(QString::fromLatin1(got)));
		check(cdn.asked.value("/grow.m3u8") >= 2,
		       QString("the playlist really was asked again (%1 times)")
		           .arg(cdn.asked.value("/grow.m3u8")));
		// **The two already-taken segments are not fetched twice.** The second
		// playlist lists all four; what makes the first two old is the media
		// sequence, not their absence.
		check(cdn.asked.value("/g1.ts") == 1 && cdn.asked.value("/g2.ts") == 1,
		       QString("and the first two are not re-fetched (%1, %2)")
		           .arg(cdn.asked.value("/g1.ts"))
		           .arg(cdn.asked.value("/g2.ts")));
		bool climbs = true;
		for (int i = 1; i < gsteps.size(); ++i)
			if (gsteps[i] < gsteps[i - 1])
				climbs = false;
		check(gsteps.size() >= 4 && climbs,
		       QString("progress climbs across the re-poll rather than "
		                "restarting (%1 reports)").arg(gsteps.size()));
		check(!ga.was_live(),
		       "and the capture knows the list ended, since the second read "
		       "carried ENDLIST");
	}

	section("the dialog routes a DASH row to the assembler, as it does HLS");
	{
		// **The condition that makes any of this reachable.** The dialog sent
		// HLS to the assembler and handed every other manifest straight to the
		// player, so an MPD reached the assembler from nowhere -- the engine
		// could take one and nothing gave it one. Driven through the button
		// rather than the private method, which is how the section above
		// drives Watch and is the only door a person has.
		cdn.files["/init.mp4"] = QByteArray("INIT");
		cdn.files["/s1.m4s"]   = QByteArray("ONE");
		cdn.files["/s2.m4s"]   = QByteArray("TWO");
		cdn.files["/routed.mpd"] =
		  QByteArray("<?xml version=\"1.0\"?>\n"
		              "<MPD mediaPresentationDuration=\"PT4S\"><Period>\n"
		              "  <AdaptationSet mimeType=\"video/mp4\">\n"
		              "    <Representation id=\"v\" bandwidth=\"1\">\n"
		              "      <SegmentList>\n"
		              "        <Initialization sourceURL=\"/init.mp4\"/>\n"
		              "        <SegmentURL media=\"/s1.m4s\"/>\n"
		              "        <SegmentURL media=\"/s2.m4s\"/>\n"
		              "      </SegmentList>\n"
		              "    </Representation>\n"
		              "  </AdaptationSet></Period></MPD>\n");

		media_detector det2;
		media_item mpd;
		mpd.kind  = media_kind::dash;
		mpd.label = "routed.mpd";
		mpd.url   = QUrl(base + "/routed.mpd");
		det2.add_item("example.invalid", mpd);

		stream_assembly asm2(&players, &downloads, &proxy, nullptr);
		media_dialog dlg2(&det2, &players, &downloads, &proxy, &tap,
		                   &asm2, nullptr);
		dlg2.set_site("example.invalid", "n2", stream_context{});

		QPushButton *w = nullptr;
		for (QPushButton *b : dlg2.findChildren<QPushButton *>())
			if (b->text().contains("Watch"))
				w = b;
		check(w && w->isEnabled(),
		       "a DASH row offers Watch with a player that reads no manifests");
		if (w) {
			w->click();
			for (int i = 0; i < 120 && !asm2.running() &&
			                  asm2.output_path().isEmpty(); ++i)
				spin(50);
			check(!asm2.output_path().isEmpty(),
			       QString("and pressing it starts an assembly rather than "
			                "handing the MPD to the player (%1)")
			           .arg(asm2.output_path().isEmpty() ? QString("nothing")
			                                              : QString("started")));
		}
	}

	section("an MPD is assembled through the same engine, or refused by name");
	{
		// **The engine below the manifest is general over an ordered list of
		// segment URLs**, and a DASH representation is exactly that plus an
		// initialisation segment that goes first -- so DASH converts into the
		// same list rather than getting a second assembler. These drive
		// `hls_assembler` directly, because the manifest grammar is what is
		// under test and `stream_assembly` adds a player and a proxy to it.
		const QString base = QString("http://127.0.0.1:%1").arg(cdn.port);
		cdn.files["/init.mp4"]  = QByteArray("INIT");
		cdn.files["/s1.m4s"]    = QByteArray("ONE");
		cdn.files["/s2.m4s"]    = QByteArray("TWO");
		cdn.files["/s3.m4s"]    = QByteArray("THREE");
		cdn.files["/one.mpd"]   =
		  QByteArray("<?xml version=\"1.0\"?>\n"
		              "<MPD mediaPresentationDuration=\"PT4S\"><Period>\n"
		              "  <AdaptationSet mimeType=\"video/mp4\">\n"
		              "    <Representation id=\"v\" bandwidth=\"1\">\n"
		              "      <SegmentList>\n"
		              "        <Initialization sourceURL=\"/init.mp4\"/>\n"
		              "        <SegmentURL media=\"/s1.m4s\"/>\n"
		              "        <SegmentURL media=\"/s2.m4s\"/>\n"
		              "      </SegmentList>\n"
		              "    </Representation>\n"
		              "  </AdaptationSet></Period></MPD>\n");

		QTemporaryDir odir;
		check(odir.isValid(), "a scratch directory to assemble into");
		const QString out = QDir(odir.path()).filePath("dash.mp4");

		hls_assembler as;
		QStringList failures;
		bool done = false;
		QObject::connect(&as, &hls_assembler::failed,
		                  [&failures](const QString &m) { failures << m; });
		QObject::connect(&as, &hls_assembler::completed,
		                  [&done] { done = true; });
		as.start(QUrl(base + "/one.mpd"), stream_context{}, out);
		// **`spin` rather than `processEvents`**: the latter returns as soon as
		// the queue is empty, so a loop of 400 of them finished in milliseconds
		// and every check below it read a state that had not happened yet. Five
		// of them failed that way before this line was right, which is a
		// fixture fault failing loudly rather than a check passing vacuously.
		for (int i = 0; i < 120 && !done && failures.isEmpty(); ++i)
			spin(50);

		check(done && failures.isEmpty(),
		       QString("an MPD with one video stream assembles (%1)")
		           .arg(failures.isEmpty() ? QString("completed") : failures.first()));
		const QByteArray got = [&out] {
			QFile f(out); f.open(QIODevice::ReadOnly); return f.readAll();
		}();
		check(got == QByteArray("INITONETWO"),
		       QString("with the init segment first and the media in order "
		                "(%1)").arg(QString::fromLatin1(got)));

		// **Refused rather than assembled silently.** Video without its audio
		// plays perfectly and says nothing, which is the one outcome worse
		// than refusing.
		cdn.files["/split.mpd"] =
		  QByteArray("<?xml version=\"1.0\"?>\n"
		              "<MPD mediaPresentationDuration=\"PT4S\"><Period>\n"
		              "  <AdaptationSet mimeType=\"video/mp4\">\n"
		              "    <Representation id=\"v\" bandwidth=\"1\">\n"
		              // **Two video segments against one audio segment, on
		              // purpose.** With one each, an index that restarted per
		              // list would go 1 then 1 -- never decreasing -- so the
		              // monotonic check could not fail. Two then one makes it
		              // drop from 2 to 1 if the offset is ever lost.
		              "      <SegmentList><SegmentURL media=\"/s1.m4s\"/>"
		              "<SegmentURL media=\"/s2.m4s\"/></SegmentList>\n"
		              "    </Representation></AdaptationSet>\n"
		              "  <AdaptationSet mimeType=\"audio/mp4\">\n"
		              "    <Representation id=\"a\" bandwidth=\"1\">\n"
		              "      <SegmentList><SegmentURL media=\"/s3.m4s\"/>"
		              "</SegmentList>\n"
		              "    </Representation></AdaptationSet>\n"
		              "</Period></MPD>\n");
		hls_assembler as2;
		QStringList f2;
		bool done2 = false;
		QObject::connect(&as2, &hls_assembler::failed,
		                  [&f2](const QString &m) { f2 << m; });
		QObject::connect(&as2, &hls_assembler::completed,
		                  [&done2] { done2 = true; });
		as2.start(QUrl(base + "/split.mpd"), stream_context{},
		           QDir(odir.path()).filePath("split.mp4"));
		for (int i = 0; i < 120 && !done2 && f2.isEmpty(); ++i)
			spin(50);
		check(!done2 && f2.size() == 1,
		       QString("separate audio is refused rather than assembled (%1)")
		           .arg(done2 ? QString("it completed") : QString("refused")));
		check(f2.size() == 1 && f2.first().contains("audio"),
		       QString("naming the audio as what is missing (%1)")
		           .arg(f2.isEmpty() ? QString("nothing said") : f2.first().left(48)));

		// Neither grammar: refused rather than parsed as the wrong one.
		cdn.files["/plain.txt"] = QByteArray("this is not a manifest");
		hls_assembler as3;
		QStringList f3;
		QObject::connect(&as3, &hls_assembler::failed,
		                  [&f3](const QString &m) { f3 << m; });
		as3.start(QUrl(base + "/plain.txt"), stream_context{},
		           QDir(odir.path()).filePath("plain.bin"));
		for (int i = 0; i < 120 && f3.isEmpty(); ++i)
			spin(50);
		check(f3.size() == 1 && f3.first().contains("neither"),
		       QString("a body in neither grammar is refused (%1)")
		           .arg(f3.isEmpty() ? QString("nothing said") : f3.first().left(48)));

		// An MPD the parser refuses is refused here too, with its reason.
		cdn.files["/bad.mpd"] =
		  QByteArray("<?xml version=\"1.0\"?>\n"
		              "<MPD><Period><AdaptationSet mimeType=\"video/mp4\">\n"
		              "  <SegmentTemplate duration=\"2\" timescale=\"1\""
		              " media=\"/s$Number$.m4s\"/>\n"
		              "  <Representation id=\"v\" bandwidth=\"1\"/>\n"
		              "</AdaptationSet></Period></MPD>\n");
		hls_assembler as4;
		QStringList f4;
		QObject::connect(&as4, &hls_assembler::failed,
		                  [&f4](const QString &m) { f4 << m; });
		as4.start(QUrl(base + "/bad.mpd"), stream_context{},
		           QDir(odir.path()).filePath("bad.bin"));
		for (int i = 0; i < 120 && f4.isEmpty(); ++i)
			spin(50);
		check(f4.size() == 1 && f4.first().contains("MPD not understood"),
		       QString("and an MPD the parser refuses carries its reason (%1)")
		           .arg(f4.isEmpty() ? QString("nothing said") : f4.first().left(48)));

		// **Given somewhere to put it, the audio is assembled too.** Same
		// engine, a second pass, a second file -- which is what makes a mux
		// possible, and what Save asks for where Watch cannot.
		hls_assembler as5;
		QStringList f5;
		bool done5 = false;
		QList<QPair<int, int>> steps;   // (done, total) as reported
		QObject::connect(&as5, &hls_assembler::failed,
		                  [&f5](const QString &m) { f5 << m; });
		QObject::connect(&as5, &hls_assembler::completed,
		                  [&done5] { done5 = true; });
		QObject::connect(&as5, &hls_assembler::progress,
		                  [&steps](qint64, int d, int t) { steps << qMakePair(d, t); });
		const QString v_out = QDir(odir.path()).filePath("split-v.mp4");
		const QString a_out = v_out + ".audio";
		as5.start(QUrl(base + "/split.mpd"), stream_context{}, v_out, a_out);
		for (int i = 0; i < 120 && !done5 && f5.isEmpty(); ++i)
			spin(50);

		check(done5 && f5.isEmpty(),
		       QString("an MPD with separate audio assembles when asked (%1)")
		           .arg(f5.isEmpty() ? QString("completed") : f5.first()));
		check(as5.audio_path() == a_out,
		       QString("and says where the audio went (%1)")
		           .arg(as5.audio_path().isEmpty() ? QString("nowhere")
		                                            : QString("named")));
		const auto slurp = [](const QString &path) {
			QFile f(path); f.open(QIODevice::ReadOnly); return f.readAll();
		};
		check(slurp(v_out) == QByteArray("ONETWO"),
		       QString("the video file holds both video segments (%1)")
		           .arg(QString::fromLatin1(slurp(v_out))));
		check(slurp(a_out) == QByteArray("THREE"),
		       QString("and the audio file only the audio one, not all three "
		                "in one (%1)").arg(QString::fromLatin1(slurp(a_out))));

		// **Progress over the whole job, not the current list.** Each pass
		// replaces the segment list, so a bar fed the list's own index would
		// reach the end of the video, drop to zero and climb again -- which
		// reads as a restarted download. Monotonic and one total throughout.
		bool monotonic = true, one_total = true;
		for (int i = 1; i < steps.size(); ++i) {
			if (steps[i].first < steps[i - 1].first)
				monotonic = false;
			if (steps[i].second != steps[0].second)
				one_total = false;
		}
		check(steps.size() >= 2 && monotonic,
		       QString("progress never walks backwards across the two passes "
		                "(%1 reports)").arg(steps.size()));
		check(one_total && !steps.isEmpty() && steps[0].second == 3,
		       QString("and the total is the whole job throughout (%1)")
		           .arg(steps.isEmpty() ? QString("none")
		                                 : QString::number(steps[0].second)));
	}

	// **Every fetch the assembler makes asked about the page, not about itself.**
	// A manifest, its segments and a separate audio track can sit on different
	// hosts, and `stream_context::cookies` was filled once from the page's own
	// address -- so a page's session cookie went out with every segment request
	// wherever it went. It asks the resolver about the url being fetched now.
	section("a segment fetch carries only cookies that belong to its host");
	{
		cdn.cookie_seen.clear();
		QByteArray man = "#EXTM3U\n#EXT-X-TARGETDURATION:4\n";
		for (int i = 0; i < 2; ++i) {
			cdn.files["/C" + QString::number(i) + ".ts"] =
			  QByteArray(k_seg_size, char('a' + i));
			man += "#EXTINF:4.0,\n/C" + QByteArray::number(i) + ".ts\n";
		}
		man += "#EXT-X-ENDLIST\n";
		cdn.files["/c.m3u8"] = man;

		QTemporaryDir work;
		hls_assembler as;
		bool done = false;
		QObject::connect(&as, &hls_assembler::completed, [&] { done = true; });

		// A resolver that behaves like a cookie jar: the page's cookies for the
		// page's host, nothing for anyone else. The fixture is on 127.0.0.1.
		QList<QUrl> asked;
		stream_context ctx;
		ctx.referer = "https://site.example/watch/1";
		ctx.cookies_for = [&asked](const QUrl &to) {
			asked << to;
			return to.host() == "site.example" ? QString("sid=abc123")
			                                    : QString();
		};
		as.start(QUrl(base + "/c.m3u8"), ctx, work.filePath("c.ts"));
		QElapsedTimer t;
		t.start();
		while (t.elapsed() < 8000 && !done)
			spin(50);
		check(done, "the assembly finished");

		// Asked about each url it fetched, rather than once about the page.
		check(asked.size() >= 3,
		      QString("the resolver was asked per fetch (%1 time(s))")
		          .arg(asked.size()));
		bool only_fetched = !asked.isEmpty();
		for (const QUrl &u : asked)
			if (u.host() != "127.0.0.1")
				only_fetched = false;
		check(only_fetched,
		      "and always about the host being fetched, never about the page");

		// **The check the old shape could not pass.** Every path the fixture
		// served saw no Cookie at all, where a page-filled field sent
		// `sid=abc123` to all three.
		QStringList leaked;
		for (auto it = cdn.cookie_seen.cbegin(); it != cdn.cookie_seen.cend();
		     ++it)
			if (!it.value().isEmpty())
				leaked << it.key() + "=" + QString::fromUtf8(it.value());
		check(leaked.isEmpty(),
		      QString("no fetch carried the page's cookies (%1)")
		          .arg(leaked.isEmpty() ? QStringLiteral("none did")
		                                 : leaked.join(", ")));

		// And a named header still goes out, which is what keeps the check
		// above from passing for an assembler that sends no cookies ever.
		cdn.cookie_seen.clear();
		bool done2 = false;
		hls_assembler named;
		QObject::connect(&named, &hls_assembler::completed,
		                  [&] { done2 = true; });
		stream_context with;
		with.cookies = "named=by-extractor";
		named.start(QUrl(base + "/c.m3u8"), with, work.filePath("c2.ts"));
		t.restart();
		while (t.elapsed() < 8000 && !done2)
			spin(50);
		check(done2 &&
		        cdn.cookie_seen.value("/c.m3u8") == "named=by-extractor",
		      QString("an extractor's named Cookie still goes out (%1)")
		          .arg(QString::fromUtf8(cdn.cookie_seen.value("/c.m3u8"))));
	}

	// **What Qt carries across a hop that the assembler did not ask about.**
	// `hls_assembler` sets `Cookie` for the url it is fetching and then lets
	// Qt follow a redirect, and Qt builds the follow-up from the original
	// request's raw headers. If it carries the Cookie over, a hop onto another
	// host sends a cookie that host never set -- the leak the per-url resolver
	// closed, by a route the resolver is never consulted on.
	//
	// Measured rather than argued, and on loopback both ends are 127.0.0.1, so
	// what this can show is the *carry-over* and not a cross-host send. That is
	// the mechanism; the host argument follows from it.
	section("what a redirect carries that nobody was asked about");
	{
		cdn.cookie_seen.clear();
		cdn.asked.clear();
		QByteArray man = "#EXTM3U\n#EXT-X-TARGETDURATION:4\n"
		                  "#EXTINF:4.0,\n/D0.ts\n#EXT-X-ENDLIST\n";
		cdn.files["/d.m3u8"]  = man;
		cdn.files["/D0.ts"]   = QByteArray(k_seg_size, 'd');
		cdn.redirect_from = "/hop";
		cdn.redirect_to   = "/d.m3u8";

		QTemporaryDir work;
		hls_assembler as;
		bool done = false;
		QObject::connect(&as, &hls_assembler::completed, [&] { done = true; });

		QStringList asked_about;
		stream_context ctx;
		ctx.referer = "https://site.example/watch/1";
		ctx.cookies_for = [&asked_about](const QUrl &to) {
			asked_about << to.path();
			// Answer only for the url the hop starts from, so anything the
			// second request carries was carried rather than asked for.
			return to.path().startsWith("/hop") ? QString("hop=1") : QString();
		};
		as.start(QUrl(base + "/hop/signed"), ctx, work.filePath("d.ts"));
		QElapsedTimer t;
		t.start();
		while (t.elapsed() < 8000 && !done)
			spin(50);

		std::printf("  ..    asked about %s; /d.m3u8 saw cookie '%s'\n",
		             qPrintable(asked_about.join(", ")),
		             qPrintable(QString::fromUtf8(
		               cdn.cookie_seen.value("/d.m3u8"))));

		check(done, "the assembly finished through the redirect");
		check(asked_about.contains("/hop/signed"),
		      "the resolver was asked about the url the hop starts from");
		check(!asked_about.contains("/d.m3u8"),
		      "and never about the url Qt followed to, which is the point");
		// **Qt carries it, measured, and within one origin that is correct.**
		// The cookie belongs to that host whichever path is asked for, so this
		// records the behaviour rather than objecting to it. What must not
		// happen is the same carry across origins, which the next block asks.
		check(cdn.cookie_seen.value("/d.m3u8") == QByteArray("hop=1"),
		      QString("a same-origin hop carries it, which is where it belongs "
		               "(%1)")
		          .arg(QString::fromUtf8(cdn.cookie_seen.value("/d.m3u8"))));
	}

	// **And a hop to another origin is refused rather than followed**, because
	// Qt would carry that same Cookie to a host that never set it. `localhost`
	// and `127.0.0.1` are different origins to Qt while being the same machine,
	// which is what makes this measurable on loopback at all.
	// **A server that ignores `Range` used to produce a file that plays and is
	// not the programme.** `#EXT-X-BYTERANGE` puts several segments inside one
	// file; each fetch asks for its slice; and this fixture ignores `Range`
	// entirely -- it serves `files[path]` whole -- which is exactly the CDN
	// this is about. Three slices of a 1 MB file wrote 3 MB and reported
	// success.
	section("a byte range the server ignored is refused, not appended");
	{
		cdn.redirect_from.clear();
		const int slice = k_seg_size;
		const QByteArray whole = QByteArray(slice, 'r') + QByteArray(slice, 's')
		                          + QByteArray(slice, 't');
		cdn.files["/one.ts"] = whole;
		QByteArray man = "#EXTM3U\n#EXT-X-TARGETDURATION:4\n";
		for (int i = 0; i < 3; ++i) {
			man += "#EXT-X-BYTERANGE:" + QByteArray::number(slice) + "@" +
			        QByteArray::number(qint64(i) * slice) + "\n"
			        "#EXTINF:4.0,\n/one.ts\n";
		}
		man += "#EXT-X-ENDLIST\n";
		cdn.files["/ranged.m3u8"] = man;

		QTemporaryDir work;
		const QString out = work.filePath("ranged.ts");
		hls_assembler as;
		bool done = false;
		QString why;
		QObject::connect(&as, &hls_assembler::completed, [&] { done = true; });
		QObject::connect(&as, &hls_assembler::failed,
		                  [&why](const QString &e) { why = e; });

		stream_context ctx;
		as.start(QUrl(base + "/ranged.m3u8"), ctx, out);
		QElapsedTimer t;
		t.start();
		while (t.elapsed() < 8000 && !done && why.isEmpty())
			spin(50);

		check(!done, "the assembly does not report success");
		check(why.contains("byte range"),
		      QString("and says the range was ignored (%1)")
		          .arg(why.isEmpty() ? QStringLiteral("(said nothing)") : why));
		// **The consequence, not just the message.** Before this the file was
		// three whole copies; the point is that it is not written as though it
		// were the programme.
		check(QFileInfo(out).size() < whole.size(),
		      QString("and the output is not three copies of the file (%1 of "
		               "%2 byte(s))").arg(QFileInfo(out).size())
		          .arg(whole.size()));
	}

	section("a redirect to another origin is not followed");
	{
		cdn.cookie_seen.clear();
		cdn.files["/e.m3u8"] = QByteArray("#EXTM3U\n#EXT-X-TARGETDURATION:4\n"
		                                   "#EXTINF:4.0,\n/D0.ts\n"
		                                   "#EXT-X-ENDLIST\n");
		cdn.redirect_from = "/cross";
		cdn.redirect_to   = QByteArray("http://localhost:") +
		                     QByteArray::number(cdn.port) + "/e.m3u8";

		QTemporaryDir work;
		hls_assembler as;
		bool done = false;
		QString why;
		QObject::connect(&as, &hls_assembler::completed, [&] { done = true; });
		QObject::connect(&as, &hls_assembler::failed,
		                  [&why](const QString &e) { why = e; });

		stream_context ctx;
		ctx.cookies_for = [](const QUrl &to) {
			return to.path().startsWith("/cross") ? QString("hop=1")
			                                       : QString();
		};
		as.start(QUrl(base + "/cross/signed"), ctx, work.filePath("e.ts"));
		QElapsedTimer t;
		t.start();
		while (t.elapsed() < 8000 && !done && why.isEmpty())
			spin(50);

		check(!done && !why.isEmpty(),
		      QString("the assembly stops and says why (%1)")
		          .arg(why.isEmpty() ? QStringLiteral("(said nothing)") : why));
		check(!cdn.cookie_seen.contains("/e.m3u8"),
		      QString("and the other origin was never asked at all (%1)")
		          .arg(cdn.cookie_seen.contains("/e.m3u8")
		                 ? QString::fromUtf8(cdn.cookie_seen.value("/e.m3u8"))
		                 : QStringLiteral("not asked")));
	}

	// **Falling behind the live window used to duplicate what was already
	// taken.** The mark for "new" was advanced by the number of segments
	// taken rather than derived from the list read, and the two agree only
	// while nothing is missed. A playlist that drops segments we never saw --
	// a slow CDN, a slow disk, a pause -- leaves the mark below the sequence
	// numbers still in the window, so the next poll takes them again.
	// **The consequence of noticing `#EXT-X-MEDIA`: the save says it is
	// silent.** An HLS master may keep its audio in a separate rendition, which
	// this engine does not fetch -- DASH's equivalent it does -- so the file is
	// video only, and that was reported as a finished save with nothing said.
	section("a stream whose audio is elsewhere says the file has no sound");
	{
		cdn.redirect_from.clear();
		cdn.then.clear();
		cdn.files["/q0.ts"] = QByteArray(k_seg_size, 'q');
		cdn.files["/med.m3u8"] =
		  QByteArray("#EXTM3U\n#EXT-X-TARGETDURATION:4\n"
		              "#EXTINF:4.0,\n/q0.ts\n#EXT-X-ENDLIST\n");
		cdn.files["/mast.m3u8"] =
		  QByteArray("#EXTM3U\n"
		              "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"aud\","
		              "NAME=\"English\",DEFAULT=YES,URI=\"/a.m3u8\"\n"
		              "#EXT-X-STREAM-INF:BANDWIDTH=900000,AUDIO=\"aud\"\n"
		              "/med.m3u8\n");
		// A plain master, as the control: same shape, no rendition.
		cdn.files["/plain.m3u8"] =
		  QByteArray("#EXTM3U\n"
		              "#EXT-X-STREAM-INF:BANDWIDTH=900000\n/med.m3u8\n");

		auto save_master = [&](const QString &path) {
			media_item it;
			it.kind  = media_kind::hls;
			it.label = "master";
			it.url   = QUrl(base + path);
			auto *sa = new stream_assembly(&players, &downloads, &proxy, nullptr);
			QStringList lines;
			QObject::connect(sa, &stream_assembly::status,
			                  [&lines](const QString &t) { lines << t; });
			sa->save(it, stream_context{});
			QElapsedTimer el;
			el.start();
			while (sa->running() && el.elapsed() < 15000)
				spin(50);
			spin(600);
			delete sa;
			return lines;
		};

		const QStringList quiet_said = save_master("/mast.m3u8");
		const QStringList plain_said = save_master("/plain.m3u8");

		check(quiet_said.filter("no sound").size() > 0,
		      QString("the save says the file has no sound (%1)")
		          .arg(quiet_said.join(" | ").left(200)));
		// **The pair**: a caveat on every save says nothing about any of them.
		check(plain_said.filter("no sound").size() == 0,
		      QString("and a master without a rendition does not (%1)")
		          .arg(plain_said.join(" | ").left(200)));
		check(plain_said.filter("Saved").size() > 0,
		      "while still reporting the file it wrote");
	}

	section("a DASH save with separate audio combines rather than rewraps");
	{
		// **The assembler's two files are proven; the decision that uses them
		// was not.** `hls_assembler::audio_path()` is non-empty exactly when a
		// manifest carried its audio separately -- asserted above, bytes and
		// all -- and `stream_assembly` then has to call `start_mux` rather
		// than `start`. Nothing asserted which one it called, so swapping the
		// branches, or losing the else, would leave a DASH save with separate
		// audio producing a rewrapped **silent** video: the exact failure
		// `dash::best_audio` exists to make visible, arriving after the part
		// that was tested.
		//
		// The status line is what discriminates, and it is independent of
		// ffmpeg: it is emitted before the remux is constructed, so this says
		// which route was taken on a machine with no ffmpeg at all.
		//
		// project.md said this was "a deliberate interface change and is not
		// made here", `media_remux::arguments` taking one input too few. It
		// takes two now and `start_mux` exists -- the claim had outlived its
		// subject, and the entry is corrected with this.
		cdn.redirect_from.clear();
		cdn.then.clear();
		cdn.files["/mv1.m4s"] = QByteArray("VEE1");
		cdn.files["/mv2.m4s"] = QByteArray("VEE2");
		cdn.files["/ma1.m4s"] = QByteArray("AITCH");
		cdn.files["/twostream.mpd"] =
		  QByteArray("<?xml version=\"1.0\"?>\n"
		              "<MPD mediaPresentationDuration=\"PT4S\"><Period>\n"
		              "  <AdaptationSet mimeType=\"video/mp4\">\n"
		              "    <Representation id=\"v\" bandwidth=\"1\">\n"
		              "      <SegmentList><SegmentURL media=\"/mv1.m4s\"/>"
		              "<SegmentURL media=\"/mv2.m4s\"/></SegmentList>\n"
		              "    </Representation></AdaptationSet>\n"
		              "  <AdaptationSet mimeType=\"audio/mp4\">\n"
		              "    <Representation id=\"a\" bandwidth=\"1\">\n"
		              "      <SegmentList><SegmentURL media=\"/ma1.m4s\"/>"
		              "</SegmentList>\n"
		              "    </Representation></AdaptationSet>\n"
		              "</Period></MPD>\n");
		// The control: the same shape with one stream, which must take the
		// other branch. A line printed on every save discriminates nothing.
		cdn.files["/onestream.mpd"] =
		  QByteArray("<?xml version=\"1.0\"?>\n"
		              "<MPD mediaPresentationDuration=\"PT4S\"><Period>\n"
		              "  <AdaptationSet mimeType=\"video/mp4\">\n"
		              "    <Representation id=\"v\" bandwidth=\"1\">\n"
		              "      <SegmentList><SegmentURL media=\"/mv1.m4s\"/>"
		              "<SegmentURL media=\"/mv2.m4s\"/></SegmentList>\n"
		              "    </Representation></AdaptationSet>\n"
		              "</Period></MPD>\n");

		auto save_mpd = [&](const QString &path) {
			media_item it;
			it.kind  = media_kind::dash;
			it.label = "mpd";
			it.url   = QUrl(base + path);
			auto *sa = new stream_assembly(&players, &downloads, &proxy, nullptr);
			QStringList lines;
			QObject::connect(sa, &stream_assembly::status,
			                  [&lines](const QString &t) { lines << t; });
			sa->save(it, stream_context{});
			QElapsedTimer el;
			el.start();
			while (sa->running() && el.elapsed() < 15000)
				spin(50);
			// Wait for the REMUX to answer, not just for the assembly to
			// stop: its message is the only thing that says which of the two
			// calls was made, and "spin a bit" would be a race deciding how
			// much of this section means anything. Every outcome names ffmpeg
			// -- ran and failed, or not installed -- so that is the signal,
			// and the fixture's four-byte segments guarantee it is not the
			// success case, which names neither route.
			for (int i = 0; i < 60 && lines.filter("ffmpeg").isEmpty(); ++i)
				spin(50);
			delete sa;
			return lines;
		};

		const QStringList two_said = save_mpd("/twostream.mpd");
		const QStringList one_said = save_mpd("/onestream.mpd");
		// **The deciding line, not the whole transcript.** Joined and cut to
		// 200 characters, the progress lines filled the quota and the cut
		// landed one character before the words these checks turn on -- so
		// every message below read as though nothing had been found while the
		// assertions were passing on text the reader could not see. A report
		// that cannot show what decided it is the half of a check nobody can
		// audit.
		const auto deciding = [](const QStringList &said) {
			// The FIRST saved line: that is the one carrying the branch,
			// and the second is ffmpeg's answer, which on fixture bytes that
			// are not media is a paragraph of its complaint.
			const QStringList hit = said.filter("Saved");
			return hit.isEmpty() ? QStringLiteral("(nothing saved)")
			                      : hit.first().simplified();
		};

		// **What `media_remux` says, which is the only evidence of which call
		// was made.** The first version of this section asserted
		// `stream_assembly`'s own status -- "combining video and audio..."
		// against "rewrapping..." -- and that status is a SECOND read of
		// `audio.isEmpty()`, decided a line above the call. Sabotaged by
		// replacing the whole branch with `remux->start(out)`, the suite
		// stayed **green**: the message still announced a mux that no longer
		// happened. Each route's own wording is what separates them, in every
		// outcome but success, and success cannot occur on segments that are
		// four bytes of ASCII.
		const auto muxed = [](const QStringList &said) {
			return said.filter("could not combine").size()
			     + said.filter("could not be combined").size();
		};
		const auto rewrapped = [](const QStringList &said) {
			return said.filter("could not rewrap").size()
			     + said.filter("so the stream was kept as-is").size();
		};
		const auto answer = [](const QStringList &said) {
			// The reason, not the path in front of it: a scratch path is
			// seventy characters of nothing and the verb is what decides
			// this, so cutting from the left hid exactly the word the check
			// turns on -- twice in writing this section.
			const QStringList hit = said.filter("ffmpeg");
			if (hit.isEmpty())
				return QStringLiteral("(ffmpeg never answered)");
			const QString line = hit.last().simplified();
			const int dash = line.indexOf(QString::fromUtf8(" \xe2\x80\x94 "));
			return (dash < 0 ? line : line.mid(dash + 3)).left(80);
		};

		check(muxed(two_said) > 0,
		       QString("two streams are handed to the mux (%1)")
		           .arg(answer(two_said)));
		check(rewrapped(two_said) == 0,
		       QString("and not to the rewrap (%1)").arg(answer(two_said)));
		// The pair, the other way round: a route taken for every save would
		// discriminate nothing.
		check(rewrapped(one_said) > 0,
		       QString("one stream goes to the rewrap (%1)")
		           .arg(answer(one_said)));
		check(muxed(one_said) == 0,
		       QString("and not to the mux (%1)").arg(answer(one_said)));

		// The status line is worth pinning too -- it is what the person reads
		// -- but as the message it is, not as evidence of the call.
		check(two_said.filter("combining video and audio").size() > 0,
		       QString("the two-stream save says it is combining (%1)")
		           .arg(deciding(two_said)));
		check(one_said.filter("rewrapping").size() > 0,
		       QString("and the one-stream save says it is rewrapping (%1)")
		           .arg(deciding(one_said)));
		check(two_said.filter("Saved").size() > 0 &&
		          one_said.filter("Saved").size() > 0,
		       "and both report the file they wrote");
	}

	// **The consequence of reading `#EXT-X-MAP`: the init lands first.** Without
	// it the fragments were concatenated with no `moov` box -- unplayable,
	// written out, reported as a finished save. Asserted on the bytes, in
	// order, because "the init was fetched" would pass for an assembly that
	// fetched it last.
	section("an fMP4 playlist writes its initialisation segment first");
	{
		cdn.redirect_from.clear();
		cdn.then.clear();
		cdn.asked.clear();
		cdn.files["/i.mp4"]  = QByteArray("INIT");
		cdn.files["/f0.m4s"] = QByteArray("AAAA");
		cdn.files["/f1.m4s"] = QByteArray("BBBB");
		cdn.files["/fmp4.m3u8"] =
		  QByteArray("#EXTM3U\n#EXT-X-TARGETDURATION:4\n"
		              "#EXT-X-MAP:URI=\"/i.mp4\"\n"
		              "#EXTINF:4.0,\n/f0.m4s\n#EXTINF:4.0,\n/f1.m4s\n"
		              "#EXT-X-ENDLIST\n");

		QTemporaryDir fdir;
		const QString out = fdir.filePath("fmp4.mp4");
		hls_assembler as;
		bool done = false;
		QString why;
		QObject::connect(&as, &hls_assembler::completed, [&] { done = true; });
		QObject::connect(&as, &hls_assembler::failed,
		                  [&why](const QString &e) { why = e; });

		stream_context ctx;
		as.start(QUrl(base + "/fmp4.m3u8"), ctx, out);
		QElapsedTimer t;
		t.start();
		while (t.elapsed() < 8000 && !done && why.isEmpty())
			spin(50);

		check(done, QString("the assembly finishes (%1)")
		                .arg(why.isEmpty() ? QStringLiteral("no error") : why));
		QFile f(out);
		f.open(QIODevice::ReadOnly);
		check(f.readAll() == QByteArray("INITAAAABBBB"),
		      "the initialisation segment is first, then the fragments in order");
		check(cdn.asked.value("/i.mp4", 0) == 1,
		      QString("and it was fetched exactly once (%1)")
		          .arg(cdn.asked.value("/i.mp4", 0)));
	}

	// **A live fMP4 list must not write the initialisation again per poll**,
	// and the live mark must not shift because of it. The prepend happens once,
	// after the mark is taken, and a poll replaces the segment list without
	// re-adding the init -- all three of which are claims that were reasoned
	// about when the prepend was written and are measured here.
	section("a live fMP4 list writes its initialisation once");
	{
		cdn.asked.clear();
		cdn.files["/j.mp4"]  = QByteArray("INIT");
		cdn.files["/g0.m4s"] = QByteArray("AAAA");
		cdn.files["/g1.m4s"] = QByteArray("BBBB");
		cdn.files["/g2.m4s"] = QByteArray("CCCC");
		// First read: sequence 0 and 1, still growing.
		cdn.files["/lfmp4.m3u8"] =
		  QByteArray("#EXTM3U\n#EXT-X-TARGETDURATION:1\n"
		              "#EXT-X-MEDIA-SEQUENCE:0\n"
		              "#EXT-X-MAP:URI=\"/j.mp4\"\n"
		              "#EXTINF:1,\n/g0.m4s\n#EXTINF:1,\n/g1.m4s\n");
		// Later reads: one more segment, and an end so this finishes on the
		// playlist rather than on the stall bound.
		cdn.then["/lfmp4.m3u8"] =
		  QByteArray("#EXTM3U\n#EXT-X-TARGETDURATION:1\n"
		              "#EXT-X-MEDIA-SEQUENCE:0\n"
		              "#EXT-X-MAP:URI=\"/j.mp4\"\n"
		              "#EXTINF:1,\n/g0.m4s\n#EXTINF:1,\n/g1.m4s\n"
		              "#EXTINF:1,\n/g2.m4s\n#EXT-X-ENDLIST\n");

		QTemporaryDir ldir;
		const QString out = ldir.filePath("lfmp4.mp4");
		hls_assembler as;
		bool done = false;
		QObject::connect(&as, &hls_assembler::completed, [&] { done = true; });

		stream_context ctx;
		as.start(QUrl(base + "/lfmp4.m3u8"), ctx, out);
		QElapsedTimer t;
		t.start();
		while (t.elapsed() < 12000 && !done)
			spin(50);
		check(done, QString("the assembly finishes (%1 ms)").arg(t.elapsed()));

		QFile f(out);
		f.open(QIODevice::ReadOnly);
		const QByteArray got = f.readAll();
		// One init, then every segment once: the init not repeated on the poll,
		// and the mark not shifted by it -- a shifted mark would have re-taken
		// `g1` and shown up here as `AAAABBBBBBBBCCCC`.
		check(got == QByteArray("INITAAAABBBBCCCC"),
		      QString("one init, then each fragment once (%1)")
		          .arg(QString::fromUtf8(got)));
		check(cdn.asked.value("/j.mp4", 0) == 1,
		      QString("the init was fetched once across both reads (%1)")
		          .arg(cdn.asked.value("/j.mp4", 0)));
	}

	// **The consequence of the parser's refusal, which is the half that
	// matters.** `hls_playlist` reports an encrypted playlist now; this asks
	// what a *save* does with it, because the old behaviour was to fetch the
	// segments, concatenate the ciphertext, write it out and report a saved
	// file.
	section("saving an encrypted stream refuses instead of writing noise");
	{
		cdn.redirect_from.clear();
		cdn.then.clear();
		cdn.files["/e0.ts"] = QByteArray(k_seg_size, 'x');
		cdn.files["/enc.m3u8"] =
		  QByteArray("#EXTM3U\n#EXT-X-TARGETDURATION:4\n"
		              "#EXT-X-KEY:METHOD=AES-128,URI=\"/k\"\n"
		              "#EXTINF:4.0,\n/e0.ts\n#EXT-X-ENDLIST\n");

		QTemporaryDir edir;
		const QString out = edir.filePath("enc.ts");
		hls_assembler as;
		bool done = false;
		QString why;
		QObject::connect(&as, &hls_assembler::completed, [&] { done = true; });
		QObject::connect(&as, &hls_assembler::failed,
		                  [&why](const QString &e) { why = e; });

		stream_context ctx;
		as.start(QUrl(base + "/enc.m3u8"), ctx, out);
		QElapsedTimer t;
		t.start();
		while (t.elapsed() < 8000 && !done && why.isEmpty())
			spin(50);

		check(!done, "the save does not report success");
		check(why.contains("encrypted"),
		      QString("and says the stream is encrypted (%1)")
		          .arg(why.isEmpty() ? QStringLiteral("(said nothing)") : why));
		// Nothing fetched and nothing written: the refusal is at the manifest,
		// before any segment request goes out.
		check(cdn.asked.value("/e0.ts", 0) == 0,
		      QString("no segment was fetched (%1 request(s))")
		          .arg(cdn.asked.value("/e0.ts", 0)));
		check(QFileInfo(out).size() == 0 || !QFileInfo::exists(out),
		      QString("and no bytes were written (%1)")
		          .arg(QFileInfo(out).size()));
	}

	section("a live playlist that jumped ahead is not re-taken");
	{
		cdn.redirect_from.clear();
		cdn.then.clear();
		cdn.files["/h1.ts"] = QByteArray("1111");
		cdn.files["/h2.ts"] = QByteArray("2222");
		cdn.files["/h5.ts"] = QByteArray("5555");
		cdn.files["/h6.ts"] = QByteArray("6666");
		// First read: sequence 0 and 1, still growing.
		cdn.files["/jump.m3u8"] =
		  QByteArray("#EXTM3U\n#EXT-X-TARGETDURATION:1\n"
		              "#EXT-X-MEDIA-SEQUENCE:0\n"
		              "#EXTINF:1,\n/h1.ts\n#EXTINF:1,\n/h2.ts\n");
		// Every later read: the window has moved to 4 and 5, and 2 and 3 are
		// gone -- which is what being behind looks like. Still live, and the
		// same answer every time.
		cdn.then["/jump.m3u8"] =
		  QByteArray("#EXTM3U\n#EXT-X-TARGETDURATION:1\n"
		              "#EXT-X-MEDIA-SEQUENCE:4\n"
		              "#EXTINF:1,\n/h5.ts\n#EXTINF:1,\n/h6.ts\n");

		QTemporaryDir jdir;
		const QString out = jdir.filePath("jump.ts");
		hls_assembler as;
		bool done = false;
		QObject::connect(&as, &hls_assembler::completed, [&] { done = true; });

		stream_context ctx;
		as.start(QUrl(base + "/jump.m3u8"), ctx, out);
		QElapsedTimer t;
		t.start();
		while (t.elapsed() < 12000 && !done)
			spin(50);

		// **It still finishes with the bug, which is what makes it bad.**
		// Measured on the sabotage: the mark lands on 6 after taking 4 and 5
		// twice, the third poll finds nothing new, the stall bound fires and
		// the capture is reported as finished -- with one block duplicated.
		// An endless loop would at least be noticed.
		check(done, QString("the assembly finishes (%1 ms)").arg(t.elapsed()));

		QFile f(out);
		f.open(QIODevice::ReadOnly);
		const QByteArray got = f.readAll();
		check(got == QByteArray("1111222255556666"),
		      QString("and each segment appears once, in order (%1)")
		          .arg(QString::fromUtf8(got)));
	}

	section("a live playlist says so when it is saved, and a whole one does not");
	{
		// A playlist with no #EXT-X-ENDLIST is still growing, so running out of
		// segments is the end of the window it published rather than the end of
		// the stream. `hls_playlist` has parsed that all along as `is_live` and
		// nothing in src/ read it, so a captured thirty seconds of a broadcast
		// completed in exactly the same words as a whole film.
		//
		// The VOD control is the point of the section rather than decoration: a
		// note appended to every save would pass the first check on its own.
		//
		// **And this now exercises the live stall bound**, which nothing did
		// before. `/rolling.m3u8` never grows, so re-polling finds nothing and
		// the assembly ends on the bound -- reachable here only because
		// `HYDRA_LIVE_STALL_MS` is set at the top of this file. Before
		// re-polling existed, running out of segments simply ended the
		// assembly and there was no bound to reach.
		QByteArray rolling = "#EXTM3U\n#EXT-X-TARGETDURATION:4\n";
		for (int i = 0; i < 2; ++i)
			rolling += "#EXTINF:4.0,\n/seg" + QByteArray::number(i) + ".ts\n";
		cdn.files["/rolling.m3u8"] = rolling;   // and no ENDLIST

		auto save_and_listen = [&](const QString &label, const QString &path) {
			media_item it;
			it.kind  = media_kind::hls;
			it.label = label;
			it.url   = QUrl(base + path);
			auto *sa = new stream_assembly(&players, &downloads, &proxy, nullptr);
			QStringList lines;
			QObject::connect(sa, &stream_assembly::status,
			                  [&lines](const QString &t) { lines << t; });
			sa->save(it, stream_context{});
			QElapsedTimer el;
			el.start();
			while (sa->running() && el.elapsed() < 15000)
				spin(50);
			spin(600);   // the rewrap answers after the assembly has finished
			delete sa;
			return lines;
		};

		const QStringList live_said = save_and_listen("rolling.m3u8",
		                                              "/rolling.m3u8");
		const QStringList vod_said  = save_and_listen("live.m3u8", "/live.m3u8");

		check(!live_said.isEmpty() && !vod_said.isEmpty(),
		       "both saves reported something");
		check(live_said.filter("Live stream").size() > 0,
		       QString("the live one says what it captured (%1)")
		           .arg(live_said.join(" | ")));
		check(vod_said.filter("Live stream").size() == 0,
		       QString("and the complete one does not, so this is not a note on "
		                "every save (%1)").arg(vod_said.join(" | ")));
		check(live_said.filter("Saved").size() > 0,
		       "the live one still reports the file it wrote");

		// **A live MPD is one window, and said so separately.** HLS re-reads a
		// growing list; DASH does not -- `assemble_dash` sets `is_live` and
		// leaves the poll url empty, so the guard never fires -- and both used
		// to report "what the playlist offered while it was being read". For
		// DASH that is what the manifest offered in one read, which is the
		// thirty-seconds-of-a-broadcast outcome this section's own comment
		// warns about, with a sentence implying otherwise.
		cdn.files["/livempd.mpd"] =
		  QByteArray("<?xml version=\"1.0\"?>\n<MPD type=\"dynamic\">\n"
		              "  <Period><AdaptationSet mimeType=\"video/mp4\">\n"
		              "    <Representation id=\"v\" bandwidth=\"900000\">\n"
		              "      <SegmentList>\n"
		              "        <SegmentURL media=\"/seg0.ts\"/>\n"
		              "        <SegmentURL media=\"/seg1.ts\"/>\n"
		              "      </SegmentList>\n"
		              "    </Representation>\n"
		              "  </AdaptationSet></Period>\n</MPD>\n");
		auto save_dash = [&](const QString &path) {
			media_item it;
			it.kind  = media_kind::dash;
			it.label = "live mpd";
			it.url   = QUrl(base + path);
			auto *sa = new stream_assembly(&players, &downloads, &proxy, nullptr);
			QStringList lines;
			QObject::connect(sa, &stream_assembly::status,
			                  [&lines](const QString &t) { lines << t; });
			sa->save(it, stream_context{});
			QElapsedTimer el;
			el.start();
			while (sa->running() && el.elapsed() < 15000)
				spin(50);
			spin(600);
			delete sa;
			return lines;
		};
		const QStringList mpd_said = save_dash("/livempd.mpd");

		check(mpd_said.filter("Live stream").size() > 0,
		      QString("a live MPD is still called live (%1)")
		          .arg(mpd_said.join(" | ")));
		check(mpd_said.filter("one window").size() > 0,
		      QString("and says it is one window, with likely more (%1)")
		          .arg(mpd_said.join(" | ")));
		// **The pair**: the HLS save must NOT say that, or the sentence is
		// just a caveat on every live save and says nothing about either.
		check(live_said.filter("one window").size() == 0,
		      QString("while the re-read HLS one does not (%1)")
		          .arg(live_said.join(" | ")));
		check(live_said.filter("while it was being read").size() > 0,
		      QString("and says what it did instead (%1)")
		          .arg(live_said.join(" | ")));

		// Watching is the other branch of the same ternary and has its own
		// wording, so it gets its own check rather than being assumed from the
		// save above: an untested branch of a two-armed message is exactly
		// where the wrong arm sits unnoticed.
		auto watch_and_listen = [&](const QString &label, const QString &path) {
			media_item it;
			it.kind  = media_kind::hls;
			it.label = label;
			it.url   = QUrl(base + path);
			auto *sa = new stream_assembly(&players, &downloads, &proxy, nullptr);
			QStringList lines;
			QObject::connect(sa, &stream_assembly::status,
			                  [&lines](const QString &t) { lines << t; });
			sa->watch(it, stream_context{});
			QElapsedTimer el;
			el.start();
			while (sa->running() && el.elapsed() < 15000)
				spin(50);
			spin(200);
			delete sa;
			return lines;
		};
		const QStringList live_watch = watch_and_listen("rolling.m3u8",
		                                               "/rolling.m3u8");
		const QStringList vod_watch  = watch_and_listen("live.m3u8", "/live.m3u8");
		check(live_watch.filter("Live stream").size() > 0,
		       QString("watching a live list says so too (%1)")
		           .arg(live_watch.join(" | ")));
		check(vod_watch.filter("Live stream").size() == 0 &&
		          vod_watch.filter("playback continues").size() > 0,
		       QString("and watching a complete one keeps the words it had (%1)")
		           .arg(vod_watch.join(" | ")));
	}

	section("what the proxy does with a Range header it cannot parse");
	{
		// **Every byte a player receives goes through this**, and a range is
		// the mechanism by which seeking works at all. The cases below are the
		// ones a hand-rolled parser gets wrong: `toLongLong()` answers 0 on a
		// value it cannot read and says so only through an `ok` flag nobody
		// passed it, so a malformed or multipart range came out as `0-0` and
		// the proxy served **one byte** with a 206 and a Content-Range saying
		// so. A player seeking into a stream is then told, truthfully, that it
		// received exactly what it was promised.
		QTemporaryDir rdir;
		check(rdir.isValid(), "a scratch directory to publish from");
		const QString rpath = QDir(rdir.path()).filePath("clip.bin");
		QByteArray payload;
		for (int i = 0; i < 1000; ++i)
			payload += char('a' + (i % 26));
		{
			QFile f(rpath);
			f.open(QIODevice::WriteOnly);
			f.write(payload);
		}

		local_proxy rpx;
		check(rpx.start(), "the proxy is listening");
		const QUrl url = rpx.publish_file(rpath, "video/mp2t");
		check(!url.isEmpty(), "and the file is published");

		const QByteArray whole = fetch(url);
		check(status_of(whole) == 200,
		      QString("no Range is 200 (%1)").arg(status_of(whole)));
		check(body_of(whole).size() == 1000,
		      QString("with the whole file (%1 bytes)").arg(body_of(whole).size()));

		const QByteArray first = fetch(url, "bytes=0-99");
		check(status_of(first) == 206,
		      QString("a plain range is 206 (%1)").arg(status_of(first)));
		check(header_value(first, "Content-Range") == "bytes 0-99/1000",
		      QString("with the range it served (%1)")
		          .arg(QString::fromUtf8(header_value(first, "Content-Range"))));
		check(body_of(first).size() == 100,
		      QString("and 100 bytes (%1)").arg(body_of(first).size()));

		const QByteArray openended = fetch(url, "bytes=900-");
		check(status_of(openended) == 206 &&
		          header_value(openended, "Content-Range") == "bytes 900-999/1000",
		      QString("an open-ended range runs to the end (%1)")
		          .arg(QString::fromUtf8(header_value(openended, "Content-Range"))));

		const QByteArray suffix = fetch(url, "bytes=-100");
		check(status_of(suffix) == 206 &&
		          header_value(suffix, "Content-Range") == "bytes 900-999/1000",
		      QString("a suffix range is the last hundred (%1)")
		          .arg(QString::fromUtf8(header_value(suffix, "Content-Range"))));

		const QByteArray past = fetch(url, "bytes=2000-");
		check(status_of(past) == 416,
		      QString("a range past the end is 416 (%1)").arg(status_of(past)));
		check(header_value(past, "Content-Range") == "bytes */1000",
		      QString("naming the size it has (%1)")
		          .arg(QString::fromUtf8(header_value(past, "Content-Range"))));

		// The two the parser was getting wrong. A multipart range is legal to
		// refuse and legal to answer with its first part; it is not legal to
		// answer with one byte and call it the first part. An unreadable value
		// is a syntactically invalid header, which RFC 7233 says to ignore --
		// so the whole file, 200, as if it had not been sent.
		const QByteArray multi = fetch(url, "bytes=0-99,200-299");
		check(status_of(multi) == 206,
		      QString("a multipart range is answered with one part (%1)")
		          .arg(status_of(multi)));
		check(header_value(multi, "Content-Range") == "bytes 0-99/1000",
		      QString("which is its first, not its first byte (%1)")
		          .arg(QString::fromUtf8(header_value(multi, "Content-Range"))));
		check(body_of(multi).size() == 100,
		      QString("and 100 bytes of it (%1)").arg(body_of(multi).size()));

		const QByteArray junk = fetch(url, "bytes=abc-def");
		check(status_of(junk) == 200,
		      QString("a range that cannot be read is ignored, not guessed "
		               "(%1)").arg(status_of(junk)));
		check(body_of(junk).size() == 1000,
		      QString("so the whole file is served (%1 bytes)")
		          .arg(body_of(junk).size()));
		check(header_value(junk, "Content-Range").isEmpty(),
		      "and no Content-Range is claimed for a range nobody asked for");

		// A negative number in a range is not a range: a suffix of the most
		// negative qint64 made the size arithmetic a signed overflow, which
		// on x86 wrapped to the whole file served as 206 bytes 0-999.
		const QByteArray negative = fetch(url, "bytes=--9223372036854775808");
		check(status_of(negative) == 200 && body_of(negative).size() == 1000,
		      QString("a negative range is ignored, not wrapped round (%1, %2 bytes)")
		          .arg(status_of(negative)).arg(body_of(negative).size()));

		const QByteArray half_junk = fetch(url, "bytes=100-nonsense");
		check(status_of(half_junk) == 200 && body_of(half_junk).size() == 1000,
		      QString("and half a range is the same answer (%1, %2 bytes)")
		          .arg(status_of(half_junk)).arg(body_of(half_junk).size()));
		rpx.unpublish_all();
	}

	// Saved before the tracklist files existed: refused, and given them anyway.
	section("saving a mix again leaves its tracklist beside the file already there");
	{
		const QString name = "already.webm";
		download_manager mine;
		mine.set_directory(downloads_dir.path());
		mine.add_source(new fake_plain_source);
		const QString path = QDir(mine.directory()).filePath(name);
		QFile have(path);
		have.open(QIODevice::WriteOnly);
		have.write("bytes");
		have.close();
		media_sheet sheet;
		sheet.title = "Already";
		media_item row;
		row.kind        = media_kind::direct;
		row.label       = name;
		row.url         = QUrl(base + "/already.webm");
		row.file_name   = name;
		row.known_media = true;
		row.sheet       = sheet.to_json();
		row.has_audio   = true;
		row.has_video   = false;
		media_detector here;
		here.add_item("mix.invalid", row);
		media_dialog dlg(&here, &players, &mine, &proxy, &tap, &assembly, nullptr);
		dlg.set_site("mix.invalid", "n1", stream_context{});
		QPushButton *press = nullptr;
		for (QPushButton *b : dlg.findChildren<QPushButton *>())
			if (b->text().contains("Download"))
				press = b;
		check(press, "the row offers Download");
		if (press)
			press->click();
		check(QFile::exists(path + ".tracklist.txt"), "the text is written");
		QFile kept(path);
		kept.open(QIODevice::ReadOnly);
		check(kept.readAll() == "bytes", "and the file is left as it was");
	}

	section("no two rows of one video share a file name");
	{
		const auto row = [](const char *id, const char *name, int height, bool audio) {
			media_item m;
			m.format_id = id;
			m.file_name = name;
			m.height    = height;
			m.has_video = height > 0;
			m.has_audio = audio;
			m.url       = QUrl(QString("https://example.test/") + id);
			return m;
		};
		QList<media_item> rows = { row("313", "v.webm", 2160, false),
		                           row("248", "v.webm", 1080, false),
		                           row("137", "v.mp4", 1080, false),
		                           row("399", "v.mp4", 1080, false),
		                           row("251", "v.webm", 0, true) };
		rows[1].audio = rows[2].audio = rows[3].audio = QUrl("https://example.test/251");
		const int picked = media_detector::best_picture(rows, 1080);
		const QString plain = rows.value(picked).file_name;
		media_detector::name_apart(&rows, 1080);
		QSet<QString> names;
		for (const media_item &r : rows)
			names.insert(r.file_name);
		check(names.size() == rows.size(), QString("no two share a name (%1)")
		        .arg(QStringList(names.values()).join(' ')));
		check(rows.value(picked).file_name == plain, "what Save takes keeps the plain name");
		check(names.contains("v.f251.webm") || rows.last().file_name == "v.webm",
		      "and a sound in a picture's container takes its format");
		QList<media_item> again = { row("248", "v.webm", 1080, false),
		                            row("251", "v.webm", 0, true) };
		media_detector::name_apart(&again, 1080);
		media_detector::name_apart(&again, 1080);
		check(again.first().file_name != again.last().file_name &&
		      !again.last().file_name.contains(".f251.f251"),
		      "and naming twice adds nothing");
	}

	// **The player waits for both.** A stand-in ffmpeg and player, each writing
	// down that it ran, so the order is read off the disk: the file growing here
	// is silent, and a player opened on it at the first segment would be too.
	section("Watch on a stream with its audio apart combines, then plays");
	{
		QTemporaryDir bin;
		const auto script = [&bin](const char *name, const QByteArray &body) {
			QFile f(bin.filePath(name));
			f.open(QIODevice::WriteOnly);
			f.write("#!/bin/sh\n" + body);
			f.setPermissions(f.permissions() | QFile::ExeOwner);
			return f.fileName();
		};
		const QString log = bin.filePath("order");
		script("ffmpeg", "echo ffmpeg >> '" + log.toUtf8() + "'\n"
		                 "for a; do o=$a; done; echo muxed > \"$o\"\n");
		const QString play = script("play", "echo \"player $1\" >> '" + log.toUtf8() + "'\n");
		const QByteArray path = qgetenv("PATH");
		qputenv("PATH", bin.path().toLocal8Bit() + ":" + path);
		player_launcher apart;
		apart.refresh();
		apart.set_selected(player_launcher::custom_id());
		apart.set_custom_command(play + " %U");
		stream_assembly fresh(&apart, &downloads, &proxy, nullptr);
		QStringList said;
		QObject::connect(&fresh, &stream_assembly::status, &fresh,
		                 [&said](const QString &s) { said << s; });
		media_item row;
		row.kind  = media_kind::dash;
		row.label = "split.mpd";
		row.url   = QUrl(base + "/split.mpd");
		fresh.watch(row, stream_context{});
		QElapsedTimer t;
		t.start();
		while (!slurp_text(log).contains("player") && t.elapsed() < 15000)
			QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
		const QStringList order = slurp_text(log).split('\n', Qt::SkipEmptyParts);
		check(order.size() == 2 && order.first() == "ffmpeg",
		      QString("the streams are combined first (%1 | %2)")
		        .arg(order.join(" / "), said.join(" / ")));
		check(order.size() == 2 && order.last().startsWith("player http://127.0.0.1"),
		      "and the player is handed the result, once");
		qputenv("PATH", path);
	}

	// **A saved file says what it is** (the holder, 2026-11-11): its title,
	// who, when, where from and its description as tags, the tracklist as
	// chapters when there is one, and Matroska in quarter-second clusters so
	// MPlayer's chapter jumps land where the mark is. Through the real
	// ffmpeg pass a download takes, on files made here.
	section("a saved file carries its tags, and Matroska its small clusters");
	{
		const QString ff = media_remux::tool();
		QTemporaryDir fx;
		const auto make = [&](const QString &name, const QStringList &codec) {
			QProcess p;
			p.start(ff, QStringList{ "-v", "error", "-y", "-f", "lavfi", "-i",
			                         "sine=frequency=440:duration=60" } + codec
			              + QStringList{ fx.filePath(name) });
			return p.waitForFinished(60000) && p.exitCode() == 0;
		};
		check(!ff.isEmpty() && make("in.webm", { "-c:a", "libopus" }) &&
		          make("in.m4a", { "-c:a", "aac" }),
		      "ffmpeg makes a WebM and an M4A to save");
		const QList<QPair<QString, QString>> tags{
			{ "title", "Classic Disco Funk" }, { "artist", "Groovix" },
			{ "date", "2025-10-02" }, { "comment", "https://v.invalid/watch?v=1" },
			{ "url", "https://v.invalid/watch?v=1" },
			{ "description", "Line one\nLine två" },
		};
		const QString tags_only = media_remux::ffmetadata({}, 60, tags);
		const QString both = media_remux::ffmetadata(
		  { { 0, "A - One" }, { 20.5, "B - Two" } }, 60, tags);
		check(media_remux::ffmetadata({}, 60).isEmpty() &&
		          !tags_only.contains("[CHAPTER]") && both.contains("[CHAPTER]"),
		      "with no tag and no tracklist there is nothing to write; tags alone "
		      "are written without chapters");
		const auto pass = [&](const QString &in, const QString &meta_text,
		                      const QString &out) {
			const QString meta = fx.filePath("meta.txt");
			QFile m(meta);
			m.open(QIODevice::WriteOnly | QIODevice::Truncate);
			m.write(meta_text.toUtf8());
			m.close();
			QFile::copy(fx.filePath(in), fx.filePath("work-" + in));
			media_remux step;
			bool done = false, ok = false;
			QObject::connect(&step, &media_remux::finished,
			                  [&](bool k, const QString &, const QString &) { done = true; ok = k; });
			step.start_chapters(fx.filePath("work-" + in), meta, fx.filePath(out));
			QElapsedTimer t;
			t.start();
			while (!done && t.elapsed() < 30000)
				spin(50);
			return ok;
		};
		const auto probe = [&](const QString &file, const QString &what) {
			QProcess p;
			p.start(ff.section('/', 0, -2) + "/ffprobe",
			        { "-v", "error", "-show_entries", what, "-of", "compact=p=0", file });
			p.waitForFinished(30000);
			return QString::fromUtf8(p.readAll());
		};
		const auto clusters = [](const QString &file) {
			QFile f(file);
			f.open(QIODevice::ReadOnly);
			return int(f.readAll().count(QByteArray::fromHex("1F43B675")));
		};

		check(pass("in.webm", tags_only, "tagged.webm"),
		      "the pass runs with tags alone");
		const QString webm = probe(fx.filePath("tagged.webm"), "format_tags");
		check(webm.contains("title=Classic Disco Funk") && webm.contains("ARTIST=Groovix") &&
		          webm.contains("URL=https://v.invalid/watch?v=1") &&
		          webm.contains("DESCRIPTION=Line one"),
		      QString("Matroska keeps the title, artist, source and description (%1)")
		          .arg(webm.trimmed().left(200)));
		check(clusters(fx.filePath("tagged.webm")) >= 100,
		      QString("in quarter-second clusters: %1 in sixty seconds, against "
		              "%2 as ffmpeg writes it by default")
		          .arg(clusters(fx.filePath("tagged.webm")))
		          .arg(clusters(fx.filePath("in.webm"))));

		check(pass("in.m4a", both, "tagged.m4a"), "the pass runs with tags and chapters");
		const QString m4a = probe(fx.filePath("tagged.m4a"), "format_tags");
		const QString marks = probe(fx.filePath("tagged.m4a"), "chapter=start_time");
		check(m4a.contains("title=Classic Disco Funk") &&
		          m4a.contains("comment=https://v.invalid/watch?v=1") &&
		          marks.contains("20.500000"),
		      QString("MP4 keeps them too, the source as its comment, beside the "
		              "chapters (%1 | %2)").arg(m4a.trimmed().left(160), marks.simplified()));
	}

	// **A mix saved before files carried what they are** gets it when saved
	// again: the tags and tracklist go into the file already there, under
	// its own name, and nothing is left beside it.
	section("a mix already saved is given its chapters and tags in place");
	{
		const QString ff = media_remux::tool();
		QTemporaryDir dir;
		download_manager here;
		here.set_directory(dir.path());
		const QString old = dir.filePath("Groovix - Set.webm");
		QProcess p;
		p.start(ff, { "-v", "error", "-y", "-f", "lavfi", "-i",
		              "sine=frequency=440:duration=60", "-c:a", "libopus", old });
		check(p.waitForFinished(60000) && p.exitCode() == 0, "an old save, with nothing in it");
		const QString meta = media_remux::ffmetadata(
		  { { 0, "A - One" }, { 20.5, "B - Two" }, { 41.25, "C - Three" } }, 60,
		  { { "title", "Set" }, { "artist", "Groovix" }, { "url", "https://v.invalid/s" } });
		bool done = false, ok = false;
		QString said;
		here.describe_existing(old, meta, [&](bool k, const QString &s) {
			done = true; ok = k; said = s; });
		QElapsedTimer t;
		t.start();
		while (!done && t.elapsed() < 30000)
			spin(50);
		QProcess probe;
		probe.start(ff.section('/', 0, -2) + "/ffprobe",
		            { "-v", "error", "-show_entries", "format_tags:chapter=start_time",
		              "-of", "compact=p=0", old });
		probe.waitForFinished(30000);
		const QString seen = QString::fromUtf8(probe.readAll());
		check(ok && seen.contains("ARTIST=Groovix") && seen.contains("URL=https://v.invalid/s") &&
		          seen.contains("start_time=20.500000") && seen.contains("start_time=41.250000"),
		      QString("under its own name, with its tags and three chapters (%1; %2)")
		          .arg(said, seen.simplified().left(200)));
		check(QDir(dir.path()).entryList(QDir::Files) == QStringList{ "Groovix - Set.webm" },
		      QString("and nothing beside it (%1)")
		          .arg(QDir(dir.path()).entryList(QDir::Files).join(", ")));
	}

	section("a save makes the downloads folder when it is not there yet");
	{
		QTemporaryDir root;
		const QString missing = root.filePath("not/yet/Downloads");
		download_manager fresh_downloads;
		fresh_downloads.set_directory(missing);
		stream_assembly fresh(&players, &fresh_downloads, &proxy, nullptr);
		QStringList w;
		QObject::connect(&fresh, &stream_assembly::status, &fresh,
		                 [&w](const QString &t) { w << t; });
		fresh.save(item, stream_context{});
		QElapsedTimer t;
		t.start();
		while (w.filter(QRegularExpression("^Saved [^…]*$|failed")).isEmpty() &&
		       t.elapsed() < 30000)
			spin(50);
		const QStringList there = QDir(missing).entryList(QDir::Files);
		check(!there.isEmpty() && w.filter("Cannot write").isEmpty(),
		      QString("the folder is made and the stream saved into it (%1; %2)")
		          .arg(there.join(", "), w.join(" | ")));
	}

	section("a stream stopped before its first byte leaves no file");
	{
		const QString path = QDir(downloads.directory()).filePath("stopped.ts");
		{
			stream_assembly fresh(&players, &downloads, &proxy, nullptr);
			media_item row = item;
			row.file_name = "stopped.ts";
			fresh.save(row, stream_context{});
			check(QFile::exists(path), "the file is there once the save begins");
		}
		check(!QFile::exists(path), "and gone when it is stopped with nothing in it");
	}

	// The file is opened before the manifest is fetched, so one that fails there
	// left a 0-byte `.ts` in the downloads folder (holder, 2026-11-06).
	section("a stream that fails at its manifest leaves no file");
	{
		stream_assembly fresh(&players, &downloads, &proxy, nullptr);
		QSignalSpy told(&fresh, &stream_assembly::status);
		media_item gone;
		gone.kind      = media_kind::hls;
		gone.label     = "gone.m3u8";
		gone.url       = QUrl(base + "/gone.m3u8");
		gone.file_name = "gone.ts";
		fresh.save(gone, stream_context{});
		QElapsedTimer t;
		t.start();
		const auto failed = [&told] {
			for (const QList<QVariant> &said : told)
				if (said.first().toString().startsWith("Assembly failed"))
					return true;
			return false;
		};
		while (!failed() && t.elapsed() < 8000)
			QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
		check(failed(), "the failure is said");
		check(!QFile::exists(QDir(downloads.directory()).filePath("gone.ts")),
		      "and nothing is left behind");
	}

	// **A player that reads manifests fetches the segments itself**, since the
	// proxy passes a playlist on verbatim, and that is outside any route. So
	// while downloads have one the stream is assembled here. Unbound is the
	// control: the same press, on the same row, handed to the player.
	section("with a route set, a stream is not left to the player");
	{
		QTemporaryDir bin;
		QFile fake(bin.filePath("mpv"));
		fake.open(QIODevice::WriteOnly);
		fake.write("#!/bin/sh\nexit 0\n");
		fake.setPermissions(fake.permissions() | QFile::ExeOwner);
		fake.close();
		const QByteArray path = qgetenv("PATH");
		qputenv("PATH", bin.path().toLocal8Bit() + ":" + path);
		player_launcher reader;
		reader.refresh();
		reader.set_selected("mpv");
		check(reader.selected_handles_streams(), "a player that reads manifests is selected");

		const auto watch_as = [&](const QString &route) {
			download_route::shared().set_interface_name(route);
			stream_assembly fresh(&reader, &downloads, &proxy, nullptr);
			media_dialog dlg(&detector, &reader, &downloads, &proxy, &tap, &fresh, nullptr);
			dlg.set_site("example.invalid", "n1", stream_context{});
			QPushButton *press = nullptr;
			for (QPushButton *b : dlg.findChildren<QPushButton *>())
				if (b->text().contains("Watch"))
					press = b;
			if (press)
				press->click();
			const bool assembling = fresh.running();
			download_route::shared().set_interface_name(QString());
			return assembling;
		};
		check(!watch_as(QString()), "unbound, the player is handed it");
		check(watch_as("lo"), "bound, it is assembled here");
		qputenv("PATH", path);
	}

	// **An encrypted stream is saved through ffmpeg** (the holder, 2026-11-09:
	// "decrypt on desktop via ffmpeg"). The fixture is made by ffmpeg itself:
	// six seconds of test picture as AES-128 HLS, its key served by the same
	// CDN at an address the playlist names, so the save has to fetch the key
	// to produce anything that decodes.
	section("an AES-128 stream is fetched and decrypted by ffmpeg");
	{
		const QString ff = media_remux::tool();
		check(!ff.isEmpty(), "ffmpeg is here to make the fixture and decrypt it");
		QTemporaryDir fx;
		const QByteArray key = QByteArray::fromHex("00112233445566778899aabbccddeeff");
		{
			QFile k(fx.filePath("k.key"));
			k.open(QIODevice::WriteOnly);
			k.write(key);
			QFile info(fx.filePath("k.info"));
			info.open(QIODevice::WriteOnly);
			info.write((base + "/k.key\n" + fx.filePath("k.key") + "\n").toUtf8());
		}
		QProcess make;
		make.setProcessChannelMode(QProcess::MergedChannels);
		make.start(ff, { "-v", "error", "-y", "-f", "lavfi", "-i",
		                 "testsrc=duration=6:size=160x120:rate=10",
		                 "-c:v", "mpeg2video", "-f", "hls", "-hls_time", "2",
		                 "-hls_playlist_type", "vod",
		                 "-hls_key_info_file", fx.filePath("k.info"),
		                 "-hls_segment_filename", fx.filePath("e%d.ts"),
		                 fx.filePath("enc.m3u8") });
		const bool made = make.waitForFinished(60000) && make.exitCode() == 0;
		check(made, QString("the fixture is made (%1)")
		                .arg(QString::fromLocal8Bit(make.readAll()).trimmed()));
		QDir dir(fx.path());
		for (const QString &f : dir.entryList({ "*.ts", "*.m3u8", "k.key" })) {
			QFile in(dir.filePath(f));
			in.open(QIODevice::ReadOnly);
			cdn.files["/" + f] = in.readAll();
		}
		// **The control**: the segments really are ciphertext. An MPEG-TS
		// packet opens with 0x47; an encrypted one does not, so a save that
		// copied the bytes would produce no picture.
		const QByteArray first = cdn.files.value("/e0.ts");
		check(made && cdn.files.value("/enc.m3u8").contains("METHOD=AES-128") &&
		          !first.isEmpty() && first.at(0) != 0x47,
		      "the playlist says AES-128 and its first segment is not plain TS");

		media_item it;
		it.kind  = media_kind::hls;
		it.label = "enc.m3u8";
		it.url   = QUrl(base + "/enc.m3u8");
		stream_context ctx;
		ctx.cookies = "sess=1";
		auto save_enc = [&](QStringList *lines) {
			auto *sa = new stream_assembly(&players, &downloads, &proxy, nullptr);
			QObject::connect(sa, &stream_assembly::status,
			                  [lines](const QString &t) { *lines << t; });
			sa->save(it, ctx);
			QElapsedTimer el;
			el.start();
			while (el.elapsed() < 60000 &&
			       lines->filter(QRegularExpression("^Saved [^…]*$|could not|cannot|not fetched")).isEmpty())
				spin(50);
			delete sa;
		};
		const int keys_before = cdn.asked.value("/k.key");
		QStringList lines;
		save_enc(&lines);
		const QStringList saved = lines.filter(QRegularExpression("^Saved .*\\.mp4"));
		const QString file = saved.isEmpty() ? QString()
		                   : saved.last().mid(6).section(".mp4", 0, 0) + ".mp4";
		check(!saved.isEmpty() && QFileInfo(file).size() > 0,
		      QString("it is saved as a file (%1)").arg(lines.join(" | ")));
		check(cdn.asked.value("/k.key") > keys_before && cdn.cookie_seen.value("/k.key") == "sess=1",
		      QString("the key was fetched, with the stream's cookie (%1)")
		          .arg(QString::fromUtf8(cdn.cookie_seen.value("/k.key"))));
		QProcess probe;
		probe.setProcessChannelMode(QProcess::MergedChannels);
		probe.start(ff, { "-v", "error", "-i", file, "-f", "null", "-" });
		const bool decodes = probe.waitForFinished(30000) && probe.exitCode() == 0 &&
		                     probe.readAll().trimmed().isEmpty();
		check(!file.isEmpty() && decodes, "and it decodes without an error");

		// **Never around the VPN**: bound downloads refuse rather than
		// letting ffmpeg, which cannot be routed, fetch it directly.
		download_route::shared().set_interface_name("lo");
		const int keys_bound = cdn.asked.value("/k.key");
		QStringList bound;
		save_enc(&bound);
		download_route::shared().set_interface_name(QString());
		check(!bound.filter("not fetched").isEmpty() && cdn.asked.value("/k.key") == keys_bound,
		      QString("bound to an interface, it is refused and the key not asked for (%1)")
		          .arg(bound.join(" | ")));

		const auto decodes_ok = [&ff](const QString &file) {
			QProcess p;
			p.setProcessChannelMode(QProcess::MergedChannels);
			p.start(ff, { "-v", "error", "-i", file, "-f", "null", "-" });
			return !file.isEmpty() && p.waitForFinished(30000) && p.exitCode() == 0 &&
			       p.readAll().trimmed().isEmpty();
		};
		const auto saved_file = [](const QStringList &l) {
			const QStringList s = l.filter(QRegularExpression("^Saved .*\\.mp4"));
			return s.isEmpty() ? QString()
			                   : s.last().mid(6).section(".mp4", 0, 0) + ".mp4";
		};

		// **Through a master playlist**, the shape a real site serves: the
		// variant it names is the encrypted one, and that is what ffmpeg must
		// be given.
		cdn.files["/master.m3u8"] =
		  "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=200000,RESOLUTION=160x120\nenc.m3u8\n";
		it.url   = QUrl(base + "/master.m3u8");
		it.label = "master.m3u8";
		QStringList via_master;
		save_enc(&via_master);
		check(decodes_ok(saved_file(via_master)),
		      QString("from a master playlist too (%1)").arg(via_master.join(" | ")));

		// **A key that cannot be had**: said as ffmpeg's failure, and nothing
		// left in the downloads folder under a name that reads as a video.
		QByteArray nokey = cdn.files.value("/enc.m3u8");
		nokey.replace("/k.key", "/gone.key");
		cdn.files["/nokey.m3u8"] = nokey;
		it.url   = QUrl(base + "/nokey.m3u8");
		it.label = "nokey.m3u8";
		QStringList failed;
		save_enc(&failed);
		const QStringList left = QDir(downloads.directory())
		                           .entryList({ "nokey*" }, QDir::Files);
		check(!failed.filter("could not decrypt").isEmpty() && left.isEmpty(),
		      QString("an unreachable key is said, and leaves no file (%1; left: %2)")
		          .arg(failed.join(" | "), left.join(", ")));

		// **And it says what it is**: a row's tags go into the rewrap, as a
		// download's file has them.
		it.url      = QUrl(base + "/enc.m3u8");
		it.label    = "tagged-enc.m3u8";
		it.chapters = media_remux::ffmetadata({}, 6, {
			{ "title", "An encrypted clip" }, { "comment", "https://v.invalid/e" },
		});
		QStringList tagged;
		save_enc(&tagged);
		it.chapters.clear();
		QProcess tp;
		tp.start(ff.section('/', 0, -2) + "/ffprobe",
		         { "-v", "error", "-show_entries", "format_tags", "-of", "compact=p=0",
		           saved_file(tagged) });
		tp.waitForFinished(30000);
		const QString tags_seen = QString::fromUtf8(tp.readAll());
		check(tags_seen.contains("title=An encrypted clip") &&
		          tags_seen.contains("comment=https://v.invalid/e") &&
		          decodes_ok(saved_file(tagged)),
		      QString("and the file carries the row's tags (%1)").arg(tags_seen.trimmed().left(160)));

		// **Watch**: the player is handed the decrypted stream. The stand-in
		// player decodes what it is given with the real ffmpeg, so it proves
		// the bytes, not only that it was called.
		QTemporaryDir bin;
		const QString log = bin.filePath("played");
		{
			QFile f(bin.filePath("play"));
			f.open(QIODevice::WriteOnly);
			f.write("#!/bin/sh\necho \"player $1\" >> '" + log.toUtf8() + "'\n'" +
			        ff.toUtf8() + "' -v error -i \"$1\" -f null - 2>/dev/null"
			        " && echo decoded >> '" + log.toUtf8() + "'\n");
			f.setPermissions(f.permissions() | QFile::ExeOwner);
		}
		player_launcher watcher;
		watcher.refresh();
		watcher.set_selected(player_launcher::custom_id());
		watcher.set_custom_command(bin.filePath("play") + " %U");
		{
			stream_assembly sa(&watcher, &downloads, &proxy, nullptr);
			QStringList w;
			QObject::connect(&sa, &stream_assembly::status,
			                  [&w](const QString &t) { w << t; });
			it.url   = QUrl(base + "/enc.m3u8");
			it.label = "enc.m3u8";
			sa.watch(it, ctx);
			QElapsedTimer t;
			t.start();
			while (!slurp_text(log).contains("decoded") && t.elapsed() < 60000)
				spin(50);
			const QStringList seen = slurp_text(log).split('\n', Qt::SkipEmptyParts);
			check(seen.filter("player http://127.0.0.1").size() == 1 &&
			          seen.contains("decoded"),
			      QString("Watch hands the player the decrypted stream, once (%1 | %2)")
			          .arg(seen.join(" / "), w.join(" | ")));
		}
	}

	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
