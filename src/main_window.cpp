#include "main_window.h"
#include "address_suggest.h"
#include "blocked_page.h"
#include <utility>

#include <QAbstractItemView>
#include <QStandardItemModel>
#include <QCompleter>
#include <QListView>
#include <QListWidget>
#include <QSortFilterProxyModel>
#include <QSignalBlocker>
#include <QTextDocument>
#include <QAbstractTextDocumentLayout>
#include <QFrame>
#include <QRandomGenerator>
#include <QUrlQuery>

#include "auth_dialog.h"
#include "permission_dialog.h"
#include "screen_picker.h"
#include "cert_dialog.h"
#include "find_bar.h"
#include "zoom_store.h"
#include <QSaveFile>
#include <QFile>
#include "tab_tree_model.h"
#include "tab_tree_view.h"
#include "tree_sort_proxy.h"
#include "tree_flat_proxy.h"
#include "empty_state.h"
#include "memory_pressure.h"
#include "state_store.h"
#include "tab_history.h"
#include "shutdown_signals.h"
#include "policy_engine.h"
#include "site_policy_dialog.h"
#include "web_view_backend.h"
#include "web_view_factory.h"
#include "address_input.h"
#include "agent_fetch.h"
#include "scheme_rules.h"
#include "scriptlets.h"
#include "user_agent.h"
#include "kiosk_controller.h"
#include "reorganize_dialog.h"
#include "ollama_provider.h"
#include "claude_provider.h"
#include "media_detector.h"
#include "reader_extract.h"
#include "reader_page.h"
#include "media_dialog.h"
#include "sponsor_skip.h"
#include "stream_assembly.h"
#include "player_launcher.h"
#include "remote_images.h"
#include "qtkit/qtkit_desktop_notifier.h"
#include "messenger_cards.h"
#include "messenger_download.h"
#include "messenger_fetch.h"
#include "download_manager.h"
#include "download_route.h"
#include "engine_download_source.h"
#include "http_download_source.h"
#include "torrent_download_source.h"
#include "downloads_dialog.h"
#include "ai_job.h"
#include "ai_jobs_dialog.h"
#include "feed_judge.h"
#include "notification_filter.h"
#include "notification_window.h"
#include "settings_dialog.h"
#include "ytdlp_resolver.h"
#include "ytdlp_updater.h"
#include "mse_tap.h"
#include "message_store.h"
#include "feed_app.h"
#include "feed_window.h"
#include "messenger_app.h"
#include "messenger_window.h"
#include "messenger_watch.h"
#include "site_app.h"
#include "site_pictures.h"
#include "capture_source.h"
#include "extractor_signals.h"
#include "extractor_dialog.h"
#include "extractor_helpers.h"
#include "network_fetcher.h"
#include "ad_probe.h"
#include "readings_dialog.h"
#include "reading_log.h"
#include "model_tally.h"
#include "media_interpretation.h"
#include "media_evidence.h"
#include "media_remux.h"
#include "media_sheet.h"
#include "channel_rules.h"
#include "tab_investigation.h"
#include "investigation.h"
#include "ai_provider.h"
#include "local_proxy.h"
#include "filter_signals.h"
#include "filter_list.h"
#include "cosmetic_filters.h"
#ifdef Q_OS_ANDROID
#include "android_downloads.h"
#endif
#include "annoyed_dialog.h"
#include "filter_dialog.h"
#include "credential_store.h"
#include "keepass_bridge.h"
#ifdef Q_OS_ANDROID
#include "android_intents.h"
#endif
#ifndef HYDRA_WITHOUT_MIRROR
#include "session_import.h"
#endif
#include "autofill_controller.h"
#include "consent_blocker.h"
#include "consent_dialog.h"
#include "antiadblock_watch.h"
#include "autofill_script.h"
#include "element_picker.h"
#include "picker_script.h"
#include "policy.h"
#include "node.h"

#include <QApplication>
#include <QKeyEvent>
#include <QLayout>
#include <QMouseEvent>
#include <QSplitter>
#include <QPropertyAnimation>
#include <QResizeEvent>
#include <QItemSelectionModel>
#include <QTreeView>
#include <QScrollBar>
#include <QSettings>
#include <QStackedWidget>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QIcon>
#include <QToolBar>
#include <QToolButton>
#include <QLineEdit>
#include <QComboBox>
#include <QHeaderView>
#include <QImage>
#include <QPainter>
#include <QPalette>
#include <QPixmap>
#include <QLabel>
#include <QProgressBar>
#include <QMenu>
#include <QMenuBar>
#include <QDialog>
#include <QScreen>
#include <QTreeWidget>
#include <QStatusBar>
#include <QStyle>
#include <QClipboard>
#include <QGuiApplication>
#include <QHostInfo>
#include <QInputMethod>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QInputDialog>
#include <QMessageBox>
#include <QPushButton>
#include <QActionGroup>
#include <QAction>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <QDir>
#include <QFileInfo>
#include <QDateTime>
#include <QLocale>
#include <QStandardPaths>
#include <QDataStream>
#include <QCloseEvent>
#include <QRegularExpression>
#include <QSet>

#include <memory>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>

namespace {

// A toolbar icon from the desktop's own icon theme, falling back to the style.
//
// **The theme first, for the same reason the colour scheme follows the desktop:**
// a browser drawn with Breeze arrows on a Breeze desktop looks like it belongs
// there, and one drawn with its own arrows looks like a port. The freedesktop
// names are standard, so this is a lookup rather than a guess.
//
// `fallback` is a style icon for the cases every Qt style can draw. Where there
// is no such thing -- a key -- pass `SP_CustomBase` and the caller gets a null
// icon and keeps its text. That is deliberate: a toolbar with one hand-drawn
// glyph among borrowed ones looks worse than a toolbar with one word in it, and
// this is the situation the previous comment here was protecting against.
// A theme icon brought to a readable weight on this window's background.
//
// **crystalsvg's key is drawn as a pale outline**, which sits on a light
// toolbar at barely any contrast -- legible once you know it is there, easy to
// miss otherwise, and noticeably fainter than the arrows beside it. The answer
// is not to draw our own: the shape is the desktop's and should stay that way.
// Only its weight is adjusted.
//
// **Measured rather than hardcoded**, so a theme whose key is already dark is
// left alone instead of being crushed to black. The mean is taken over what is
// actually drawn -- weighted by alpha -- because an icon is mostly transparent
// and counting those pixels would report every icon as dark.
//
// Only on a light background. Pale-on-dark is correct, and a scheme-blind
// darkening would take an icon that reads well on dark chrome and make it
// disappear.
QIcon weighted_icon(const QIcon &src, const QPalette &pal) {
	if (src.isNull())
		return src;
	if (pal.color(QPalette::Window).lightness() <= 128)
		return src;
	// Dark enough to read against a light toolbar without becoming a black
	// blot beside icons that are themselves mid-grey.
	constexpr double target = 110.0;

	QList<QSize> sizes = src.availableSizes();
	if (sizes.isEmpty())
		sizes << QSize(16, 16) << QSize(22, 22) << QSize(24, 24) << QSize(32, 32);

	QIcon out;
	bool adjusted = false;
	for (const QSize &size : sizes) {
		QImage img = src.pixmap(size).toImage()
		                 .convertToFormat(QImage::Format_ARGB32);
		if (img.isNull())
			continue;
		double sum = 0.0, weight = 0.0, colour = 0.0;
		for (int y = 0; y < img.height(); ++y) {
			const QRgb *row = reinterpret_cast<const QRgb *>(img.constScanLine(y));
			for (int x = 0; x < img.width(); ++x) {
				const int a = qAlpha(row[x]);
				if (!a)
					continue;
				sum    += double(qGray(row[x])) * a;
				weight += a;
				// How far from grey. `max - min` rather than a saturation in
				// HSL, which reports a near-white pixel as highly saturated
				// and would call every pale glyph coloured.
				const int hi = qMax(qMax(qRed(row[x]), qGreen(row[x])),
				                       qBlue(row[x]));
				const int lo = qMin(qMin(qRed(row[x]), qGreen(row[x])),
				                       qBlue(row[x]));
				colour += double(hi - lo) * a;
			}
		}
		// **A coloured icon is left alone, because its colour is the
		// message.** The shield's warning triangle is yellow and the annoyance
		// faces are yellow; darkening those turns a warning into a murky olive
		// and says something the icon did not mean.
		//
		// It excludes more than expected, and the surprise is worth recording:
		// crystalsvg's back and forward arrows are **blue discs**, measuring
		// 114 on this scale. They look grey on the toolbar because they are
		// usually *disabled* -- with nowhere to go back to -- and Qt draws a
		// disabled icon by desaturating and lightening it. The pale grey is
		// the state, not the artwork, which is why darkening the source would
		// not have touched it. Reload is the same disc and turns vivid blue
		// the moment a page is loaded.
		constexpr double colour_limit = 32.0;
		if (weight <= 0.0 || colour / weight > colour_limit ||
		      sum / weight <= target) {
			out.addPixmap(QPixmap::fromImage(img));
			continue;
		}
		const double factor = target / (sum / weight);
		for (int y = 0; y < img.height(); ++y) {
			QRgb *row = reinterpret_cast<QRgb *>(img.scanLine(y));
			for (int x = 0; x < img.width(); ++x) {
				const int a = qAlpha(row[x]);
				if (!a)
					continue;
				// Multiplied, not replaced: the glyph's own shading is what
				// makes it read as a key rather than a silhouette.
				row[x] = qRgba(int(qRed(row[x]) * factor),
				                  int(qGreen(row[x]) * factor),
				                  int(qBlue(row[x]) * factor), a);
			}
		}
		out.addPixmap(QPixmap::fromImage(img));
		adjusted = true;
	}
	// Nothing needed changing, so hand back the theme's own icon rather than a
	// re-rendered copy of it -- which would lose any size the theme can draw
	// that was not in `availableSizes`.
	return adjusted ? out : src;
}

QIcon themed_icon(const QStringList &names, QStyle *st,
                   QStyle::StandardPixmap fallback);

// **Ours first, and that is the whole point of the argument.**
//
// Every icon on this toolbar used to be asked of the host icon theme, with a
// Qt standard pixmap behind it. That gives a different toolbar on every
// machine -- and on some machines no icon at all. The shield fell back to
// `SP_VistaShield`, a Windows standard pixmap that comes back empty on Linux
// styles; the key fell back to `SP_CustomBase`, which is explicitly a null
// icon. Reported as "we have no shield icons here", which is exactly what
// those two produce on a desktop whose theme happens not to carry
// `security-high` or `dialog-password`.
//
// So the bundled svg decides. The theme names stay behind it rather than being
// deleted: they cost nothing, they still answer for any caller that passes no
// bundled name, and they document what each icon is *for* in a vocabulary
// somebody can look up. But they no longer decide what the toolbar looks like,
// because that is the thing that was different on every host.
QIcon themed_icon(const QString &bundled, const QStringList &names, QStyle *st,
                   QStyle::StandardPixmap fallback) {
	if (!bundled.isEmpty()) {
		const QIcon ours(QStringLiteral(":/ui/%1.svg").arg(bundled));
		// **Asked for a pixmap, not for a list of sizes.**
		//
		// `isNull` alone is not enough -- QIcon accepts a path that resolves to
		// nothing and still reports a non-null icon, which is how a mistyped
		// resource draws an empty toolbar and says nothing. But
		// `availableSizes()` is the wrong second question here: an svg is
		// scalable and has no fixed sizes, so it comes back empty for an icon
		// that is perfectly good. That check rejected all ten of these and
		// printed "missing from the resources" about files that were sitting
		// in the binary, which is a guard telling a lie rather than catching
		// one.
		//
		// Rendering one pixmap answers what the caller actually needs to know:
		// something can be drawn.
		if (!ours.isNull() && !ours.pixmap(24, 24).isNull())
			return weighted_icon(ours, QApplication::palette());
		qWarning("icon: :/ui/%s.svg did not render; is Qt Svg present?",
		          qPrintable(bundled));
	}
	return themed_icon(names, st, fallback);
}

QIcon themed_icon(const QStringList &names, QStyle *st,
                   QStyle::StandardPixmap fallback) {
	// Weighted on the way out, so every icon on this toolbar gets the same
	// treatment rather than one of them being adjusted by hand. The palette is
	// the application's: a toolbar is painted in it, and asking each caller to
	// pass one would be eleven chances to pass the wrong one.
	for (const QString &n : names) {
		const QIcon i = QIcon::fromTheme(n);
		if (!i.isNull() && !i.availableSizes().isEmpty())
			return weighted_icon(i, QApplication::palette());
	}
	// The style's own icon goes through it too. It is usually drawn to suit
	// the palette already, in which case the measurement leaves it alone --
	// but "usually" is not a reason to have two rules on one toolbar.
	return fallback == QStyle::SP_CustomBase
	           ? QIcon()
	           : weighted_icon(st->standardIcon(fallback),
	                            QApplication::palette());
}

}  // namespace


namespace {

// Schemes a browser is expected to render itself. Anything outside this set is
// not a page, which makes it a candidate for handing to something that can
// actually deal with it. Kept as a property of the web rather than of any
// engine, so the same rule holds behind the Android backend (sec 19.2).

}  // namespace

main_window::main_window(web_view_factory *factory, policy_engine *policy,
                          request_filter *filter, QWidget *parent)
  : QWidget(parent), m_factory(factory), m_policy(policy) {
	// The two interceptor consumers (architecture doc sec 10): both observe the
	// same request stream the blocker already rides, rather than adding a
	// second sensor.
	m_media      = new media_detector(m_policy, this);
	m_signals    = new filter_signals(this);
	m_annoyances = new annoyance_log();
	m_readings   = new reading_log();
	m_channel_rules = new channel_rules();
	m_ex_signals = new extractor_signals(this);
	// Constructed before it is registered, which is not a style point: an
	// observer added while still null was harmless for exactly as long as the
	// function it landed in touched no members, and became a segfault in every
	// live driver the moment one did.
	m_antiadblock = new antiadblock_watch(this);
	m_filter = filter;
	if (filter) {
		filter->add_observer(m_media);
		filter->add_observer(m_signals);
		filter->add_observer(m_ex_signals);
		filter->add_observer(m_antiadblock);
	}
	// The sec 11.6 tap: what a page is actually feeding its <video>, for the sites
	// where watching request URLs finds nothing.
	m_mse = new mse_tap(this);
	m_messages  = new message_store(this);
	m_messenger = new messenger_app(m_messages, QUrl(QStringLiteral("https://www.facebook.com/")),
	                                this);
	m_feed      = new feed_app(m_messages, QUrl(QStringLiteral("https://www.facebook.com/")), this);
	connect(m_mse, &mse_tap::site_updated, this, [this](const QString &host) {
		refresh_media_affordance(host);
	});

	m_keepass  = new keepass_bridge(this);
#ifndef HYDRA_WITHOUT_MIRROR
	// Following Firefox, when asked to. The mirror only reports when the *tabs*
	// differ, so this connection does not fire every time Firefox saves a
	// scroll position.
	m_fx_mirror = new session_mirror(this);
	m_cr_mirror = new session_mirror(this);
	// Named so a driver can tell them apart; they are otherwise identical
	// objects and `findChildren` would return them in construction order,
	// which is not a fact worth depending on.
	m_fx_mirror->setObjectName("firefox_mirror");
	m_cr_mirror->setObjectName("chromium_mirror");
	connect(m_cr_mirror, &session_mirror::tabs_changed, this,
	        [this](const QList<session_import::imported_tab> &tabs) {
		show_mirror_tabs("chromium", "Chromium", tabs, /*from_poll=*/true);
	});
	connect(m_cr_mirror, &session_mirror::failed, this,
	        [this](const QString &why) { m_status->showMessage(why, 8000); });
	connect(m_fx_mirror, &session_mirror::tabs_changed, this,
	        [this](const QList<session_import::imported_tab> &tabs) {
		show_mirror_tabs("firefox", "Firefox", tabs, /*from_poll=*/true);
	});
	connect(m_fx_mirror, &session_mirror::failed, this,
	        [this](const QString &why) { m_status->showMessage(why, 8000); });
#endif

	// The autofill controllers are created per view in `open_node` and their
	// window-level signals connected in `wire_autofill`. There is no shared
	// controller: see main_window.h and project.md for why the single one was a
	// cross-tab credential leak.
	m_consent  = new consent_blocker(m_policy, this);
	// Say it once, and say what the lever is. A page that will not run because
	// we block ads is indistinguishable from a broken site unless we tell them,
	// and only we know it was us.
	// A page that refuses to run because we block ads is fixed rather than
	// merely reported, and said out loud. The alternative -- telling the user
	// the shield exists and leaving them to it -- was tried first and is worse:
	// the message is easy to miss and the page stays broken, which reads as a
	// broken browser.
	//
	// Three things keep this from being presumptuous. It never overrides a
	// choice the user made for that site; it writes an ordinary per-site rule
	// the shield shows and can revert; and it happens once per site per session,
	// so a page that keeps asking cannot put the browser in a reload loop.
	connect(m_antiadblock, &antiadblock_watch::detected, this,
	         [this](const QString &host, const QString &what) {
		if (host.isEmpty())
			return;
		// An explicit per-site rule is the user speaking. Someone who blocked
		// ads on this site *knowing* it might break is not to be second-guessed
		// by the thing that noticed it broke.
		if (m_policy->setting_for(host, policy::feature::ads) !=
		        policy::setting::unset) {
			m_status->showMessage(
			    QString("%1 is checking for an ad blocker (%2). Your own setting "
			             "for this site is left as it is.").arg(host, what), 9000);
			return;
		}
		if (m_antiadblock_fixed.contains(host))
			return;
		m_antiadblock_fixed.insert(host);

		m_policy->set_setting(host, policy::feature::ads, policy::setting::allow);
		m_status->showMessage(
		    QString("%1 would not run with ads blocked (%2), so ads are now "
		             "allowed for this site and it is being reloaded — undo it "
		             "in the shield.").arg(host, what), 15000);

		// The allowance only affects requests from here on, and the page has
		// already been assembled without them, so it has to be loaded again or
		// the fix is invisible. Once per site, by the guard above.
		if (web_view_backend *v = current_view()) {
			if (v->url().host() == host) {
				apply_policy(v, host);
				v->reload();
			}
		}
	});
	// Non-empty from the start: a view can be built before any tree is loaded,
	// and an empty rule set is a blocker that silently does nothing.

	// The per-view blockers created in `open_node` carry `acted`,
	// `relaxed_cookies` and `found_unanswerable`; `m_consent` is now the
	// window aggregator behind the dialog and the badge, and emits none of
	// them. `wire_consent` connects each per-view blocker.
	m_picker   = new element_picker(this);
	// **A pick answers the investigation that asked for it**, when one did;
	// otherwise it opens filter evolution as it always has.
	connect(m_picker, &element_picker::picked, this,
	         [this](const picked_element &e) {
		if (m_pick_for_investigation) {
			m_pick_for_investigation = false;
			if (m_investigation_window)
				m_investigation_window->answer_point(
				  QString("selector %1, tag %2, classes \"%3\", markup %4")
				      .arg(e.selector, e.tag, e.classes.join(' '),
				           e.snippet.left(300)));
			return;
		}
		open_filter_evolution();
	});
	connect(m_picker, &element_picker::aborted, this, [this] {
		if (m_pick_for_investigation) {
			m_pick_for_investigation = false;
			if (m_investigation_window)
				m_investigation_window->answer_point(QStringLiteral("none"));
			return;
		}
		m_status->showMessage("Element pick cancelled.", 3000);
	});
	connect(m_keepass, &keepass_bridge::associated_changed, this,
	         [this](bool ok, const QString &msg) {
		m_keepass_verified = ok;
		// Long enough to read when it carries a reason, as the one that the
		// pairing will not be kept does; six seconds was not (2026-11-12).
		m_status->showMessage("KeePassXC: " + msg, msg.size() > 60 ? 20000 : 6000);
		if (!ok && m_keepass->pairing_refused() && m_keepass_ask) {
			m_keepass_ask = false;
			ask_to_pair();
			return;
		}
		keepass_settled();
	});
	// Once, here, and not per press: a start that never reached KeePassXC would
	// leave one behind each time, and the next success would run them all.
	connect(m_keepass, &keepass_bridge::ready, this, [this] {
		if (m_keepass->restore_pairing() || m_keepass->associated())
			m_keepass->test_association();
		else if (m_keepass_ask)
			ask_to_pair();
		else
			keepass_settled();
	});
	connect(m_keepass, &keepass_bridge::error, this, [this](const QString &msg) {
		m_keepass_verified = false;
		m_status->showMessage("KeePassXC: " + msg, 8000);
	});

	m_players   = new player_launcher;
	m_downloads = new download_manager(this);
#ifdef Q_OS_ANDROID
	// A download nobody can find afterwards has not really been downloaded: Qt's
	// download location on Android is app-private and invisible to every file
	// manager, so a finished file is copied into the shared Downloads collection.
	{
		auto *publisher = new android_downloads(m_downloads, this);
		connect(publisher, &android_downloads::published, this,
		         [this](const QString &, const QString &) {
			// Said in our own status bar rather than a system toast, because the
			// browser knows when it is showing something else that matters more.
			m_status->showMessage("Saved to Downloads.", 6000);
		});
		connect(publisher, &android_downloads::failed, this,
		         [this](const QString &path, const QString &why) {
			// Named, because the file is still there and still openable: the
			// copy failed, not the download.
			m_status->showMessage(QString("Downloaded, but not copied to "
			                               "Downloads (%1). It is at %2")
			                          .arg(why, path),
			                       10000);
		});
	}
#endif
	// The manager has no transport of its own (sec 11.4); give it one. Sources are
	// tried in order, so adding a torrent source later is one line here.
	// **The engine's own page downloads, as a source like any other.**
	// Architecture doc sec 11.2 asks for one manager fed by two sources; this
	// is the one that was missing, and the handler below adopts a job on the
	// engine's first note. Registered here with the rest so `source_by_id`
	// answers when the downloads window asks what a row can do.
	m_engine_src = new engine_download_source(m_factory, this);
	m_downloads->add_source(m_engine_src);
	m_downloads->add_source(new http_download_source);
	// BitTorrent is a first-class source, not a side feature (sec 11.4). It is
	// only present when the build found libtorrent; there is no degraded mode.
	// A recording is a download once it exists; it is only started differently.
	m_capture_src = new capture_source;
	m_downloads->add_source(m_capture_src);
	connect(m_capture_src, &capture_source::stop_requested, this,
	         [this](int) { if (!m_capture_url.isEmpty()) toggle_capture(); });

	if (torrent_download_source::available()) {
		m_torrents = new torrent_download_source;
		m_downloads->add_source(m_torrents);
	}
	// The sec 11.4 obligation that replaces the VPN we deliberately do not ship:
	// a source whose participation is publicly observable cannot start until
	// the user has been told what it does. The manager holds the job; this is
	// where the telling happens.
	// Queued, not direct. consent_required is emitted from inside
	// download_manager::enqueue(), and this handler opens a modal dialog -- so a
	// direct connection would run a nested event loop inside enqueue() and not
	// return until the user answered. Every caller would then have to be safe
	// against that, including the URL-scheme handler that turns an in-page
	// magnet link into a download, where a nested loop inside an engine
	// callback is a genuinely bad place to be. Deferring keeps enqueue() a
	// function that returns.
	connect(m_downloads, &download_manager::consent_required, this,
	         &main_window::confirm_public_download, Qt::QueuedConnection);

	// The manager writes its history by itself whenever the terminal set
	// moves, so the shell never sees the return of that write. Without this
	// the only store in the profile whose failure said nothing.
	connect(m_downloads, &download_manager::save_failed, this,
	         [this] { saved_or_said(false, "the download history"); });

	// Links that are not pages (sec 11.4). The rule is deliberately general rather
	// than a test for one scheme: anything the browser will not render, but
	// which some download source will take, becomes a download. A magnet link
	// is simply the first thing that fits, and the shell still never names a
	// transport.
	if (factory) {
		// **A download a page started.** Reported rather than driven: the
		// engine keeps the transfer, because it may be a `blob:` the page
		// built or a url that only resolves with the session's cookies. All
		// the shell does is say where it went and whether it arrived, which
		// is the whole of what was missing -- an unaccepted download is
		// cancelled by Qt without a word, so every one of these used to look
		// like a click that did nothing.
		// **While downloads have a route, a page's goes by it too.** The server
		// has already answered the engine, on the ordinary connection, which
		// nothing here can prevent: what stays off it is the file itself.
		factory->set_download_divert(
		  [this](const web_view_factory::diverted_download &d) {
			if (!m_downloads || !download_route::shared().bound())
				return false;
			const QString name = d.file_name.isEmpty()
			                       ? d.url.fileName() : d.file_name;
			if (d.posted) {
				m_status->showMessage(
				  QString("%1 came from a form, which cannot be sent again through "
				          "%2, so it was not saved.")
				    .arg(name, download_route::shared().interface_name()), 12000);
				return true;
			}
			QString error, node_id;
			if (web_view_backend *v = current_view())
				node_id = m_views_by_id.key(v);
			download_hints hints;
			hints.known_media = true;   // the server said so, not the address
			if (!m_downloads->enqueue(d.url, node_id, &error, d.headers, name, hints))
				m_status->showMessage(error, 12000);
			else
				m_status->showMessage(QString("Downloading %1…").arg(name), 6000);
			return true;
		});
		factory->set_download_handler(
		  [this](const web_view_factory::engine_download &d) {
			// **Adopted, not merely narrated.** This handler used to show a
			// status line and return, so a page download existed for twelve
			// seconds in the status bar and nowhere else: no row in the
			// downloads window, and no line in the history, because there was
			// never a job. `adopt` is for exactly this -- a transport already
			// running -- and the engine keeps the transfer for the reasons
			// `qtwebengine_factory` records.
			// **An id of zero is a note nothing can adopt**, and the guard is
			// honest rather than defensive: the factory mints from one, so a
			// zero can only come from a backend that reports downloads
			// without identifying them. Narrating such a note is still
			// right; keying a job on it is not, because the next note could
			// not be matched to it.
			if (d.id && m_engine_src && m_downloads) {
				int job = m_engine_src->job_for(d.id);
				if (!job && !d.finished) {
					// **The node it came from, as far as the shell can know.**
					// sec 11.2 wants a download to belong to the node that
					// started it, and the note cannot say which: the engine's
					// signal is profile-wide and the only thing that could
					// name the page is a Qt type, which this seam forbids. So
					// the current tab, and a download begun by a background
					// tab is attributed to the front one -- stated rather
					// than hidden, because it is wrong in a way nobody would
					// otherwise notice.
					QString node_id;
					if (web_view_backend *v = current_view())
						for (auto it = m_views_by_id.cbegin();
						      it != m_views_by_id.cend(); ++it)
							if (it.value() == v) { node_id = it.key(); break; }
					job = m_downloads->adopt(m_engine_src, d.url, node_id);
					if (job)
						m_engine_src->adopted(job, d.id);
				}
				if (job)
					m_engine_src->report(job, d);
			}

			// And the status line stays, because the downloads window is not
			// open while somebody is reading a page.
			const QString name = QFileInfo(d.path).fileName();
			if (!d.finished) {
				m_status->showMessage(QString("Downloading %1…").arg(name), 6000);
				return;
			}
			// **A .torrent the page handed over is a torrent to start**, not
			// only a file (architecture sec 11.4: the same box, the same
			// result as any other download link). The engine fetched it with
			// the page's own session, so a sign-in it needed was already
			// there; the saved file is what the torrent is started from, and
			// stays where it was saved.
			if (d.ok && m_torrents && name.endsWith(".torrent", Qt::CaseInsensitive)) {
				start_download(QUrl::fromLocalFile(d.path));
				return;
			}
			if (d.ok) {
				m_status->showMessage(QString("Saved %1 to %2")
				                          .arg(name,
				                                QFileInfo(d.path).absolutePath()),
				                       12000);
				return;
			}
			// **The reason, where there is one.** "Download of x failed" told
			// somebody that something went wrong and nothing they could act
			// on; a full disk, a refused directory and a timeout want
			// different answers from them. The sentence stays the same shape
			// when a backend cannot say why, rather than growing an empty
			// colon.
			const QString what = name.isEmpty() ? d.url.toString() : name;
			m_status->showMessage(
			  d.why.isEmpty() ? QString("Download of %1 failed").arg(what)
			                  : QString("Download of %1 failed: %2")
			                        .arg(what, d.why), 12000);
		});

		factory->set_external_url_handler(
		  [this](const QUrl &url) { open_external_url(url); });
	}
	// The local proxy is optional: if it cannot listen, Watch still works and
	// simply hands over the raw URL (sec 10 -- it is an upgrade tier, not a
	// prerequisite).
	m_local_proxy = new local_proxy(this);
	// **The signal had no listener anywhere**, so a proxy that could not bind
	// was silent: the only hint was `downloads_dialog` saying "the local proxy
	// is not listening" to somebody who happened to press Watch on a
	// download, while `media_dialog` degraded wordlessly to a naked URL. It
	// is optional -- an upgrade tier, per the comment above -- so this
	// reports rather than refuses.
	//
	// Shown as it comes, rather than with a sentence about Watch appended:
	// the proxy also reports a capture it cannot write, where that sentence
	// would be wrong. Each condition carries its own consequence now.
	connect(m_local_proxy, &local_proxy::failed, this, [this](const QString &e) {
		qWarning("%s", qPrintable(e));
		if (m_status)
			m_status->showMessage(e, 12000);
	});
	m_local_proxy->start();

	// **Owned here rather than by the media dialog, which is what it used to
	// be.** That dialog is a stack object run with `exec()`, so closing it
	// destroyed the assembler mid-assembly and removed the temporary directory
	// the bytes were going into -- out from under a player that had been handed
	// the growing file and told playback would continue locally. See
	// `stream_assembly.h`.
	m_assembly = new stream_assembly(m_players, m_downloads, m_local_proxy, this);
	// Once the dialog has gone this is the only place an assembly can still be
	// seen. Timed rather than permanent: progress arrives per segment and keeps
	// it refreshed, and the last message is one somebody should be able to
	// dismiss by doing anything else.
	connect(m_assembly, &stream_assembly::status, this, [this](const QString &t) {
		if (m_status)
			m_status->showMessage(t, 8000);
	});

	m_filters   = new filter_list;
	m_subscribed = new filter_list;
	// The cosmetic half of sec 12 is created per view, in `open_node`: see
	// the note there for why one shared bridge answered for the wrong site.

	// Saved settings are applied here rather than by the settings dialog, so
	// they take effect on a run where that dialog is never opened -- otherwise
	// "settings persist" quietly means "settings persist if you go and look".
	settings_store::load_into(m_players, m_downloads, m_torrents, nullptr, nullptr);
	connect(m_media, &media_detector::site_updated,
	         this, &main_window::on_media_found, Qt::QueuedConnection);
	// **The badge follows the switch, from wherever the switch was moved.**
	// `on_policy_changed` is connected to the shield's dialog only, and the
	// global default for Auto-detect media lives in the settings dialog -- so
	// hanging this off that slot would have left the badge standing for
	// somebody who turned watching off for everything. `changed()` is emitted
	// by every mutation the engine has, which is the one place that cannot be
	// forgotten; the detector's own drop is connected the same way and for the
	// same reason.
	connect(m_policy, &policy_engine::changed, this, [this] {
		if (web_view_backend *v = current_view())
			refresh_media_affordance(v->url().host());
	});
	// **And the per-site settings back onto the live views, off the same
	// signal and for a worse failure.** Two halves of the ads switch are
	// consulted per request and per page, so a site moved to allow stops being
	// filtered at once. A scriptlet is injected at DocumentCreation out of a
	// collection `inject_scriptlets` fixed when the view was made, and nothing
	// re-read it -- so the switch worked on a tab opened afterwards and not on
	// the one the person was looking at, which is the shape of fault nobody
	// reports because the fix is "open it again". `apply_policy` had the
	// mirror of it: the shield re-applied to the current view only, so a
	// second tab on the same site kept the settings the site rule had just
	// changed.
	//
	// `changed()` rather than `on_policy_changed`, for the reason the comment
	// above gives: the ads setting is reachable from the shield, from the
	// settings dialog, from a bundle import and from a rules file read off
	// disk, and this is the one place none of those can miss.
	//
	// **Through a timer rather than directly, which is not decoration.**
	// `changed()` is emitted per mutation, and a bundle import writes hundreds
	// inside one event loop turn. Done inline, `apply_policy` would flip
	// `desktop_site` on an intermediate value and reload the page for each
	// flip, and every view's scriptlet source would be rebuilt as many times.
	// Single-shot at zero coalesces a whole turn's worth into one pass, which
	// is why the explicit loop the settings dialog has always run is correct
	// and was not enough on its own.
	// The guard, rather than relying on this connection sitting below the
	// timer's creation: it does not, and a mutation arriving in between would
	// otherwise call start() on null.
	connect(m_policy, &policy_engine::changed, this,
	         [this] { if (m_policy_timer) m_policy_timer->start(); });
	// The security spine is wired up before we get here: the factory owns the
	// profile with the interceptor and cookie filter already installed on it
	// (architecture doc sec 6/sec 7.3), and the policy engine is shared with them.

	m_model = new tab_tree_model(this);
	m_proxy = new tree_sort_proxy(this);
	m_proxy->setSourceModel(m_model);
	m_flat_proxy = new tree_flat_proxy(this);
	m_flat_proxy->setSourceModel(m_model);
	m_flat_sort = new QSortFilterProxyModel(this);
	m_flat_sort->setSourceModel(m_flat_proxy);
	m_flat_sort->setDynamicSortFilter(true);
	m_flat_sort->setSortRole(tab_tree_model::last_seen_role);
	m_flat_sort->sort(0, Qt::DescendingOrder);

	m_policy_timer = new QTimer(this);
	m_policy_timer->setSingleShot(true);
	m_policy_timer->setInterval(0);    // coalesce one turn's mutations
	connect(m_policy_timer, &QTimer::timeout, this,
	         &main_window::reapply_policy_to_views);

	m_subs_reload_timer = new QTimer(this);
	m_subs_reload_timer->setSingleShot(true);
	m_subs_reload_timer->setInterval(250);    // debounce: a tick and an untick is
	                                    // one reload, not two
	connect(m_subs_reload_timer, &QTimer::timeout, this,
	         &main_window::reload_subscriptions_now);

	m_save_timer = new QTimer(this);
	m_save_timer->setSingleShot(true);
	m_save_timer->setInterval(1500);   // debounce structural saves
	connect(m_save_timer, &QTimer::timeout, this, &main_window::flush_tree);
	// **A second connection rather than a call inside the slot.** Qt runs
	// these in the order they were made, so the hint is refreshed once the
	// write has happened -- and `save_view_state` is `const`, so it could not
	// have called a refresh itself anyway.
	connect(m_save_timer, &QTimer::timeout, this,
	         &main_window::refresh_save_hint);

	// **The view's own debounce, and deliberately not the tree's.** The two
	// are wired the same way and to the same purpose -- see the comment on
	// `structure_changed` below, which this follows -- but they must not share
	// a timer. `flush_tree` writes the whole outline and every tab's history;
	// hanging the view state off it would rewrite a ten-thousand-node file
	// every time somebody dragged a window edge, and dragging an edge is the
	// most frequent thing on this list by a wide margin.
	//
	// Longer than the tree's, because what feeds it is a gesture rather than
	// an edit: a resize or a drag through the tree emits continuously and
	// stops when the hand stops, and the point of the interval is to be past
	// the end of the gesture rather than inside it.
	// Sec 5.4's memory pressure, asked twice a minute: a read of one small
	// file the kernel writes on demand.
	m_pressure_timer = new QTimer(this);
	m_pressure_timer->setInterval(30000);
	connect(m_pressure_timer, &QTimer::timeout, this, &main_window::check_memory_pressure);
	m_pressure_timer->start();

	m_view_timer = new QTimer(this);
	m_view_timer->setSingleShot(true);
	m_view_timer->setInterval(2500);
	connect(m_view_timer, &QTimer::timeout, this, &main_window::save_view_state);
	connect(m_view_timer, &QTimer::timeout, this,
	         &main_window::refresh_save_hint);

	// **And the third thing a crash used to take: the tabs' own pasts.**
	// A blob reached disk only when its view was suspended, which happens on
	// the way out and nowhere else, so a crash returned every live tab to its
	// current url with nothing behind it.
	//
	// 5000ms, the longest of the three, and the two reasons pull the same way.
	// It is the most expensive writer -- measured below -- and it is the only
	// one whose loss window is bounded by a crash alone, since every ordinary
	// exit writes the blobs through `save_everything`. What feeds it is also a
	// discrete event rather than a gesture: a page load, of which a redirect
	// chain delivers several, and five seconds coalesces the burst.
	//
	// **Measured before it was built, which is what settled that it could be.**
	// `save_state()` is `QDataStream << *history()` and nothing else, so it was
	// timed on its own against Qt WebEngine, offscreen, on this machine:
	//
	//     history depth   1     4     12     30 entries
	//     per view       21    80    131    346 us
	//     blob          778  3220   9756  24624 bytes
	//
	// About 10us and 815 bytes per history entry over a small fixed cost. The
	// worst arrangement anybody is likely to have -- twenty tabs each thirty
	// pages deep -- is 6.9ms and 492kB, which is under one frame at 60Hz and
	// only after a load has settled. The open question was whether this was
	// affordable at all; it is, by a wide margin, and the number is here so
	// that nobody has to ask again.
	m_blob_timer = new QTimer(this);
	m_blob_timer->setSingleShot(true);
	m_blob_timer->setInterval(5000);
	connect(m_blob_timer, &QTimer::timeout, this, &main_window::flush_blobs);
	// **And the hint, like the other two.** This one was missing, and it is
	// the longest of the three: the tree's write refreshed the hint while
	// the history was still pending, nothing refreshed it after, and
	// "Saving..." stayed on screen with everything already on disk.
	connect(m_blob_timer, &QTimer::timeout, this,
	         &main_window::refresh_save_hint);

	// A logout, a shutdown or a Ctrl-C ends the process without ever closing
	// the window, so `closeEvent` -- the only thing that writes the view state
	// and the tab blobs -- never ran for any of them. See shutdown_signals.h
	// for why the handler cannot do the saving itself.
	//
	// Quit rather than close: `save_everything()` has already done what
	// `closeEvent` would do, and calling `close()` here would run the whole
	// list a second time over views it has just suspended.
	auto *shutdown = new shutdown_signals(this);
	connect(shutdown, &shutdown_signals::received, this, [this](int signo) {
		qInfo("caught signal %d; saving before exit", signo);
		if (!save_everything())
			qWarning("could not write the tab tree to %s; tabs opened since "
			          "the last save are lost",
			          qPrintable(m_tree_path));
		QCoreApplication::quit();
	});
	if (!shutdown->armed())
		qWarning("shutdown signals not installed; a signalled exit will lose "
		          "the view state and any unsaved tabs");

	// --- Layout: menu bar, toolbar, splitter, status bar -----------------
	// No QMainWindow, so each piece of window furniture is an ordinary child
	// widget in the layout (see the note on the class declaration).
	QVBoxLayout *outer = new QVBoxLayout(this);
	outer->setContentsMargins(0, 0, 0, 0);
	outer->setSpacing(0);

	// **Before the menu bar, because the menu bar puts it in the View menu.**
	// It used to be created by `bar->addAction` further down, so at this point
	// it was null and the menu entry was skipped -- silently, by a guard that
	// turned a missing action into a no-op. The toolbar adds this same object
	// below; one action cannot disagree with itself about whether the tree is
	// showing.
	m_drawer_action = new QAction("Tab tree", this);
	outer->addWidget(build_menu_bar());

	// --- Toolbar --------------------------------------------------------
	QToolBar *bar = new QToolBar(this);
	bar->setMovable(false);

	// Icons from the style, with the characters as their text. On the desktop
	// the characters alone were fine; on a phone the font had no glyph for the
	// reload arrow
	// and the reload button rendered as an empty box, while back and forward
	// happened to survive. Asking the style for the icon is both prettier and
	// not a bet on what fonts a platform ships.
	// The Go menu's own actions, added to the toolbar as well: one command, one
	// action, one enabled state. The toolbar is icon-only, so the menu text is
	// never drawn here -- and if a platform ships no icon for one of them, what
	// appears is the word rather than the box a missing glyph used to leave.
	QAction *back_act   = m_back_action;
	QAction *fwd_act    = m_fwd_action;
	QAction *reload_act = m_reload_action;
	// **The drawer button first, before Back.** It was fourth, after the
	// navigation trio, which put the one control that reveals *where you are* in
	// the middle of the controls that move you around. Leftmost is where the
	// phone apps that have this pattern put it -- Claude's among them -- and it
	// is the position a thumb finds without looking.
	//
	// **Named rather than drawn as a glyph, because the name is what a screen
	// reader says.** This was `addAction()` with a hamburger glyph, U+2630, and
	// an action's text is where
	// Qt gets a toolbar button's accessible name from -- so the one control
	// that reveals the whole tab tree announced itself as a hamburger
	// character. The toolbar is `ToolButtonIconOnly` and the icon is set two
	// lines below with a `QStyle` fallback, so this text is never drawn; it
	// exists to be read aloud.
	bar->addAction(m_drawer_action);
	// **A shortcut, because the button cannot be reached without one.** A
	// QToolButton is `NoFocus` under this style, so Tab never lands on it --
	// measured, the chain is tree, search, sort, address and back again, and
	// the toolbar is not in it. With no shortcut and no menu entry, the tab
	// tree, which is what this browser is, could be opened only with a
	// pointer. Ctrl+B is what a sidebar toggle is called elsewhere and was
	// free here; the other 21 shortcuts are listed by `test_rotation`.
	m_drawer_action->setShortcut(QKeySequence("Ctrl+B"));
	bar->addAction(back_act);
	bar->addAction(fwd_act);
	bar->addAction(reload_act);
	m_drawer_action->setIcon(themed_icon("drawer", { "view-list-symbolic", "view-list-details",
		                                      "format-justify-fill" }, style(),
	                                            QStyle::SP_FileDialogDetailedView));
	m_drawer_action->setStatusTip("Show or hide the tab tree");
	// **Checkable, and shown at every width.** It used to appear only on a
	// window narrow enough to put the tree in a drawer, so on a desktop there
	// was no way to get the pane out of the way at all -- the splitter could
	// be dragged shut, which is not the same offer and does not come back.
	//
	// Checkable because the state is the answer to the question the button
	// asks. It is also, as it happens, the only checkable button in this
	// toolbar: everything else here acts and returns, and the rest of what
	// toggles lives in menus, where a tick says it instead.
	m_drawer_action->setCheckable(true);
	m_drawer_action->setChecked(true);
	connect(m_drawer_action, &QAction::triggered, this,
	         [this](bool on) { set_tree_visible(on); });

	back_act->setIcon(themed_icon("back", { "go-previous" }, style(), QStyle::SP_ArrowBack));
	fwd_act->setIcon(themed_icon("forward", { "go-next" }, style(), QStyle::SP_ArrowForward));
	reload_act->setIcon(themed_icon("reload", { "view-refresh" }, style(),
	                                 QStyle::SP_BrowserReload));
	back_act->setToolTip("Back");
	fwd_act->setToolTip("Forward");
	reload_act->setToolTip("Reload");
	bar->setToolButtonStyle(Qt::ToolButtonIconOnly);
	update_navigation();

	// An `address_line` rather than a plain `QLineEdit`, so the on-screen
	// keyboard is asked for a Go key -- see `address_input.h` for why a hint
	// cannot do it.
	auto *address_field = new address_line(this);
	m_address = address_field;
	// Escape with something typed: put the page's own address back and hand
	// the keyboard to the page, which is where somebody who has just given up
	// on typing an address wants it.
	connect(address_field, &address_line::abandoned, this, [this] {
		m_address->setModified(false);
		if (web_view_backend *v = current_view()) {
			update_address(v->url().toString(), /*force=*/true);
			if (QWidget *w = v->widget())
				w->setFocus(Qt::OtherFocusReason);
		} else {
			update_address(QString(), /*force=*/true);
		}
	});
	// **A line edit with no name is "edit box" and nothing else.** Qt names a
	// widget from its label, and this one has none -- there is no room on a
	// toolbar for the word "Address" and sighted users do not need it. So the
	// name is set here instead, which is the only way it reaches anybody using
	// a screen reader. Measured before this: `grep -rn QAccessible src/`
	// returned nothing at all, in a browser whose address bar is the one
	// control everything else goes through.
	m_address->setAccessibleName("Address");
	m_address->setAccessibleDescription(
	  "Type a web address to go to it, or words to search for");
	m_address->setPlaceholderText("Address");
	m_address->setClearButtonEnabled(true);
	// A leading "Not secure" mark, shown only on plain-http pages. Hidden by
	// default and toggled from the current page's scheme in update_navigation;
	// https carries nothing, the modern convention that a secure connection is
	// the expectation rather than a badge.
	m_insecure_action = m_address->addAction(
	  themed_icon({ "security-low", "dialog-warning" }, style(),
	              QStyle::SP_MessageBoxWarning),
	  QLineEdit::LeadingPosition);
	m_insecure_action->setObjectName("insecure_indicator");
	// Text for a screen reader and for the action-label invariant the suite
	// checks; a QLineEdit action renders only its icon, so this does not show.
	m_insecure_action->setText("Not secure");
	m_insecure_action->setToolTip("Not secure: this page was loaded over plain "
	                              "HTTP, so what you type here can be read or "
	                              "changed on the network.");
	m_insecure_action->setVisible(false);
	// **What the on-screen keyboard should do here, which nothing had told
	// it.** No input-method hints were set anywhere in this application, so on
	// a phone this box behaved like a message box: the first letter
	// capitalised, and predictive text composing and correcting as you go.
	// That is the reported "editing is a bit wonky", and it reaches further
	// than untidiness -- while an IME is composing, the key that should submit
	// commits the composition instead, so the address never loads and the box
	// simply sits there.
	//
	// **`ImhUrlCharactersOnly` is deliberately not among these**, tempting as
	// it looks. This box takes search terms as well as addresses --
	// `navigate_to_address` decides between them -- and a URL keyboard has no
	// space bar, so it would trade a wonky address for an unusable search.
	// `ImhLatinOnly` is out for the same reason: a search is whatever somebody
	// wants to type.
	m_address->setInputMethodHints(Qt::ImhNoAutoUppercase |
	                                Qt::ImhNoPredictiveText);
#ifdef Q_OS_ANDROID
	// **A Go button, because the keyboard's own key does not submit.**
	// Reproduced on a Galaxy Note 9: the action key reads *Next*, not Go, and
	// tapping it moves focus out of the field instead of navigating -- so the
	// address sits there, nothing loads, and the keyboard closes. A return
	// sent afterwards goes nowhere either, the field no longer having focus.
	//
	// The hints above fix the typing and cannot fix this: which action key an
	// IME offers is its own decision, and Qt exposes no hint that asks for Go.
	// Rather than guess at one, this stops depending on the keyboard at all --
	// which is what every mobile browser does, and is a control a person can
	// see.
	//
	// Android only. On the desktop Return already works and a button beside
	// the clear cross would be clutter for a key everybody has.
	QAction *go = m_address->addAction(
	  themed_icon({ "go-jump", "media-playback-start" }, style(),
	               QStyle::SP_ArrowForward),
	  QLineEdit::TrailingPosition);
	go->setToolTip("Go to this address");
	connect(go, &QAction::triggered, this, &main_window::navigate_to_address);
#endif
	connect(m_address, &QLineEdit::returnPressed, this, &main_window::navigate_to_address);
	// **Suggestions while typing, from the tree** (`address_suggest.h`).
	// Unfiltered, because the ranking is ours and a completer filtering by
	// prefix would drop every title match. Shown as "title -- address";
	// choosing one puts the address in the bar and goes there, as Return
	// would. Only on an edit, so the bar following the page never opens it.
	m_suggestions = new QStandardItemModel(this);
	m_completer = new QCompleter(m_suggestions, this);
	m_completer->setCompletionMode(QCompleter::UnfilteredPopupCompletion);
	m_completer->setCaseSensitivity(Qt::CaseInsensitive);
	m_completer->setMaxVisibleItems(8);
#ifdef Q_OS_ANDROID
	// **Not the completer's popup on Android: it killed the app on the first
	// letter typed.** The popup is a window of its own, and opening one from
	// inside the keyboard's input event needs a new surface from Android's UI
	// thread -- which is blocked waiting on this one for the keyboard. Qt
	// aborts rather than deadlock: "Failed to acquire deadlock protector for
	// QAndroidPlatformOpenGLWindow::eglSurface()", on the Fold3, 2026-10-29.
	// A list inside the window needs no surface. It takes no focus, so a tap
	// on a suggestion does not first close it by taking focus from the bar.
	m_suggest_list = new QListWidget(this);
	m_suggest_list->setObjectName("address_suggestions");
	m_suggest_list->setFocusPolicy(Qt::NoFocus);
	m_suggest_list->setAccessibleName("Suggestions");
	m_suggest_list->hide();
	connect(m_suggest_list, &QListWidget::itemClicked, this, [this](QListWidgetItem *it) {
		const QString url = it ? it->data(Qt::UserRole).toString() : QString();
		const QString kind = it ? it->data(Qt::UserRole + 1).toString() : QString();
		show_suggest_list(false);
		if (url.isEmpty())
			return;
		if (kind == QLatin1String("paste") && m_editor_panel && m_editor_panel->isVisible()) {
			m_address_editor->paste_text(url);
			m_address_editor->setFocus(Qt::OtherFocusReason);
			return;
		}
		if (kind == QLatin1String("paste")) {
			// The page's address is replaced, never appended to; text the
			// person has edited takes the paste at their cursor
			// (`address_editor::paste_text` says why).
			if (m_address->isModified())
				m_address->insert(url);
			else
				m_address->setText(url);
			m_address->setModified(true);
			m_address->setFocus(Qt::OtherFocusReason);
			return;
		}
		close_address_editor();
		m_address->setText(url);
		navigate_to_address();
	});
	// **Paste, from a row in the window's own list.** Qt's paste bubble on
	// Android is drawn over the menu bar and does not take the tap: the touch
	// lands in the View menu under it, and nothing is pasted -- which made a
	// meeting link impossible to open (the holder, 2026-10-30; reproduced on
	// the emulator). Chrome on Android offers the copied link the same way.
	// Queued: the focus arrives inside a touch, and the list moves the page
	// aside through Java, which is not something to do from in there.
	//
	// **Only for focus somebody asked for.** Focus handed on by Qt, or
	// returned from a popup or another app, opened the editor too. It covers
	// the toolbar and has no button to leave by, so to the holder the tab
	// button and its neighbours had vanished under a stretched address.
	connect(address_field, &address_line::focused, this, [this](Qt::FocusReason reason) {
		if (reason == Qt::TabFocusReason || reason == Qt::BacktabFocusReason ||
		    reason == Qt::ActiveWindowFocusReason || reason == Qt::PopupFocusReason)
			return;
		QTimer::singleShot(0, this, [this] {
			if (!m_address->hasFocus())
				return;
			if (m_address_editor)
				open_address_editor();
			else if (!m_address->isModified())
				offer_clipboard();
		});
	});
	connect(m_address, &QLineEdit::editingFinished, this, [this] { show_suggest_list(false); });

	// **The editing box** (`address_editor`): the window's width, over the
	// toolbar, with Go and Clear beside it. The toolbar's field opens it on
	// focus and gets what was typed back on Go.
	m_editor_panel = new QFrame(this);
	m_editor_panel->setObjectName("address_editor_panel");
	m_editor_panel->setAutoFillBackground(true);
	auto *panel_row = new QHBoxLayout(m_editor_panel);
	panel_row->setContentsMargins(4, 4, 4, 4);
	panel_row->setSpacing(4);
	m_address_editor = new address_editor(m_editor_panel);
	m_address_editor->setObjectName("address_editor");
	m_address_editor->setAccessibleName("Editing the address");
	m_address_editor->cleaner = [this](const QString &t) { return cleaned_link(t); };
	panel_row->addWidget(m_address_editor, 1);
	auto *panel_buttons = new QVBoxLayout;
	panel_buttons->setSpacing(4);
	auto *go_button = new QToolButton(m_editor_panel);
	go_button->setIcon(themed_icon({ "go-jump", "media-playback-start" }, style(),
	                               QStyle::SP_ArrowForward));
	go_button->setText("Go");
	go_button->setAccessibleName("Go to the address being edited");
	go_button->setFocusPolicy(Qt::NoFocus);
	auto *clear_button = new QToolButton(m_editor_panel);
	clear_button->setIcon(themed_icon({ "edit-clear" }, style(), QStyle::SP_LineEditClearButton));
	clear_button->setText("Clear");
	clear_button->setAccessibleName("Clear the address");
	clear_button->setFocusPolicy(Qt::NoFocus);
	panel_buttons->addWidget(go_button);
	panel_buttons->addWidget(clear_button);
	panel_buttons->addStretch(1);
	panel_row->addLayout(panel_buttons);
	m_editor_panel->hide();
	connect(go_button, &QToolButton::clicked, this, &main_window::submit_address_editor);
	connect(clear_button, &QToolButton::clicked, this, [this] {
		m_address_editor->clear();
		m_address_editor->setFocus(Qt::OtherFocusReason);
	});
	connect(m_address_editor, &address_editor::submitted, this, &main_window::submit_address_editor);
	connect(m_address_editor, &address_editor::abandoned, this, &main_window::close_address_editor);
	connect(m_address_editor, &address_editor::left, this, [this] {
		// Queued: where focus went is known only once it has arrived. The
		// rows and buttons take no focus, so tapping them keeps it here.
		QTimer::singleShot(0, this, [this] {
			if (m_editor_panel && m_editor_panel->isVisible() &&
			    !m_editor_panel->isAncestorOf(QApplication::focusWidget()))
				close_address_editor();
		});
	});
	connect(m_address_editor, &address_editor::typing, this, [this](const QString &t) {
		m_typed = t;
		place_address_editor();
		if (m_suggest_timer)
			m_suggest_timer->start();
	});
#else
	m_address->setCompleter(m_completer);
#endif
#ifdef Q_OS_ANDROID
	// **After the keys stop, not on each one.** Rebuilding the list on every
	// keystroke reached into Java -- `set_obscured` moves the page aside --
	// from inside the keyboard's own input event, and a burst of typing came
	// out scrambled: `https://example.org/meet-42` typed in one go read
	// `:/http/example.org/meet-42s`, while the same text typed in pieces was
	// right (emulator, 2026-10-30). Chrome waits for a pause the same way.
	m_suggest_timer = new QTimer(this);
	m_suggest_timer->setSingleShot(true);
	m_suggest_timer->setInterval(150);
	connect(m_suggest_timer, &QTimer::timeout, this, [this] {
		// Only while somebody is still in the bar: a timer started by the
		// last keystroke fired after Go had loaded the page, put the list
		// back, and left the page moved aside behind it (emulator,
		// 2026-10-30).
		if (m_address->hasFocus() || (m_address_editor && m_address_editor->hasFocus()))
			refresh_suggestions(m_typed);
	});
	connect(m_address, &QLineEdit::textEdited, this, [this](const QString &t) {
		m_typed = t;
		m_suggest_timer->start();
	});
	connect(address_field, &address_line::typing, this, [this](const QString &t) {
		m_typed = t;
		m_suggest_timer->start();
	});
#else
	connect(m_address, &QLineEdit::textEdited, this, &main_window::refresh_suggestions);
#endif
	// A row reached with the arrow keys is written into the bar by `setText`,
	// which clears the flag `update_address` reads -- so the next address the
	// page reported put its own back over the choice. It is the person's.
	// Queued: `QLineEdit` connects its own `setText` to this signal each time
	// it takes focus, so it runs after anything connected here.
	connect(m_completer, qOverload<const QString &>(&QCompleter::highlighted), this,
	         [this](const QString &) { m_address->setModified(true); },
	         Qt::QueuedConnection);
	connect(m_completer, qOverload<const QModelIndex &>(&QCompleter::activated), this,
	         [this](const QModelIndex &at) {
		const QString url = at.data(Qt::EditRole).toString();
		if (url.isEmpty())
			return;
		m_address->setText(url);
		navigate_to_address();
	});
	// A floor, so that a narrow window overflows the buttons rather than
	// crushing the field -- see `k_address_min` for the measurement.
	m_address->setMinimumWidth(k_address_min);
	bar->addWidget(m_address);

	// The media affordance sits next to the policy shield and stays hidden
	// until something is detected -- detection is progressive, so it fades in a
	// beat after load rather than being present and empty (sec 11.3).
	m_media_action = bar->addAction("Media");
	m_media_action->setIcon(themed_icon("media", { "applications-multimedia",
		                                     "media-playback-start" }, style(),
	                                           QStyle::SP_MediaPlay));
	m_media_action->setToolTip("Watch or download media on this page");
	m_media_action->setVisible(false);
	connect(m_media_action, &QAction::triggered, this, &main_window::open_media);

	// sec 13.2 asks for a key icon in the field or the toolbar, and now there is
	// one. This was a *text* action, on the argument that inventing a glyph for
	// one affordance would make it the odd one out -- true, and answered by not
	// inventing one: `dialog-password` is a standard freedesktop name that every
	// icon theme ships, so the key is the desktop's key, drawn to match the
	// arrows beside it.
	//
	// If a theme has neither name the icon comes back null and the action keeps
	// its word, which is what the whole toolbar did until today. An icon-only
	// button with nothing behind it would be worse than the text ever was.
	m_key_action = bar->addAction("Key");
	m_key_action->setIcon(themed_icon("key", { "dialog-password", "password" }, style(),
	                                   QStyle::SP_CustomBase));
	// An icon needs this in a way a word did not: with the label gone, the
	// tooltip is the only thing that says what the button is.
	m_key_action->setToolTip("Fill a saved password from KeePassXC");
	m_key_action->setStatusTip("Ask KeePassXC for this site's logins");
	// **Permanent, and disabled until this page has a login to fill.**
	//
	// It used to appear only when a page raised a form, which made the feature
	// invisible until the moment it was needed -- and something that appears
	// without being asked for is read as a notification rather than as a
	// control somebody can look for. A button that is always in the same place
	// can be found, and its enabled state answers "does this page have a login
	// at all" without anybody having to click.
	//
	// Disabled rather than live-and-explaining, because the honest failure
	// here is silence: with no fields on the page a fill has nothing to write,
	// so a live button would query the vault, offer a picker, and then appear
	// to do nothing. `blocked_reason` has no case for it and should not grow
	// one -- the page either has a form or it does not, and that is knowable
	// here without asking anybody.
	//
	// It also means a click is only possible when there is something to fill,
	// so the automatic request the page script makes on load
	// (`passwordFields().length` in `autofill_script.h`) is the only thing that
	// ever enables it. Nothing has to tell a manual click apart from a
	// detected form, because the disabled state makes the first impossible.
	reset_key_action();
#ifdef Q_OS_ANDROID
	// **Absent on a phone**, where there is no KeePassXC to reach -- see
	// `keepass_bridge::unavailable_reason`. Disabled, it was a dead key in the
	// toolbar whose reason sat in a tooltip a touch screen cannot show, and a
	// login page's script would enable it to fail on the first tap.
	m_key_action->setVisible(false);
#endif
	connect(m_key_action, &QAction::triggered, this, [this] {
		// Ask again, through the whole gate. Cheaper designs were available --
		// re-opening the last picker, or caching the entries -- and both mean
		// holding credentials for longer than the fill that asked for them.
		// Re-asking costs one round trip to a local socket and keeps sec 13.3.
		if (autofill_controller *af = current_autofill()) {
			m_autofill_asked = af;
			af->request_credentials(af->page_origin());
		}
	});

	// **On the toolbar rather than in a menu, and that is the whole design.**
	// The value of this button is that it costs one click *at the moment*
	// something got through. Two clicks and a menu someone has to learn is a
	// button nobody presses while annoyed, which is the only time it is worth
	// pressing. See annoyance_log.h.
	m_annoyed_action = bar->addAction("Annoyed");
	m_annoyed_action->setIcon(themed_icon("annoyed", { "face-angry", "face-sad",
		                                       "emblem-important" }, style(),
	                                             QStyle::SP_MessageBoxWarning));
	// Says what "something" is and what pressing does: the bare phrase left
	// a new user guessing (2026-12-11).
	m_annoyed_action->setToolTip("Something got through here — an ad, a popup, a "
	                             "cookie banner? Press to say so and pick a fix");
	m_annoyed_action->setStatusTip("Record what this page was doing, and pick a "
	                                "tool if one fits");
	connect(m_annoyed_action, &QAction::triggered, this,
	         &main_window::report_annoyance);

	// **Only when there is something to confirm.** A satisfaction button that
	// is always there measures who likes pressing buttons; this one appears
	// after rules are applied and asks the one question nothing else can
	// answer -- did they break the page? Over-blocking is silent: no error, no
	// console message, nothing in the request log, just a player that does not
	// start. Hidden again the moment it is answered.
	m_confirm_action = bar->addAction("Still working?");
	m_confirm_action->setIcon(themed_icon("confirm", { "face-smile", "dialog-question",
		                                       "emblem-default" }, style(),
	                                             QStyle::SP_MessageBoxQuestion));
	m_confirm_action->setToolTip("New rules were applied here — did they break "
	                              "anything?");
	m_confirm_action->setVisible(false);
	connect(m_confirm_action, &QAction::triggered, this,
	         &main_window::confirm_rules);

	QAction *shield_act = bar->addAction("Shield");
	shield_act->setIcon(themed_icon("shield", { "security-high", "security-medium",
		                                 "channel-secure" }, style(),
	                                       QStyle::SP_VistaShield));
	shield_act->setToolTip("Site controls");
	shield_act->setStatusTip("Permissions and filtering for this site");
	connect(shield_act, &QAction::triggered, this, &main_window::open_site_controls);
	m_shield_button = bar->widgetForAction(shield_act);

	outer->addWidget(bar);

	// --- Central splitter ----------------------------------------------
	m_tree = new tab_tree_view(this);
	// The other half of the same gap: the tree is this browser's tab list, and
	// an unnamed tree view is announced as one.
	m_tree->setAccessibleName("Tab tree");
	m_tree->setAccessibleDescription(
	  "Open tabs and folders; a row opens the page it names");
	m_tree->setModel(m_proxy);
	m_tree->set_ask_before_delete(settings_store::ask_before_delete());
	// The shortcut is scoped to the tree, so the action has to be on it.
	if (m_undo_delete_action)
		m_tree->addAction(m_undo_delete_action);
	// Say what went, and offer it back, for as long as the offer stands.
	connect(m_tree, &tab_tree_view::about_to_delete, this,
	        &main_window::note_page_after_delete);
	connect(m_tree, &tab_tree_view::deleted, this, [this](const QString &what) {
		open_page_after_delete();
		m_status->showMessage(QString("Deleted %1").arg(what), 10000);
		if (m_undo_delete_button && m_model->can_undo_delete()) {
			m_undo_delete_button->show();
			m_undo_delete_timer->start();
		}
	});
	// **The grip's position depends on whether the scrollbar is there**, and
	// the bar arrives when a tab is opened rather than when the window is
	// resized -- so laying the drawer out only on resize would leave the grip
	// sitting on a bar that appeared afterwards. `layout_drawer` returns at
	// once when the window is wide, so this costs nothing on a desktop.
	// Queued, because the bar is shown by the layout that FOLLOWS the range
	// change: running inline reads the geometry as it was and puts the grip
	// back where it already is.
	connect(m_tree->verticalScrollBar(), &QScrollBar::rangeChanged, this,
	         [this] { layout_drawer(); }, Qt::QueuedConnection);
	// One place to persist, however the change was made -- a drag, a rename, a
	// new folder. The tree file is the canonical record and a change that
	// survived only until the next launch would be worse than a refusal.
	connect(m_model, &tab_tree_model::structure_changed, this,
	        &main_window::save_tree_soon);
	// And the same for the view state, which the model cannot see. Opening a
	// folder and moving the current row change nothing in the tree file, so
	// `structure_changed` never fires for them and until now nothing but
	// `closeEvent` ever wrote them down.
	connect(m_tree, &QTreeView::expanded,  this, &main_window::save_view_soon);
	connect(m_tree, &QTreeView::collapsed, this, &main_window::save_view_soon);
	// After `setModel`, which is what creates the selection model: connecting
	// above it reads a null pointer, and Qt's connect on one is a runtime
	// warning rather than a compile error.
	if (QItemSelectionModel *sel = m_tree->selectionModel())
		connect(sel, &QItemSelectionModel::currentChanged,
		        this, &main_window::save_view_soon);
	// **Edit's tab actions follow the selection.** Selection and structure
	// both move what is selected: a delete or a filter drops rows without the
	// selection model saying so.
	if (QItemSelectionModel *sel = m_tree->selectionModel())
		connect(sel, &QItemSelectionModel::selectionChanged,
		        this, &main_window::update_selection_actions);
	connect(m_model, &tab_tree_model::structure_changed,
	        this, &main_window::update_selection_actions);
	connect(m_proxy, &QAbstractItemModel::layoutChanged,
	        this, &main_window::update_selection_actions);
	connect(m_proxy, &QAbstractItemModel::modelReset,
	        this, &main_window::update_selection_actions);
	// Locking the tab that is showing changes what Back and Forward may do, and
	// the toolbar has no other reason to look again. Cheap enough to run for
	// every structural change rather than adding a signal that means "a lock
	// moved": it reads two booleans off the current view.
	connect(m_model, &tab_tree_model::structure_changed, this,
	        &main_window::update_navigation);
	// Reopen is available exactly when something has been deleted. Refreshed on
	// every structural change -- a delete fills the stack, a reopen empties one
	// slot -- behind a guard because the menu may not be built yet here.
	connect(m_model, &tab_tree_model::structure_changed, this, [this] {
		if (m_reopen_action)
			m_reopen_action->setEnabled(m_model->has_closed());
		if (m_undo_delete_action)
			m_undo_delete_action->setEnabled(m_model->can_undo_delete());
		if (m_undo_delete_button && !m_model->can_undo_delete())
			m_undo_delete_button->hide();
	});
	// A node about to be deleted may have a live view, and the model knows
	// nothing about views. Without this the view survived its node: it stayed in
	// the stack showing a page for a tab that no longer existed, stayed in the
	// map under an id nothing could resolve, and -- the part that made it more
	// than a leak -- stopped the live-view cap working, since the cap gives up
	// when it cannot resolve the victim it picked.
	connect(m_model, &tab_tree_model::about_to_remove, this,
	        &main_window::forget_subtree);
	// This signal fires in exactly one case -- a row dragged out of a mirror,
	// whose id was minted in that mirror's namespace. Everything here that is
	// keyed by id has to follow it, or a tab that was open a moment ago is a
	// live view under a name nothing resolves: invisible, uncloseable, and
	// holding a slot against the live-view cap.
	//
	// **An id changes in one further case, and that one must NOT be
	// signalled.** `remint_if_taken` renames a reopened subtree's nodes when
	// a live node has taken their ids -- see its own comment for what it was
	// getting wrong. Rekeying there would be actively harmful: `about_to_remove`
	// already ran `forget_subtree` when the tab closed, so the old id's blob,
	// zoom and loading flag are gone, and the only thing that could be sitting
	// under that name is the state of the LIVE tab which took it. Migrating it
	// would restore one tab's history and form contents into another -- which
	// is the defect the collision caused, reached by a second route.
	connect(m_model, &tab_tree_model::id_changed, this,
	         &main_window::rekey_node_state);
	m_tree->setHeaderHidden(true);
	m_tree->setUniformRowHeights(true);
	// The title takes what is left; the history count takes exactly what it
	// needs. `setStretchLastSection` has to be turned off first or the last
	// section ignores the resize mode and fills the panel, which puts the
	// count against the far edge with a gulf between it and its row.
	m_tree->header()->setStretchLastSection(false);
	m_tree->header()->setSectionResizeMode(tab_tree_model::title_column,
	                                        QHeaderView::Stretch);
	m_tree->header()->setSectionResizeMode(tab_tree_model::history_column,
	                                        QHeaderView::ResizeToContents);
	// The menu lives in the view; these are the only two entries it cannot
	// carry out itself -- opening needs an engine and the stacked widget,
	// suspending needs the state store.
	// Through a lambda rather than the member directly: `open_node` grew a
	// second, defaulted argument, and Qt resolves a pointer-to-member
	// connection on the whole signature -- a default does not make the slot
	// narrower than the signal.
	connect(m_tree, &tab_tree_view::open_requested, this,
	         [this](node *n) { open_node(n); });
	// A page out of an imported history opens *below* the tab it belongs to,
	// which is the sub-tab gesture the whole tree is built around (sec 5.5) --
	// and which leaves the record itself untouched.
	connect(m_tree, &tab_tree_view::history_open_requested, this,
	         [this](node *parent, const QUrl &url) {
		if (parent)
			open_child_tab(parent, url);
	});
	connect(m_tree, &tab_tree_view::navigate_requested, this, [this](node *n) {
		if (!n)
			return;
		// Only a tab that is actually open needs moving. A closed or suspended
		// one has had its stored url updated already and loads from it when it
		// is next activated -- forcing it open here would spend a live-view
		// slot on a tab nobody switched to.
		web_view_backend *v = m_views_by_id.value(n->id, nullptr);
		if (!v)
			return;
		// The same expression open_node uses, so an edited address loads
		// exactly as it would on a fresh open: a magnet or other non-page url
		// opens blank rather than handing itself back to the scheme handler.
		const QUrl target = n->url.isEmpty() ? QUrl()
		                                     : QUrl::fromUserInput(n->url);
		v->load(target.isEmpty() || !renders_as_page(target)
		            ? QUrl(QStringLiteral("about:blank"))
		            : target);
	});
	connect(m_tree, &tab_tree_view::suspend_requested, this, &main_window::suspend_node);
	connect(m_tree, &tab_tree_view::lock_requested, this, &main_window::toggle_lock);
	// The live address, for the same reason Copy Address takes it: handing
	// another application the page somebody came in at, while the window shows
	// the one they are on, is the same wrongness one step further away -- it
	// opens in a different program, where it is harder to notice.
	connect(m_tree, &tab_tree_view::open_externally_requested, this,
	        [this](node *n) {
		const QString address = address_of(n);
		if (!address.isEmpty())
			open_url_externally(QUrl(address));
	});
	m_tree->expandAll();
	connect(m_tree, &QTreeView::activated, this, &main_window::on_tree_activated);
	// A tap is not a double-click, and `activated` is what a double-click emits
	// on this style -- so on the device the tree looked responsive (rows
	// highlighted) and opened nothing. Touch gets `clicked` as well, which is
	// why this connection exists.
	//
	// **It used to exist twice on Android.** A second, `#ifdef`-guarded copy
	// was added on 2026-08-02 for that symptom, and this unconditional one had
	// been here since 2026-07-29 -- so the handler ran twice per tap on the
	// phone and once everywhere else. It was harmless, which is why nothing
	// found it: `open_node` returns the view it already has for a node, so the
	// second call reloaded nothing and only re-ran the idempotent tail.
	//
	// The comment the duplicate carried is the part worth keeping as a
	// warning. It said the connection was "Android only, deliberately", on the
	// grounds that a single click opening a tab on the desktop would change a
	// behaviour nobody asked to change -- and a single click had been opening
	// a tab on the desktop for four days by then. A claim about what a change
	// avoids, written without checking whether the thing it avoids was already
	// true.
	connect(m_tree, &QTreeView::clicked, this, &main_window::on_tree_activated);

	m_stack = new QStackedWidget(this);
	m_placeholder = new QLabel("Select a tab from the tree", this);
	m_placeholder->setObjectName("placeholder");
	m_placeholder->setAlignment(Qt::AlignCenter);
	// **Wrapped, and it is the whole window's minimum width that says why.**
	// An unwrapped QLabel asks for its longest line in one piece, and this one
	// is a page of the stack -- so its request travelled up through the stack
	// and the splitter and became the window's own floor: measured at 353
	// pixels, against a phone that is 360 and a smaller one that is 320. The
	// browser could not lay itself out on a narrow screen because of a
	// sentence telling somebody where the tab list is.
	//
	// The second half is the sentence itself. Unwrapped it is clipped rather
	// than reflowed, which is exactly the failure already recorded for the
	// drawer covering it -- "lress bar." floating beside the tree. A hint
	// nobody can read is not a hint.
	m_placeholder->setWordWrap(true);
	m_stack->addWidget(m_placeholder);

	// Sort and Search filter the *tree*, so they belong above the tree rather
	// than in the toolbar beside Back/Forward/Address -- those act on the page.
	// Putting a control next to what it does not control is a small lie about
	// the layout, and it costs a beat every time to work out which pane the
	// search box searches.
	QWidget *sidebar = new QWidget(this);
	m_sidebar = sidebar;
	QVBoxLayout *side = new QVBoxLayout(sidebar);
	side->setContentsMargins(4, 4, 4, 0);
	side->setSpacing(4);

	m_search = new QLineEdit(sidebar);
	m_search->setPlaceholderText("Search tree");
	// **A placeholder is not a name.** Qt reads a QLineEdit's accessible name
	// from nothing at all -- it has no default -- so this announced as an
	// unnamed edit box, and the placeholder is not part of what a screen
	// reader is handed. Found by counting the population rather than by the
	// check that was meant to cover it: that check names three controls, so
	// it could not fail about a fourth.
	m_search->setAccessibleName("Search tabs");
	m_search->setAccessibleDescription(
	  "Filter the tab tree to rows whose title or address contains this, "
	  "or that carry it as a tag");
	m_search->setToolTip("Title or address, or a tag: \"work\" finds a tab "
	                     "tagged work, \"#wo\" every tag starting wo, \"#\" "
	                     "every tagged tab");
	m_search->setClearButtonEnabled(true);
	connect(m_search, &QLineEdit::textChanged, this, &main_window::on_search_changed);
	side->addWidget(m_search);

	QHBoxLayout *sort_row = new QHBoxLayout;
	sort_row->setContentsMargins(0, 0, 0, 0);
	sort_row->setSpacing(4);
	sort_row->addWidget(new QLabel("Sort:", sidebar));
	m_sort_box = new QComboBox(sidebar);
	// Named for the same reason as the search box above: a QComboBox carries
	// its current item as its value, and nothing says what the choice is
	// about, so it announced as an unnamed combo box holding "Tree order".
	m_sort_box->setAccessibleName("Sort tabs by");
	m_sort_box->addItem("Tree order");
	m_sort_box->addItem("Title A–Z");
	m_sort_box->addItem("Newest");
	m_sort_box->addItem("Recently seen");
	// The flat sort of architecture sec 5.2: "what did I look at yesterday",
	// which the four above cannot answer while the tab sits in a closed
	// folder. Last, so the index saved in view.ini by an older build still
	// names the same choice.
	m_sort_box->addItem("Every tab, recently seen");
	connect(m_sort_box, &QComboBox::currentIndexChanged,
	         this, &main_window::on_sort_mode_changed);
	connect(m_sort_box, &QComboBox::currentIndexChanged,
	         this, &main_window::save_view_soon);
	sort_row->addWidget(m_sort_box, 1);
	// **Make the order on screen the tree's own** (architecture sec 5.2).
	// Sorting is a view and never rewrites the tree; this is the one explicit
	// way to say "keep it like this". Shown only while a sort other than the
	// tree's own is up, since in tree order it would do nothing and in the
	// flat list there are no folders to put anything in order within.
	m_keep_order = new QToolButton(sidebar);
	m_keep_order->setText("Keep");
	m_keep_order->setAccessibleName("Keep this order");
	m_keep_order->setToolTip("Make this the tree's own order. Edit > Undo "
	                         "Reorganize puts the old order back.");
	m_keep_order->hide();
	connect(m_keep_order, &QToolButton::clicked, this, &main_window::keep_sorted_order);
	sort_row->addWidget(m_keep_order);
	side->addLayout(sort_row);

	// **Which kind of tab to show** (architecture sec 5.3): a tree holding
	// hundreds of filed links and a handful of open pages answers "what do I
	// have open" only through this. Applies to the flat list too.
	QHBoxLayout *show_row = new QHBoxLayout;
	show_row->setContentsMargins(0, 0, 0, 0);
	show_row->setSpacing(4);
	show_row->addWidget(new QLabel("Show:", sidebar));
	m_show_box = new QComboBox(sidebar);
	m_show_box->setAccessibleName("Show which tabs");
	m_show_box->addItem("All tabs");
	m_show_box->addItem("Open tabs");
	m_show_box->addItem("Not yet opened");
	// Sec 5.3's "by policy state": the tabs on a site somebody made an
	// exception for, JavaScript blocked among them.
	m_show_box->addItem("Sites with their own settings");
	m_show_box->addItem("Suspended tabs");
	{
		const auto test = [this](const QString &url) {
			return m_policy && m_policy->has_own_rule(QUrl(url).host());
		};
		m_proxy->set_site_test(test);
		m_flat_proxy->set_site_test(test);
		// A rule made or removed while this is shown moves tabs in or out.
		if (m_policy) {
			connect(m_policy, &policy_engine::changed, this, [this] {
				if (m_proxy->shown_kind() != tree_sort_proxy::shown::own_settings)
					return;
				m_proxy->refilter();
				m_flat_proxy->refilter();
			});
		}
	}
	connect(m_show_box, &QComboBox::currentIndexChanged, this, [this](int i) {
		if (i < 0 || i > int(tree_sort_proxy::shown::suspended))
			i = 0;
		const bool filtered = i != 0 ||
		                      (m_search && !m_search->text().trimmed().isEmpty());
		// Held before the filter moves, as the search does, and the same
		// hold: the folds come back only once neither is narrowing the tree.
		if (filtered)
			m_tree->hold_folds_for_search();
		m_proxy->set_shown(static_cast<tree_sort_proxy::shown>(i));
		if (m_flat_proxy)
			m_flat_proxy->set_shown(i);
		update_flat_empty_text();
		if (filtered)
			m_tree->expandAll();
		else
			m_tree->release_folds_after_search();
		refresh_placeholder_text();
	});
	connect(m_show_box, &QComboBox::currentIndexChanged, this, &main_window::save_view_soon);
	show_row->addWidget(m_show_box, 1);
	side->addLayout(show_row);

	side->addWidget(m_tree, 1);
	m_flat = new QListView(sidebar);
	m_flat->setAccessibleName("Every tab");
	m_flat->setAccessibleDescription(
	  "Every tab in the tree, the one seen most recently first; a row opens it");
	m_flat->setModel(m_flat_sort);
	// Blank when a search or a Show choice left nothing; the tree said why
	// and this list beside it did not.
	m_flat_empty = new empty_state(m_flat, this);
	update_flat_empty_text();
	connect(m_model, &tab_tree_model::structure_changed, this,
	        &main_window::update_flat_empty_text);
	connect(m_model, &QAbstractItemModel::modelReset, this,
	        &main_window::update_flat_empty_text);
	m_flat->setEditTriggers(QAbstractItemView::NoEditTriggers);
	m_flat->setUniformItemSizes(true);
	m_flat->hide();
	connect(m_flat, &QListView::activated, this, &main_window::on_flat_activated);
	connect(m_flat, &QListView::clicked, this, &main_window::on_flat_activated);
	// **The tree's row menu, on the row right-clicked here.** Without it a
	// tab found in the list could be opened and nothing else: closing,
	// locking or deleting it meant switching back to the tree to find it
	// again, which is what the list was for. Rows only -- empty space in a
	// list of every tab is no place in the tree to make something.
	m_flat->setContextMenuPolicy(Qt::CustomContextMenu);
	connect(m_flat, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
		const QModelIndex at = m_flat->indexAt(pos);
		if (!at.isValid() || !m_flat_sort || !m_flat_proxy)
			return;
		node *n = m_model->node_for_index(
		  m_flat_proxy->mapToSource(m_flat_sort->mapToSource(at)));
		if (n)
			m_tree->show_menu_for(n, m_flat->viewport()->mapToGlobal(pos));
	});
	side->addWidget(m_flat, 1);

	QSplitter *splitter = new QSplitter(Qt::Horizontal, this);
	m_splitter = splitter;
	splitter->addWidget(sidebar);
	splitter->addWidget(m_stack);
	splitter->setStretchFactor(0, 0);
	splitter->setStretchFactor(1, 1);
	splitter->setSizes({280, 900});
	outer->addWidget(splitter, 1);   // takes all the leftover height

	// --- Status bar ------------------------------------------------------
	m_status = new QStatusBar(this);
	m_clock.start();
	// **One connection rather than a stamp at every `showMessage`.** What
	// `on_load_finished` needs to know is whether what is on the bar arrived
	// after the load it is about to complain about began, and every writer --
	// including any added later -- goes through this signal.
	connect(m_status, &QStatusBar::messageChanged, this,
	        [this](const QString &text) {
		m_status_at = text.isEmpty() ? 0 : m_clock.elapsed();
	});
	// **First, not last.** This is the idle placeholder, so everything that
	// follows must be able to replace it -- and it used to be posted at the
	// end of the constructor, after the store guards below had already said
	// their piece. `keep_or_disown` writes a permanent line saying a file
	// could not be read and will not be written to, and "Ready" wiped it
	// every time, so the one guard that existed reported to nobody. Measured
	// in `test_rotation` against a damaged zoom.json: the bar read "Ready".
	m_status->showMessage("Ready");
	m_page_note = true;

	// **Loaded here rather than with the other stores at the top, because the
	// guard has something to say and needs somewhere to say it.** Nothing
	// between the two points touches this store, and `keep_or_disown` writes
	// to the status bar -- which did not exist yet where this used to be, so
	// the one reader who could act on the warning would never have seen it.
	m_extractors_path = QDir(QStandardPaths::writableLocation(
	                              QStandardPaths::AppDataLocation))
	                         .filePath("extractors.json");
	keep_or_disown(m_extractors.load(m_extractors_path), &m_extractors_path,
	                "The saved extractors");
	// Finished downloads survive a restart: the manager saves the terminal rows
	// itself whenever they change, and this reads last time's back in.
	//
	// **The path is given to the manager only if the read succeeded**, which
	// is the order that matters rather than a tidier one. The manager writes
	// this file by itself on the next finish, so a file it could not read
	// would be replaced by whatever this session happens to have -- losing
	// the rows it could not read rather than leaving them alone. With no path
	// it does not write at all, which is what `keep_or_disown` promises the
	// person in as many words.
	QString dl_history = QDir(QStandardPaths::writableLocation(
	                              QStandardPaths::AppDataLocation))
	                         .filePath("download-history.json");
	if (keep_or_disown(m_downloads->load_history(dl_history), &dl_history,
	                    "The download history"))
		m_downloads->set_history_path(dl_history);
	// What Find Media looked up, kept across a restart. The same guard: a
	// file that could not be read is left alone rather than written over.
	m_lookups_path = QDir(QStandardPaths::writableLocation(
	                          QStandardPaths::AppDataLocation))
	                     .filePath("media-lookups.json");
	keep_or_disown(m_lookups.load(m_lookups_path, QDateTime::currentDateTimeUtc()),
	               &m_lookups_path, "The media lookups");
	// Per-tab zoom, read back so a page a person zoomed is zoomed again. Loaded
	// before any tab opens, so `apply_zoom` sees last time's value.
	//
	// Same guard, and this store needed it most: `save_zoom` writes the whole
	// map every time, so one unreadable zoom.json plus one Ctrl+= is every
	// remembered zoom gone. `keep_or_disown` clears the path, and `save_zoom`
	// treats an empty path as nothing to write rather than as a failure.
	m_zoom_path = QDir(QStandardPaths::writableLocation(
	                       QStandardPaths::AppDataLocation))
	                  .filePath("zoom.json");
	bool zoom_read = false;
	if (QFile zf(m_zoom_path); zf.open(QIODevice::ReadOnly))
		m_zoom = zoom_store::from_json(zf.readAll(), &zoom_read);
	keep_or_disown(zoom_read, &m_zoom_path, "The remembered zoom levels");
	m_tab_counts = new QLabel(this);
	// Named so a driver can read the live-view count without scanning every
	// label for one whose text happens to match a pattern.
	m_tab_counts->setObjectName("tab_counts");
	m_tab_counts->setToolTip("Tabs with a running page behind them, and how many "
	                          "are kept before the least recently used is put to "
	                          "sleep. Settings > Tabs > Tabs kept loaded changes the limit.");

	// **Only on screen while something is loading.** A progress bar that is
	// always there, empty, is a permanent claim that something is happening;
	// one that appears is the only thing on the status bar that moves, which
	// is what makes it readable out of the corner of an eye.
	m_progress = new QProgressBar(this);
	m_progress->setObjectName("load_progress");
	m_progress->setRange(0, 100);
	m_progress->setTextVisible(false);
	m_progress->setMaximumWidth(120);
	m_progress->setMaximumHeight(12);
	m_progress->hide();
	// **Lit while anything is waiting to reach disk, and while nothing can.**
	// See the note on `m_save_hint`. Pressing it writes everything now, which
	// is the useful thing to be able to do when it is lit for the second
	// reason and will not go out on its own.
	m_save_hint = new QToolButton(this);
	m_save_hint->setObjectName("save_hint");
	m_save_hint->setAutoRaise(true);
	m_save_hint->hide();
	connect(m_save_hint, &QToolButton::clicked, this, [this] {
		if (!save_everything())
			m_status->showMessage(
			  QString("Could not write the tab tree to %1")
			    .arg(m_tree_path.isEmpty() ? QStringLiteral("(no file)")
			                                : m_tree_path), 8000);
		refresh_save_hint();
	});
	m_status->addPermanentWidget(m_save_hint);
	// **Undo, beside the sentence that says what went.** Offered for a few
	// seconds after a delete, the way a phone's own apps do it -- and on a
	// phone it is the way to undo at all, with no keyboard for Ctrl+Z.
	m_undo_delete_button = new QToolButton(this);
	m_undo_delete_button->setObjectName("undo_delete");
	m_undo_delete_button->setText("Undo");
	m_undo_delete_button->setAutoRaise(true);
	m_undo_delete_button->hide();
	connect(m_undo_delete_button, &QToolButton::clicked, this,
	        &main_window::undo_delete);
	m_undo_delete_timer = new QTimer(this);
	m_undo_delete_timer->setSingleShot(true);
	m_undo_delete_timer->setInterval(10000);
	connect(m_undo_delete_timer, &QTimer::timeout,
	        m_undo_delete_button, &QWidget::hide);
	m_status->addPermanentWidget(m_undo_delete_button);
	// **The AI work, while there is any**: the 2026-09-01 "tiny display",
	// opening the panel with everything about it (#ai-jobs).
	m_ai_jobs = new ai_job_queue(this);
	m_ai_jobs_button = new QToolButton(this);
	m_ai_jobs_button->setObjectName("ai_jobs_button");
	m_ai_jobs_button->setAutoRaise(true);
	m_ai_jobs_button->setToolTip("AI work in progress: its log, Stop, Kill and the load knob");
	m_ai_jobs_button->hide();
	connect(m_ai_jobs_button, &QToolButton::clicked, this, &main_window::open_ai_jobs);
	connect(m_ai_jobs, &ai_job_queue::changed, this, &main_window::refresh_ai_jobs_button);
	m_status->addPermanentWidget(m_ai_jobs_button);
	m_status->addPermanentWidget(m_progress);
	m_status->addPermanentWidget(m_tab_counts);
	m_find = new find_bar(this);
	outer->addWidget(m_find);
	connect(m_find, &find_bar::search, this,
	         [this](const QString &t, bool forward, bool fresh, bool cs) {
		if (web_view_backend *v = current_view())
			v->find_text(t, forward, fresh, cs);
	});
	connect(m_find, &find_bar::dismissed, this, [this] {
		// Clearing the term is what drops the engine's highlight. Hiding the
		// bar alone would leave the page marked up with a search nothing on
		// screen still refers to.
		if (web_view_backend *v = current_view())
			v->find_text(QString(), true, true, false);
		m_find->hide();
		if (web_view_backend *v = current_view())
			v->widget()->setFocus();
	});

	outer->addWidget(m_status);

	setWindowTitle("Hydra");

#ifdef Q_OS_ANDROID
	// **The Back button, which nothing was answering.** Qt's default for an
	// unhandled `Qt::Key_Back` is to finish the activity, so Back closed the
	// browser from anywhere -- including with a menu open, which is how it was
	// reported: menus that could not be dismissed without losing the app.
	//
	// On the application rather than on this window, because a popup takes the
	// keyboard grab while it is up and a filter installed here would never see
	// the one press that matters most.
	qApp->installEventFilter(this);
#endif
	resize(1180, 760);
#ifdef Q_OS_ANDROID
	// Nothing text-shaped gets focus at startup. Qt gives it to the first
	// focusable widget, which here is the address bar, and on a phone that
	// raises the soft keyboard over half the window before the user has asked
	// for anything -- seen on the device the moment the drawer worked.
	m_stack->setFocus(Qt::OtherFocusReason);

	// **A url handed to us by another application**, which until the manifest
	// grew a `VIEW` filter could not happen: hydra could not be opened from a
	// link anywhere else on the phone, could not be offered as a browser, and
	// the address bar was its only way in.
	//
	// Polled rather than delivered, and on activation rather than once. Qt's
	// activity is `singleTop`, so a request arriving while this is already
	// running comes as `onNewIntent` and Qt makes it the current intent --
	// which a poll on becoming active sees and an intent listener would need
	// private Qt API to hear. The take is destructive on the Java side, so
	// coming back to an already-open browser does not reopen the page it was
	// handed an hour ago.
	connect(qApp, &QGuiApplication::applicationStateChanged, this,
	         [this](Qt::ApplicationState state) {
		if (state == Qt::ApplicationActive)
			open_handed_url();
	});
	// The launch case, after the constructor has finished building the window
	// it is going to open a tab in.
	QTimer::singleShot(0, this, [this] { open_handed_url(); });
#endif

	// Realize this window with the visual the web engine needs, *before* it is
	// ever shown.
	//
	// The first web view added to a top-level that is already on screen makes
	// Qt recreate that window's native handle, and X then unmaps and remaps it:
	// measured at 30 fps, the whole browser window vanishes and the desktop
	// shows through for about a third of a second on the first tab open.
	// Building a view here and dropping it again forces the same handle to be
	// created up front, where there is nothing on screen to lose.
	//
	// Done through the factory rather than by naming an engine, so the seam
	// holds -- a backend with no such requirement simply pays a cheap create
	// and destroy (sec 19.2).
	if (m_factory) {
		web_view_backend *warm = m_factory->create_view(this);
		m_stack->addWidget(warm->widget());
		// Loading is what does it, not creating: the engine instantiates its
		// render widget on the first load, and *that* is what forces the
		// window to be rebuilt. A blank load is enough.
		warm->load(QUrl("about:blank"));
		winId();
		QWidget *w = warm->widget();
		m_stack->removeWidget(w);
		delete w;                           // the backend is parented to it
	}

	update_status();
	// Last, because it reads the stacked widget: called from the toolbar
	// builder it would find no stack and give up, and nothing else would ask
	// again until a page opened -- which left the three buttons enabled over an
	// empty window, the exact state this exists to prevent.
	page_changed();
	// Messenger read with its window closed, when chosen
	// (#site-app-background): after the first window is up and its tabs have
	// started, so Facebook's page is not what the start waits on.
	QTimer::singleShot(10000, this, &main_window::apply_messenger_background);
	// Whether sites may be woken by their servers (#web-push), off unless chosen.
	if (m_factory)
		m_factory->set_push_enabled(settings_store::push_messages());
}

QMenuBar *main_window::build_menu_bar() {
	// **Arranged the way desktop applications settled on between about 1995 and
	// 2010**, because that is the arrangement people already know: File, Edit,
	// View, Go, Tools, Help, in that order; the destructive and the rare below
	// the common; Quit last in File and About last in Help; related items in
	// separator-delimited groups of a few rather than one long list.
	//
	// The list this replaces had grown by appending. Tools held twenty items in
	// the order they were built -- Downloads, then an AI parser, then a video
	// capture, then Settings, then KeePassXC, then two importers with a sync
	// toggle wedged between them and an "open in another app" in the middle of
	// the pair. There was no Edit menu at all, so Undo lived at the bottom of
	// Tools and rename and delete lived nowhere. Nothing was wrong with any one
	// addition; the order was simply nobody's decision.
	QMenuBar *menu = new QMenuBar(this);
	// Keep the bar inside the window; this is an X11-only app and a platform
	// menu bar would detach it from a widget we lay out ourselves.
	menu->setNativeMenuBar(false);

	// ---- File: make things, bring things in, write things out, leave --------
	QMenu *file_menu = menu->addMenu("&File");
	QAction *new_tab_act = file_menu->addAction("New &Tab", QKeySequence::AddTab,
	                                            this, &main_window::new_tab);
	new_tab_act->setStatusTip("Add an empty tab under the selected folder");
	QAction *new_folder_act =
	    file_menu->addAction("New &Folder", QKeySequence("Ctrl+Shift+N"), this,
	                          &main_window::new_folder);
	new_folder_act->setStatusTip("Add a folder under the selection");

	// Close the current tab, the browser-standard Ctrl+W. Distinct from the
	// tree's Delete: that removes the selected rows, folders and all, and
	// Undo Delete puts them back; this closes the single tab being viewed,
	// and Reopen Closed Tab brings it back. Neither asks unless Settings says
	// to. Greyed when no page is showing.
	m_close_tab_action = file_menu->addAction("&Close Tab",
	                                          QKeySequence("Ctrl+W"), this,
	                                          &main_window::close_current_tab);
	m_close_tab_action->setStatusTip("Close the tab you are viewing (Reopen Closed Tab brings it back)");
	m_close_tab_action->setEnabled(false);
	file_menu->addSeparator();

	QAction *loc_act = file_menu->addAction("Open &Location…",
	                                         QKeySequence("Ctrl+L"), this, [this] {
		if (m_address) {
			m_address->setFocus(Qt::ShortcutFocusReason);
			m_address->selectAll();
		}
	});
	loc_act->setStatusTip("Type an address");
	QAction *ext = file_menu->addAction("Open in &Another App…", this, [this] {
		if (web_view_backend *v = current_view())
			open_url_externally(v->url());
		else
			m_status->showMessage("No page is open.", 5000);
	});
	ext->setStatusTip("Hand this address to another application — on a phone "
	                   "that is how audio keeps playing with the screen off");

	// Greyed rather than absent when there is no page, and on a backend that
	// cannot print. Android's WebView prints through the system PrintManager,
	// whose dialog also saves a PDF; it was not wired to it until 2026-10-29,
	// and this entry was greyed there until then.
	m_print_action = file_menu->addAction("&Print…", QKeySequence::Print, this,
	                                       [this] {
		if (web_view_backend *v = current_view())
			v->print();
	});
	m_print_action->setStatusTip("Print this page");
	m_print_action->setEnabled(false);

	// A copy of the page to the downloads folder, not a chooser: the save
	// is a download like any other (see the backend), so it goes where
	// downloads go. Greyed where the backend cannot save, as Print is.
	m_save_page_action = file_menu->addAction("Sa&ve Page",
	                                          QKeySequence("Ctrl+Shift+S"),
	                                          this, &main_window::save_page);
	m_save_page_action->setStatusTip("Save a copy of this page to your "
	                                 "downloads folder");
	m_save_page_action->setEnabled(false);
	file_menu->addSeparator();

	// Both importers together, which is the one thing the flat list made
	// impossible: they were separated by an unrelated action and a sync toggle.
#ifndef HYDRA_WITHOUT_MIRROR
	QMenu *import_menu = file_menu->addMenu("&Import");
	QAction *imp = import_menu->addAction("Tabs from &Firefox", this,
	                                       [this] { import_firefox_tabs(); });
	imp->setStatusTip("Read the tabs Firefox has open and show them in a folder "
	                   "of their own");
	QAction *impc = import_menu->addAction("Tabs from &Chromium", this,
	                                        [this] { import_chromium_tabs(); });
	impc->setStatusTip("Replay Chromium's session log and show the tabs it "
	                    "leaves open");
#ifdef Q_OS_ANDROID
	// **Absent on a phone** (holder, 2026-12-14: "Follow chromium tabs
	// doesn't work on mobile"; #android-features). Both read the other
	// browser's own files, and Android keeps an app's files to that app:
	// Chrome's tabs are in its private directory, which no other app may
	// open. They said "No ... profile found" every time.
	import_menu->menuAction()->setVisible(false);
#endif
#endif  // HYDRA_WITHOUT_MIRROR

	QAction *save_act = file_menu->addAction("&Save Tree", QKeySequence::Save,
	                                         this, &main_window::flush_tree);
	save_act->setStatusTip("Write the canonical tree file now");
	file_menu->addSeparator();
	// **`QKeySequence::Quit` is empty on this platform**, so this read as
	// though it bound a shortcut and bound nothing: measured, the action came
	// out with `shortcut=""` and the menu showed no accelerator. Qt defines
	// `Quit` and `Preferences` for macOS only; on X11 and Wayland they resolve
	// to an empty sequence, silently, and nothing about the call says so.
	//
	// Named explicitly, because Ctrl+Q is what every desktop here uses to
	// leave an application and the menu item is literally Quit.
	QAction *quit_act = file_menu->addAction("&Quit", QKeySequence("Ctrl+Q"),
	                                         this, &QWidget::close);
	quit_act->setStatusTip("Suspend live tabs, save, and exit");

	// ---- Edit: the menu this application did not have -----------------------
	//
	// Undo first, which is where three decades of software has put it. It was at
	// the bottom of Tools, below four AI actions, under a name that only made
	// sense if you already knew what had happened.
	QMenu *edit_menu = menu->addMenu("&Edit");
	// Ctrl+Shift+Z rather than Ctrl+Z, so this never steals undo from a focused
	// text field in the page or the address bar.
	m_undo_action = edit_menu->addAction("&Undo Reorganize",
	                                      QKeySequence("Ctrl+Shift+Z"), this,
	                                      &main_window::undo_reorganize);
	m_undo_action->setEnabled(false);
	m_undo_action->setStatusTip("Put the tree back the way it was before the "
	                             "last accepted reorganization");
	// **Undo the last delete, whole.** Deleting no longer asks by default
	// (holder, 2026-11-03), so this is what makes a slip cheap: one step puts
	// back everything that delete took, where it was. Ctrl+Z, but only while
	// the tree has the focus -- the action lives on the tree with a
	// widget-scoped shortcut, so a page's text field and the address bar
	// keep their own undo, which is the reason Undo Reorganize is on
	// Ctrl+Shift+Z.
	m_undo_delete_action = edit_menu->addAction("U&ndo Delete", this,
	                                             &main_window::undo_delete);
	m_undo_delete_action->setShortcut(QKeySequence::Undo);
	m_undo_delete_action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
	// Added to the tree where the tree is made, which is after this menu.
	m_undo_delete_action->setEnabled(false);
	m_undo_delete_action->setStatusTip("Put back what the last delete in the "
	                                    "tree took, where it was");
	// Reopen the last deleted tab or folder, one at a time and from further
	// back than the last delete: the safety net every browser binds to
	// Ctrl+Shift+T, grouped with Undo as the other way back from a change you
	// did not mean.
	m_reopen_action = edit_menu->addAction("Reopen Closed &Tab",
	                                        QKeySequence("Ctrl+Shift+T"), this,
	                                        [this] {
		if (node *n = m_model->reopen_closed())
			m_tree->show_node(n);
	});
	m_reopen_action->setEnabled(false);
	m_reopen_action->setStatusTip("Bring back the most recently deleted tab or "
	                               "folder");

	// The full list behind Ctrl+Shift+T: pick a specific one, not only the
	// last. Rebuilt each time it opens, because the set changes as tabs are
	// closed and reopened -- a standing copy would be a second thing to keep
	// in step with the model. Newest-first, the order the model counts in.
	QMenu *recent = edit_menu->addMenu("R&ecently Closed");
	recent->setObjectName("recently_closed_menu");
	connect(recent, &QMenu::aboutToShow, this, [this, recent] {
		recent->clear();
		const int n = m_model ? m_model->closed_count() : 0;
		if (n == 0) {
			// A disabled line rather than an empty menu, so the entry never
			// opens onto nothing and reads as broken.
			QAction *none = recent->addAction("Nothing closed yet");
			none->setEnabled(false);
			return;
		}
		for (int i = 0; i < n; ++i) {
			const QString t = m_model->closed_title(i);
			QAction *a = recent->addAction(
			  t.isEmpty() ? QStringLiteral("(untitled)") : t);
			connect(a, &QAction::triggered, this, [this, i] {
				if (node *reopened = m_model->reopen_closed_at(i))
					m_tree->show_node(reopened);
			});
		}
	});
	edit_menu->addSeparator();

	// **The address it is showing, not the address it was opened at.** A
	// node's `url` is where the tab was filed and does not follow a
	// navigation -- the title does, which is the dual meaning recorded in
	// `project.md` and the tab lock's pin lives in the same field, so the
	// field itself is not this action's to change. Nothing stops it *reading*
	// the better source: for a row whose view is live, what the person is
	// looking at is the view's own url, and copying anything else hands them
	// the page they started from while the address bar beside it shows the one
	// they are on.
	//
	// A suspended or unopened row has no view, and there the stored url is not
	// a stale answer but the only one there is.
	QAction *copy_addr = edit_menu->addAction("&Copy Address",
	                                           QKeySequence("Ctrl+Shift+C"), this,
	                                           [this] {
		const QString address = address_of(selected_node());
		if (!address.isEmpty())
			QGuiApplication::clipboard()->setText(address);
	});
	copy_addr->setStatusTip("Copy the selected tab's address");
	QAction *dup_act = edit_menu->addAction("Dup&licate", this, [this] {
		// The whole selection, as the tip says -- this copied only the current
		// row while several were highlighted, the same gap Delete had.
		m_tree->duplicate_selection();
	});
	dup_act->setStatusTip("Make a copy of the selection beside it");
	edit_menu->addSeparator();

	QAction *ren_act = edit_menu->addAction("&Rename…", QKeySequence(Qt::Key_F2),
	                                         this, [this] {
		if (node *n = selected_node())
			m_tree->edit_properties(n);
	});
	ren_act->setStatusTip("Edit the selection's title, address and notes");
	// **Through the tree's own question**, which is the same one its context
	// menu puts. This called `remove_node` directly, and that function deletes
	// the whole subtree -- its comment says "the caller is responsible for
	// having asked first" -- so a selected folder and every tab inside it went
	// without a word, from a menu entry that also owns the Delete key. The
	// only undo in this window is for Reorganize.
	//
	// The tree view's `keyPressEvent` declines to bind Delete itself, so this
	// is the one place the key deletes. It asked first until 2026-11-03; it
	// asks now only when Settings says to, because Undo Delete puts back
	// whatever a stray key took (holder's word).
	QAction *del_act = edit_menu->addAction("&Delete", QKeySequence::Delete, this,
	                                         [this] {
		// The whole selection, not just the current row: the tree is
		// ExtendedSelection and this action's tip has always promised "the
		// selection", while it deleted one node and left the rest highlighted.
		m_tree->confirm_and_remove_selection();
	});
	del_act->setStatusTip("Remove the selection and everything inside it");
	// **Greyed with nothing selected** (update_selection_actions).
	m_selection_actions = { copy_addr, dup_act, ren_act, del_act };
	update_selection_actions();
	edit_menu->addSeparator();
	// **Ctrl+F searches the page**, which is what it does in every browser and
	// therefore what somebody arrives already expecting. The tree filter had it
	// and moves to Ctrl+Shift+F; that was a decision to ask about rather than
	// take, because it is a binding somebody was using daily.
	//
	// Only one action may hold a QKeySequence. Two is an ambiguous overload,
	// and Qt then fires neither of them reliably -- so this was briefly broken
	// for the tree filter as well as for itself.
	//
	// The mnemonic is on Page, because Find in Tree already has the F.
	QAction *page_find_act = edit_menu->addAction("Find on &Page",
	                                               QKeySequence::Find,
	                                               this, &main_window::open_find);
	page_find_act->setStatusTip("Search the page in front of you");
	edit_menu->addSeparator();

	QAction *all_act = edit_menu->addAction("Select &All", QKeySequence::SelectAll,
	                                         this, [this] { m_tree->selectAll(); });
	all_act->setStatusTip("Select every visible row");
	QAction *find_act = edit_menu->addAction("&Find in Tree…",
	                                          QKeySequence("Ctrl+Shift+F"), this,
	                                          [this] {
		if (m_search) {
			m_search->setFocus(Qt::ShortcutFocusReason);
			m_search->selectAll();
		}
	});
	find_act->setStatusTip("Filter the tree by title or address");

	// ---- View ---------------------------------------------------------------
	QMenu *view_menu = menu->addMenu("&View");
	QMenu *sort_menu = view_menu->addMenu("&Sort By");
	// The sort actions drive the toolbar combo rather than the proxy directly,
	// so the two controls cannot drift out of sync.
	static const char *sort_names[] = { "&Tree Order", "Title &A–Z",
		                                  "&Newest", "&Recently Seen" };
	QActionGroup *sort_group = new QActionGroup(this);
	for (int i = 0; i < 4; ++i) {
		QAction *a = sort_menu->addAction(sort_names[i]);
		a->setCheckable(true);
		a->setChecked(i == 0);
		sort_group->addAction(a);
		connect(a, &QAction::triggered, this, [this, i] { m_sort_box->setCurrentIndex(i); });
	}
	view_menu->addSeparator();
	// **The same action, not a second one.** A menu entry that toggled the
	// tree independently would be two consumers of one piece of state, which
	// is the shape `set_drawer_open` already carries a note about. One
	// QAction on both the toolbar and the menu cannot disagree with itself.
	if (m_drawer_action)
		view_menu->addAction(m_drawer_action);
	view_menu->addSeparator();
	view_menu->addAction("&Expand All", this, [this] { m_tree->expandAll(); });
	view_menu->addAction("&Collapse All", this, [this] { m_tree->collapseAll(); });
	view_menu->addSeparator();
	// Full screen last in View, which is where it has been since this menu had
	// a Toolbars submenu above it.
	// Page zoom. **A ladder rather than a multiplier**, because repeated
	// multiplication lands on levels nobody chose -- 1.331 -- and the way back
	// to 100% then depends on how you got there. These are the steps every
	// browser uses, and Actual Size is an absolute rather than an undo.
	view_menu->addSeparator();
	QAction *zin  = view_menu->addAction("Zoom &In", QKeySequence::ZoomIn, this,
	                                      [this] { step_zoom(+1); });
	QAction *zout = view_menu->addAction("Zoom &Out", QKeySequence::ZoomOut, this,
	                                      [this] { step_zoom(-1); });
	QAction *zoff = view_menu->addAction("&Actual Size", QKeySequence("Ctrl+0"),
	                                      this, [this] { step_zoom(0); });
	zin->setStatusTip("Make this page larger");
	zout->setStatusTip("Make this page smaller");
	zoff->setStatusTip("Back to 100%");

	// Reader mode beside the zoom, which sets its text size.
	m_reader_action = view_menu->addAction("&Reader View", QKeySequence("Ctrl+Alt+R"),
	                                        this, &main_window::toggle_reader);
	m_reader_action->setCheckable(true);
	m_reader_action->setStatusTip("Show only this page's article, in plain readable type");
	m_reader_action->setEnabled(false);

	m_mute_action = view_menu->addAction("&Mute Tab", QKeySequence("Ctrl+M"),
	                                      this, &main_window::toggle_mute);
	m_mute_action->setCheckable(true);
	m_mute_action->setStatusTip("Silence this tab's audio");
	m_mute_action->setEnabled(false);

	view_menu->addSeparator();

	m_kiosk_action = view_menu->addAction("&Kiosk Mode", QKeySequence(Qt::Key_F11),
	                                       this, &main_window::toggle_kiosk);
	m_kiosk_action->setCheckable(true);
	refresh_kiosk_tip();

	view_menu->addSeparator();
	// **A sub-tab, not a window or a pane**, which costs nothing here because
	// `view-source` is already a scheme `renders_as_page` accepts, so the
	// source is an ordinary tab and inherits suspend, restore, find-on-page and
	// the rest without any of them being told about it. Filing it under the
	// page it belongs to is what the tree is for: the alternative, a second
	// window, is the thing sec 5.5 exists to avoid.
	// **So&urce, not &Source.** `&Sort By` already holds Alt+S in this menu, and
	// two items sharing a mnemonic means the first press selects rather than
	// activates and the second cycles -- which reads as a menu entry that does
	// not work. `try_menus` caught it; nothing about the code says it.
	// Alt+U also agrees with the Ctrl+U accelerator, so the letter is the same
	// one either way in.
	m_source_action = view_menu->addAction("View Page So&urce",
	                                        QKeySequence("Ctrl+U"), this,
	                                        [this] { view_page_source(); });
	m_source_action->setStatusTip("Open this page's HTML as a sub-tab");
	m_source_action->setEnabled(false);

	// **Request desktop site**, which is the only thing that opens a site that
	// refuses phones outright. `teams.microsoft.com` is the measured case: it
	// redirects a mobile user agent to `/v2/unsupported-browser#isMobile=true`
	// server-side, and Chrome on Android gets the same page, so nothing about
	// looking more like a browser helps.
	//
	// Checkable and per tab, because it is a deliberate lie told for one page
	// rather than a claim about the machine -- and it reads its state back from
	// the view, so a tab that never had it set shows it off.
	//
	// Shown everywhere, enabled where it means something: on the desktop the
	// backend answers false and ignores it, and an entry that silently does
	// nothing is worse than one that is not there. `refresh_page_actions`
	// disables it when the current backend does not implement it.
	m_desktop_site_action = view_menu->addAction("Request &Desktop Site");
	m_desktop_site_action->setCheckable(true);
	m_desktop_site_action->setStatusTip(
	  "Ask this tab's pages to treat it as a desktop browser, and reload");
	connect(m_desktop_site_action, &QAction::triggered, this, [this](bool on) {
		if (web_view_backend *v = current_view())
			v->set_desktop_site(on);
	});

	// ---- Go -----------------------------------------------------------------
	QMenu *go_menu = menu->addMenu("&Go");
	// **Created here and lent to the toolbar, rather than made twice.** These
	// were three separate QActions wired to the same three slots, which meant
	// two enabled states per command: greying the toolbar's Back would have
	// left the menu's Back on, offering a route to the same nothing. The menu
	// bar is built before the toolbar, so this is where they come from.
	m_back_action = go_menu->addAction("&Back", QKeySequence::Back, this,
	                                    &main_window::go_back);
	m_fwd_action  = go_menu->addAction("&Forward", QKeySequence::Forward, this,
	                                    &main_window::go_forward);
	go_menu->addSeparator();
	m_reload_action = go_menu->addAction("&Reload", QKeySequence::Refresh, this,
	                                      &main_window::reload_page);
	// A reload that fetches everything fresh, past the cache -- Ctrl+Shift+R
	// everywhere. On a backend that cannot bypass its cache this still
	// reloads (see the seam), so it is enabled whenever there is a page.
	m_hard_reload_action = go_menu->addAction("Reload &Ignoring Cache",
	                                          QKeySequence("Ctrl+Shift+R"),
	                                          this,
	                                          &main_window::reload_ignoring_cache);
	m_hard_reload_action->setStatusTip("Reload and fetch everything fresh, "
	                                   "past the cache");
	m_hard_reload_action->setEnabled(false);
	go_menu->addSeparator();
	// **Flip between open tabs from the page**, with no trip to the tree and
	// while the keyboard is in the web view -- Ctrl+PageDown / Ctrl+PageUp, as
	// every browser binds them. They step the open tabs in tree order and wrap;
	// a suspended tab counts and open_node restores it on arrival.
	go_menu->addAction("&Next Tab", QKeySequence(Qt::CTRL | Qt::Key_PageDown),
	                    this, [this] { activate_adjacent_tab(true); })
	    ->setStatusTip("Show the next open tab");
	go_menu->addAction("&Previous Tab", QKeySequence(Qt::CTRL | Qt::Key_PageUp),
	                    this, [this] { activate_adjacent_tab(false); })
	    ->setStatusTip("Show the previous open tab");

	// ---- Tools: grouped, with Settings last ---------------------------------
	//
	// Settings at the bottom under a separator is the strongest convention this
	// menu has, and it was fourth from the top between a video capture and an
	// AI parser.
	QMenu *tools_menu = menu->addMenu("&Tools");
	QAction *dl = tools_menu->addAction("&Downloads…", QKeySequence("Ctrl+J"),
	                                     this, &main_window::open_downloads);
	dl->setStatusTip("Show transfers in progress and finished");
#ifndef Q_OS_ANDROID
	// **Not on Android yet.** There the native WebView is shown whenever its
	// placeholder widget counts as visible, and the site app's page is shown
	// off screen while it works -- so on a phone it would appear over the
	// browser. A hidden-page holder for Android is that phase's first step
	// (project.md, *Site apps*).
	QAction *msgr = tools_menu->addAction("M&essenger…", this, &main_window::open_messenger);
	msgr->setStatusTip("Your Messenger conversations, without Facebook's page");
	QAction *feed = tools_menu->addAction("Faceboo&k Feed…", this, &main_window::open_feed);
	feed->setStatusTip("Facebook's feed, newest first and without ads, without Facebook's page");
#endif
	// The notification filter's viewer and rules (project.md,
	// #notification-filter): on the phone the listener keeps its history,
	// on a desktop phone dumps kept with `hydra --sort-notifications --keep`.
	QAction *notes = tools_menu->addAction("&Notifications…", this, &main_window::open_notifications);
	notes->setStatusTip("Search the notifications kept, mark them, and edit the rules that sort them");
	tools_menu->addSeparator();

	QMenu *media_menu = tools_menu->addMenu("&Media");
	QAction *find = media_menu->addAction("&Find Media on This Page…", this,
	                                       &main_window::open_media);
	find->setStatusTip("List what this page plays, looked up with yt-dlp");
	QAction *readings = media_menu->addAction("Recent &Readings…", this,
	                                          &main_window::open_readings);
	readings->setStatusTip("What each video looked up was read as, and why");
	m_capture_action = media_menu->addAction("&Capture Playing Video", this,
	                                          &main_window::toggle_capture);
	m_capture_action->setCheckable(true);
	m_capture_action->setStatusTip("Record what this page plays, for sites where "
	                                "no stream URL can be found");
	media_menu->addSeparator();
	QAction *learn = media_menu->addAction("&Learn This Site…", this,
	                                        &main_window::learn_this_site);
	learn->setStatusTip("Ask for a parser that finds this site's stream, and "
	                     "check it against what the page really requested");

	// Everything KeePassXC in one place, in the order a person meets it: pair,
	// use, unpair.
	QMenu *pw_menu = tools_menu->addMenu("&Passwords");
#ifdef Q_OS_ANDROID
	// Absent on a phone, as the toolbar key is. Every entry in it was greyed
	// there, with the reason in a status tip that Android never shows.
	pw_menu->menuAction()->setVisible(false);
#endif
	QAction *kp = pw_menu->addAction("&Connect to KeePassXC…", this,
	                                  &main_window::toggle_password_manager);
	kp->setStatusTip(keepass_bridge::supported()
	                     ? QStringLiteral("Pair with a running KeePassXC for autofill")
	                     : keepass_bridge::unavailable_reason());
	kp->setEnabled(keepass_bridge::supported());
	m_keepass_action = kp;
	// **What state it is in, each time the menu opens.** The entry read
	// "Connect to KeePassXC" whatever had happened, and the only sign of a
	// pairing was a status line gone in six seconds: the holder connected,
	// 2026-11-12, and could not tell. Asked when the menu opens, so it is
	// never a copy of the state from when the menu was built.
	connect(pw_menu, &QMenu::aboutToShow, this, &main_window::refresh_keepass_menu);
	// Generating is triggered from here rather than from the page. A page could
	// be given a way to ask, and then a page could ask unprompted -- and a
	// browser that hands out passwords because a script requested one is a
	// browser with a new attack surface for no benefit. The shell asks, and the
	// injected script puts the answer in the field that wanted it.
	//
	// **KeePassXC answers with a window of its own, not with a password.**
	// From 2.7 its generator opens on its side and the reply comes only once
	// somebody presses Apply Password there (measured against 2.7.10 in the
	// hull rig, where nothing came back until the rig pressed it). So the
	// status bar says where the next step is, or the menu reads as having
	// done nothing. Said BEFORE asking, so a refusal -- which the controller
	// reports at once, through the status bar too -- replaces it rather than
	// being replaced by it.
	QAction *kpg = pw_menu->addAction("&Generate Password", this, [this] {
		if (autofill_controller *af = current_autofill()) {
			m_status->showMessage("Choose a password in KeePassXC's generator "
			                      "and press Apply Password there.", 15000);
			m_autofill_asked = af;
			af->request_generated_password(af->page_origin());
		}
	});
	kpg->setStatusTip("Ask KeePassXC for a password and put it in this page's "
	                   "new-password field");
	kpg->setEnabled(keepass_bridge::supported());
	pw_menu->addSeparator();
	// A pairing that is kept between runs has to be removable between runs, and
	// from here rather than from a keyring editor. It is the user's record of
	// having let this program at their vault; storing it silently and offering
	// no way back would be the wrong half of the feature to build.
	QAction *kpf = pw_menu->addAction("&Forget Pairing", this,
	                                   &main_window::forget_keepass_pairing);
	// **Nothing asked of the keyring here.** Both questions -- is there a
	// keyring, is a pairing kept in it -- are blocking calls on the session
	// bus, and with no Secret Service running the bus first tries to start
	// one: on a fresh profile the window took 23 s to appear (2026-12-11,
	// a new user's first start). The menu asks when it opens
	// (refresh_keepass_menu), which is when the answer is read.
	kpf->setStatusTip(QStringLiteral("Remove the stored pairing; KeePassXC will ask "
	                                 "again next time"));
	kpf->setEnabled(keepass_bridge::supported());
	m_keepass_forget = kpf;
	// And the keyring asked once now, off this thread, so the menu's first
	// opening finds the answer kept rather than waiting on the bus itself.
	// A second asker waits for this one (the answer is a function-local
	// static, whose initialisation C++ makes thread-safe).
	QThreadPool::globalInstance()->start([] { credential_store::available(); });

#ifndef HYDRA_WITHOUT_MIRROR
	// The two mirrors together. They are the same feature twice and were four
	// items apart, so turning both on meant finding the second one by reading.
	QMenu *follow_menu = tools_menu->addMenu("Follow Other &Browsers");
#ifdef Q_OS_ANDROID
	// Absent on a phone, for the reason Import is (#android-features).
	follow_menu->menuAction()->setVisible(false);
#endif
	// Off unless asked for. Reading another program's files on a schedule is
	// not something to start doing because the feature exists, and the label
	// says what it costs rather than only what it gives.
	QAction *sync = follow_menu->addAction("Keep &Firefox Tabs in Sync");
	sync->setCheckable(true);
	// **The interval is read from the constant rather than restated.** Both
	// tips said "every 15 seconds" and Chromium's has polled at 5 s since the
	// interval was measured -- so the sentence a person reads while deciding
	// whether to turn it on was wrong, and wrong in the same breath as
	// claiming to be "the fresher of the two", which cannot both hold if both
	// say 15. A number in prose beside a number in code drifts the moment one
	// of them is right; composing it is the only version that cannot.
	sync->setStatusTip(
	  QString("Re-read Firefox's session every %1 seconds while it is running")
	    .arg(session_mirror::k_default_interval_ms / 1000));
	connect(sync, &QAction::toggled, this, [this, sync](bool on) {
		if (!on) {
			m_fx_mirror->stop();
			m_status->showMessage("No longer following Firefox.", 5000);
			return;
		}
		const QString path = session_import::firefox_session_path(
		  session_import::firefox_profile());
		if (path.isEmpty()) {
			// Not ticked when nothing is followed: the mark said "following"
			// with nothing behind it (2026-12-14, found on a phone).
			const QSignalBlocker quiet(sync);
			sync->setChecked(false);
			m_status->showMessage("No Firefox session file to follow.", 8000);
			return;
		}
		m_fx_mirror->start("firefox", path);
	});
	QAction *syncc = follow_menu->addAction("Keep &Chromium Tabs in Sync");
	syncc->setCheckable(true);
	syncc->setStatusTip(
	  QString("Re-read Chromium's session every %1 seconds; it flushes about "
	           "every 2.5 seconds, so this is the fresher of the two")
	    .arg(session_mirror::k_chromium_interval_ms / 1000));
	connect(syncc, &QAction::toggled, this, [this, syncc](bool on) {
		if (!on) {
			m_cr_mirror->stop();
			m_status->showMessage("No longer following Chromium.", 5000);
			return;
		}
		const QString path = session_import::chromium_session_path(
		  session_import::chromium_profile());
		if (path.isEmpty()) {
			const QSignalBlocker quiet(syncc);
			syncc->setChecked(false);
			m_status->showMessage("No Chromium session file to follow.", 8000);
			return;
		}
		// Chromium's session flushes about every 2.5 s, six times more often
		// than Firefox's timer assumed. Measured at 1.3 ms per read of a real
		// 2.2 MB file, so following it more closely costs nothing worth
		// counting -- see the constant's own note.
		m_cr_mirror->start("chromium", path,
		                    session_mirror::k_chromium_interval_ms);
	});

#endif  // HYDRA_WITHOUT_MIRROR

	tools_menu->addSeparator();
	QAction *reorg = tools_menu->addAction("&Reorganize Tree with AI…", this,
	                                        &main_window::open_reorganizer);
	reorg->setStatusTip("Propose a new tree layout; nothing changes until you accept");
	QAction *eva = tools_menu->addAction("Evolve Ad &Filters…", this,
	                                      &main_window::open_filter_evolution);
	eva->setStatusTip("Propose filter rules for ads that slipped through here");
	QAction *zap = tools_menu->addAction("&Zap an Element…", this,
	                                      &main_window::start_element_picker);
	zap->setStatusTip("Click a leaked ad; Escape cancels");
	m_banners_action = tools_menu->addAction("&Cookie Banners We Missed…", this,
	                                          &main_window::open_site_rules);
	m_banners_action->setStatusTip(
	    "Teach a rule from a consent banner nothing matched");
	// **The signal had no listener anywhere in the tree.** The blocker records
	// a banner it could not answer, keeps it in a bounded list, and emits --
	// and the only way anybody learned of it was to open this menu and look.
	// Of the three review loops here this is the one whose evidence *is* the
	// proposal, so an item waiting in it is a rule almost written.
	//
	// A count in the entry's own text, which is what `Media (%1)` and the
	// capture entry already do, rather than anything that interrupts: nothing
	// here is urgent, and a person who never opens Tools is not being asked to
	// care.
	// The badge is refreshed by `wire_consent`'s per-view handler, which
	// records the finding into the aggregator and then updates the count.
	refresh_banner_affordance();

	// **"Something got through here", by name, where somebody can find it.**
	//
	// It has been on the toolbar since it existed, and on a desktop that is
	// enough: hover it and the tooltip says what it is. A phone has no hover, so
	// on the handset it was an unlabelled icon between two other unlabelled
	// icons, and the tooltip -- the only thing that ever said what it does --
	// was unreachable.
	//
	// Reported in the plainest way there is: asked to press it, the answer came
	// back "i don't know where something got through here button is". The button
	// was two taps away the whole time and might as well not have existed.
	//
	// The same QAction as the toolbar's, so there is one enabled state and one
	// command; the menu entry carries the tooltip's words as its label, which is
	// what somebody is looking for when they go hunting.
	m_annoyed_menu_action =
	  tools_menu->addAction("Something Got Through &Here…", this,
	                         [this] { report_annoyance(); });
	m_annoyed_menu_action->setStatusTip(
	  "Record what this page was doing, and pick a tool if one fits");

	tools_menu->addSeparator();
	tools_menu->addAction("S&ite Controls…", this, &main_window::open_site_controls);
	// `QKeySequence::Preferences` is the same macOS-only case as `Quit`
	// above -- measured empty here. Ctrl+comma is the convention this
	// borrows, and nothing else in the window takes it.
	QAction *prefs = tools_menu->addAction("&Settings…", QKeySequence("Ctrl+,"),
	                                        this, &main_window::open_settings);
	prefs->setStatusTip("Player, download folder and BitTorrent options");

	// ---- Help ---------------------------------------------------------------
	QMenu *help_menu = menu->addMenu("&Help");
	help_menu->addAction("&Keyboard Shortcuts", this, &main_window::show_shortcuts)
	  ->setStatusTip("Every key this window answers to, by menu");
	help_menu->addAction("&About", this, &main_window::on_about);

	return menu;
}

// A page asking to fill the screen, granted through the same stage kiosk mode
// uses. One mechanism rather than two: the stage already reparents a view into
// a frameless fullscreen top-level and puts it back afterwards, and a second
// way of doing that would be a second set of bugs.
//
// **The preset is not the kiosk one, though.** Kiosk is a presentation *policy*
// -- it can reload on an idle timer and on a dead renderer, both aimed at an
// unattended screen. Applied to somebody watching a video those are wrong in
// the same way: the page reloads underneath them and playback restarts. So the
// config here is the saved one with exactly those two disabled, and the home
// set to the page being watched rather than a kiosk target.
void main_window::present_fullscreen(web_view_backend *view, bool on) {
	if (!view)
		return;
#ifndef Q_OS_ANDROID
	// **On the desktop, in this window** (#page-fullscreen-in-place). The
	// kiosk stage below moved the page into a window of its own, and moving
	// a live Chromium view between windows is what Qt WebEngine handles
	// worst: the holder's video drew wrongly, and after an Alt+Tab the stage
	// came back over the screen with the keys nowhere, so the browser had to
	// be killed (2026-12-11). Browsers make their own window fullscreen and
	// hide their chrome; so does this. Android keeps the stage, measured on
	// the handset.
	if (!on) {
		if (m_fs_in_place && view == m_fs_view)
			leave_page_fullscreen(false);
		return;
	}
	if (view != current_view() || m_fs_in_place || (m_kiosk && m_kiosk->active()))
		return;
	enter_page_fullscreen(view);
	return;
#endif
	if (!on) {
		// **Keyed on which view the stage holds, never on `current_view()`.**
		// Entering removes the view from the stack, so while the stage is up
		// `current_view()` does not return it -- and the first version tested
		// exactly that, so a page asking to leave fullscreen was not recognised
		// as the presenting one and the stage stayed up. With F11 bound to a
		// window that is hidden, that left no way out at all.
		if (m_kiosk && m_kiosk->active() && m_kiosk->view() == view)
			toggle_kiosk();          // shares the `left` handler, so one path back
		return;
	}
	if (view != current_view())
		return;                       // only the visible tab may take the screen
	if (m_kiosk && m_kiosk->active())
		return;                       // already presenting; nothing to change

	m_page_fullscreen = true;
	toggle_kiosk();
	if (!m_kiosk || !m_kiosk->active()) {
		// Presentation refused. Tell the page rather than leaving it laid out
		// for a screen it never got.
		m_page_fullscreen = false;
		view->exit_fullscreen();
	}
}

void main_window::enter_page_fullscreen(web_view_backend *view) {
	m_page_fullscreen = true;
	m_fs_in_place = true;
	m_fs_view = view;
	m_fs_state = windowState();
	m_fs_hidden.clear();
	m_fs_margins.clear();
	// Up from the page to the window: at each level, every visible sibling
	// goes (the tree, the toolbars, the menu and status bars, a find bar),
	// and the layout's margins with them.
	for (QWidget *a = view->widget(); a && a != this; a = a->parentWidget()) {
		QWidget *p = a->parentWidget();
		if (!p)
			break;
		for (QObject *o : p->children()) {
			auto *s = qobject_cast<QWidget *>(o);
			if (s && s != a && !s->isWindow() && s->isVisible()) {
				s->hide();
				m_fs_hidden << s;
			}
		}
		if (QLayout *l = p->layout()) {
			m_fs_margins.append({ l, l->contentsMargins() });
			l->setContentsMargins(0, 0, 0, 0);
		}
	}
	showFullScreen();
	view->widget()->setFocus(Qt::OtherFocusReason);
	m_kiosk_action->setChecked(true);
	// On the application, for the way out: a key goes to the page first,
	// and a page that kept Esc would leave nobody a way out.
	qApp->installEventFilter(this);
}

void main_window::leave_page_fullscreen(bool tell_page) {
	if (!m_fs_in_place)
		return;
	m_fs_in_place = false;
	m_page_fullscreen = false;
#ifndef Q_OS_ANDROID
	qApp->removeEventFilter(this);   // Android's stays, for Back
#endif
	for (const auto &m : std::as_const(m_fs_margins))
		if (m.first)
			m.first->setContentsMargins(m.second);
	for (const QPointer<QWidget> &w : std::as_const(m_fs_hidden))
		if (w)
			w->show();
	m_fs_hidden.clear();
	m_fs_margins.clear();
	setWindowState(m_fs_state);
	m_kiosk_action->setChecked(false);
	// Esc or F, or anything else that ended it here: a page never told
	// keeps its fullscreen layout and its own control stops working.
	if (tell_page && m_fs_view)
		m_fs_view->exit_fullscreen();
	if (m_fs_view)
		m_fs_view->widget()->setFocus(Qt::OtherFocusReason);
	m_fs_view = nullptr;
}

void main_window::reload_ignoring_cache() {
	if (web_view_backend *v = current_view())
		v->reload_bypass_cache();
}

void main_window::close_current_tab() {
	web_view_backend *v = current_view();
	if (!v)
		return;
	const QString id = m_views_by_id.key(v);
	node *n = id.isEmpty() ? nullptr : m_model->node_by_id(id);
	// current_view() is a page, so its node is never a folder; the guard says
	// so rather than relying on it.
	if (!n || n->is_folder())
		return;
	// Remembered, so Reopen Closed Tab brings it back -- which is why this asks
	// nothing where the tree's Delete does: one tab, never a folder, and
	// recoverable. The row beside it comes up, the same as Delete.
	note_page_after_delete({ n });
	m_model->remove_node(n, /*remember=*/true);
	open_page_after_delete();
}

// **Closing the tab in front of you brings up the row beside it**, as a tab
// strip does, rather than the empty page. The holder's word, 2026-11-05, on a
// phone, where the tree is shut and the empty page is a dead end; this used to
// land there on purpose. Beside means the rows as shown, which is what
// `page_beside` walks, so an unopened neighbour is opened as well. Asked before
// the rows go and acted on after, since afterwards there is nothing to ask.
void main_window::note_page_after_delete(const QList<node *> &going) {
	m_page_after_delete.clear();
	web_view_backend *v = current_view();
	node *shown = v ? m_model->node_by_id(m_views_by_id.key(v)) : nullptr;
	for (node *n = shown; n; n = n->parent) {
		if (going.contains(n)) {
			if (node *next = m_tree->page_beside(going))
				m_page_after_delete = next->id;
			return;
		}
	}
}

void main_window::open_page_after_delete() {
	const QString id = std::exchange(m_page_after_delete, QString());
	if (node *n = id.isEmpty() ? nullptr : m_model->node_by_id(id))
		open_node(n);
}

void main_window::save_page() {
	if (web_view_backend *v = current_view())
		v->save_page();
}

void main_window::toggle_mute() {
	if (web_view_backend *v = current_view())
		v->set_muted(!v->is_muted());
	// Refresh the checkmark from the view's own state, here and on every tab
	// switch, so it is always this tab's answer rather than the last one's.
	update_navigation();
}

void main_window::toggle_kiosk() {
	if (m_fs_in_place) {
		leave_page_fullscreen(true);
		return;
	}
	if (!m_kiosk) {
		m_kiosk = new kiosk_controller(this);
		// Forgetting between kiosk sessions is profile-wide work, and the
		// factory is what owns the profile. Without this the controller can
		// only warn that it was asked to forget and had nothing to ask.
		m_kiosk->set_view_factory(m_factory);
		// Coming back from kiosk: put the view on screen again and resync the
		// menu check, which also covers Esc exiting without going through here.
		connect(m_kiosk, &kiosk_controller::session_forgotten, this,
		         &main_window::forget_shell_caches);
		connect(m_kiosk, &kiosk_controller::left, this, [this] {
			// **Not `m_kiosk->view()`, which is already null here.** `exit()`
			// clears its view before emitting this, so asking the controller
			// what came back always answered nothing and the whole restore
			// below was skipped: the widget never became a stack page again,
			// and the page was never told its fullscreen had ended. That is
			// the shape of all three symptoms -- a view the stack cannot find
			// so the shown tab and the selected row disagree, a page still
			// laid out for a screen it no longer has, and `requestFullscreen`
			// doing nothing because the page thinks it is already there.
			//
			// So the shell remembers what it handed over. It is the only side
			// that still knows.
			web_view_backend *back = m_kiosk_view;
			m_kiosk_view = nullptr;
			if (back) {
				// **addWidget, not the setParent() `exit()` already did.**
				// Re-parenting to a QStackedWidget makes a widget its child
				// and not one of its pages, so `currentWidget()` can never
				// return it and `current_view()` cannot see it.
				m_stack->addWidget(back->widget());
				// Esc, or anything else that ended the presentation. A page
				// that asked for fullscreen and was never told it ended keeps
				// its fullscreen layout and its own control stops working.
				if (m_page_fullscreen)
					back->exit_fullscreen();
			}
			m_page_fullscreen = false;
			m_kiosk_action->setChecked(false);
			show();
			// The view that came back, not `current_view()` -- that reads the
			// stack's current widget, so asking it here sets the current widget
			// to itself and changes nothing.
			if (back)
				m_stack->setCurrentWidget(back->widget());
			else if (web_view_backend *v = current_view())
				m_stack->setCurrentWidget(v->widget());
			sync_page_context();
			update_navigation();
			update_status();
		});
	}

	if (m_kiosk->active()) {
		m_kiosk->exit();
		return;
	}

	web_view_backend *v = current_view();
	if (!v) {
		m_status->showMessage("Kiosk mode needs an open tab", 4000);
		m_kiosk_action->setChecked(false);
		return;
	}

	// Saved settings, not the controller's compiled-in defaults: this is the
	// whole difference between the kiosk page existing and mattering.
	kiosk_config c = settings_store::kiosk();
	if (m_page_fullscreen) {
		// **A page may not borrow the lockdown.** `allow_escape=false` is a
		// deliberate choice for an unattended screen somebody set up; applied
		// to a website that asked for the screen it means the site decides you
		// cannot leave, which is not a thing a page is allowed to decide. The
		// two reloads are off for the same reason as below -- a video should
		// not restart underneath whoever is watching it.
		c.allow_escape = true;
		// F as well, as in mplayer and most players -- a page's fullscreen
		// only, never a kiosk somebody set up, where F is a letter.
		c.exit_on_f = true;
		// The pointer the page's own: a player hides it itself, and hidden
		// for good it made a stage Alt+Tabbed back to look like it had
		// taken the input (2026-12-11, the holder had to kill the browser).
		c.hide_cursor = false;
		c.watchdog = false;
		c.idle_reset_seconds = 0;
		// **Nor the forgetting.** Clearing between sessions is a decision
		// about an unattended screen somebody set up, and it deletes the
		// cookies and logins of whoever set it up. A video going fullscreen
		// is not consent to be signed out of every site -- and this route is
		// the same controller, so without this line the kiosk leak fix
		// becomes a data-loss bug for anyone who turned it on.
		c.clear_between_sessions = false;
	}
	// A configured home wins, because someone who set one meant it for exactly
	// this. With none, the tab you were on is the sensible thing to show and is
	// what it has always done.
	if (!c.home.isValid() || c.home.toString().isEmpty())
		c.home = v->url();
	m_kiosk->set_config(c);

	// **The placeholder in front first, then the page out.** Taking the
	// current page out of the stack makes the stack show another, so another
	// tab's page was shown, and hidden again a moment later when the window
	// went: on Android its WebView put up and taken down behind a video going
	// fullscreen (hydra.view trace, emulator, 2026-12-12), and a page shown
	// is a page whose paused media may play again.
	m_stack->setCurrentWidget(m_placeholder);
	m_stack->removeWidget(v->widget());   // the controller takes it from here
	m_kiosk_view = v;                      // the only record of what to restore
	if (m_kiosk->enter(v, m_stack)) {
		m_kiosk_action->setChecked(true);
		hide();                            // the stage is its own fullscreen window
	} else {
		m_stack->addWidget(v->widget());
		m_stack->setCurrentWidget(v->widget());
		m_kiosk_action->setChecked(false);
	}
}

void main_window::open_reorganizer() {
	// Which backend, and whether one is allowed at all, is a single global
	// setting resolved in one place (sec 9.1). The dialog still gates an external
	// provider behind review-before-send either way.
	QString why;
	ai_provider *chosen = choose_ai(&why);
	if (!chosen) {
		m_status->showMessage(why, 8000);
		return;
	}

	// sec 9.4: snapshot before applying, so any accepted change is one keystroke
	// to revert. Structure only -- payloads follow ids and are never touched.
	tree_snapshot before = m_model->take_snapshot();
	reorganize_dialog dlg(m_model, chosen, this);
	if (dlg.exec() == QDialog::Accepted) {
		// Which folders the model invented, so Undo can delete those by name
		// instead of deleting everything the snapshot does not recognise --
		// which is also a folder the person made while the undo was waiting.
		before.invented_folders = dlg.invented_folders();
		m_undo = before;
		m_undo_action->setEnabled(true);
		// **The folders it invented, not the whole tree.** Expanding
		// everything did show the result, and took every fold the person had
		// made with it. `invented_folders` is already the exact set worth
		// looking at -- it is computed here for Undo -- so revealing those
		// and the folders above them answers "what did it just do" without
		// answering "what did you have closed".
		m_tree->reveal_ids(before.invented_folders);
		mark_dirty();
	}
}

void main_window::on_media_found(const QString &site_host, int count) {
	Q_UNUSED(count)
	refresh_media_affordance(site_host);
}

// **Also called from `page_changed` now, which is what makes the affordance
// follow the tab.** That reaches here before any detection has happened, and
// it is safe because `page_changed` returns early until `m_stack` exists --
// built after both `m_media` and `m_media_action`. Moving that construction
// earlier would turn this into a crash rather than a wrong badge, so the
// dependency is written down rather than left to be rediscovered.
void main_window::refresh_media_affordance(const QString &site_host) {
	web_view_backend *v = current_view();
	if (!v || v->url().host() != site_host)
		return;   // detection on a background tab; don't retitle this one

	// **The MSE half of the same switch, which the detector's fix did not
	// reach.** Auto-detect media says "turning it off empties the media badge
	// here", and the badge has two sources: the detector's URL-shaped finds and
	// the sec 11.6 tap. The detector refuses to record for a site whose setting
	// is off, so `found` is already zero -- and `playing` came from the tap,
	// which has no policy at all, so the badge went on saying "Media (playing)"
	// for a site whose watching had been turned off.
	//
	// **Asked here rather than in the tap, because only here is the host
	// right.** The tap is keyed by the hostname each reporting *frame* claims,
	// which on a page whose player is a third-party iframe is not the site the
	// setting belongs to -- and it is a page-supplied string besides. This
	// function has the first-party host of the view in front of somebody, which
	// is what the setting is about.
	if (m_policy &&
	    !m_policy->is_allowed(policy::feature::media_detect, site_host)) {
		// Dropped as well as hidden. Hiding alone is the shape the detector's
		// own comment refuses: it would leave the record standing and merely
		// decline to mention it, which looks like privacy and is bookkeeping.
		//
		// Only under this name. A record filed by an iframe under its own
		// hostname is not reachable from here, and pretending otherwise would
		// be worse than the limit: see project.md, which says what closing that
		// would take.
		if (m_mse)
			m_mse->clear_site(site_host);
		m_media_action->setVisible(false);
		return;
	}

	const int  found   = m_media->count_for(site_host);
	const bool playing = m_mse && m_mse->active_for(site_host);
	m_media_action->setVisible(found > 0 || playing);

	if (found > 0) {
		m_media_action->setText(QString("Media (%1)").arg(found));
		m_media_action->setToolTip("Watch or download media on this page");
		return;
	}

	// The sec 11.6 case: the page is demonstrably playing, and watching request
	// URLs found nothing. Saying so is worth more than an empty badge, which
	// on such a site is simply a lie.
	qint64 buffered = 0;
	QString mime;
	for (const mse_stream &s : m_mse->streams_for(site_host)) {
		buffered += s.bytes;
		if (mime.isEmpty())
			mime = s.mime;
	}
	m_media_action->setText("Media (playing)");
	// **Names the button, not the menu path.** Clicking this badge is how
	// somebody gets here, and the dialog it opens looks the page up by
	// itself -- so sending them back out to Tools > Media > Find Media on
	// This Page described the long way round to a thing one click away.
	m_media_action->setToolTip(
	  QString("This page is playing video (%1 buffered, %2), but no stream "
	           "URL was detected — open this to look the page up.")
	      .arg(QLocale().formattedDataSize(buffered), mime));
}

void main_window::open_media() {
	if (!current_view()) {
		// The odd one out: every other action needing a page says so, and this
		// returned in silence. Hard to reach, since the Media button is hidden
		// until something is detected -- but "the button did nothing" is the
		// worst thing a button can do, and the difference is one line.
		m_status->showMessage("Open a page first — there is no media without "
		                       "one.", 5000);
		return;
	}
	// **Non-modal, and one of it.** It used to run with `exec()`, which held
	// the whole window until it closed, for no reason anybody recorded; the
	// holder asked 2026-10-25 why it was modal. Open now, it stays beside the
	// browser and follows the tab in front of you (`bind_media_ui`), which
	// was the holder's choice of the three. Asked for again while open, it is
	// brought forward rather than doubled.
	if (m_media_ui) {
		m_media_bound.clear();
		bind_media_ui();
		m_media_ui->raise();
		m_media_ui->activateWindow();
		return;
	}
	auto *dlg = new media_dialog(m_media, m_players, m_downloads, m_local_proxy,
	                             m_mse, m_assembly, this);
	m_media_ui = dlg;
	// Gone when closed by any route -- Close, Escape, Record's own accept --
	// since `done()` hides a dialog and does not delete it.
	connect(dlg, &QDialog::finished, dlg, &QObject::deleteLater);
	// **The resolver is the shell's, so the dialog asks and this answers**,
	// and answers into the dialog that stays open: the rows arrive through
	// the detector, and what was said through `set_lookup_note`. Asked of
	// the page in front of you at the moment Refresh is pressed, which is
	// the page the dialog is showing.
	connect(dlg, &media_dialog::refresh_requested, this, [this] {
		web_view_backend *v = current_view();
		if (!v)
			return;
		apply_extractor(v->url().host(), v->url());
		look_up_media(true);
	});
	connect(dlg, &media_dialog::capture_requested, this, [this] {
		// Queued: the dialog is closing itself, and starting a capture reloads
		// the page -- not something to do from inside its own close.
		QTimer::singleShot(0, this, [this] {
			if (m_capture_url.isEmpty())
				toggle_capture();
		});
	});
	m_media_bound.clear();
	bind_media_ui();
	dlg->show();
}

// **Find Media, pointed at the page in front of you.** Run when it opens,
// and again whenever that page changes -- another tab, or this tab going
// somewhere else -- while it is open. A page it is already showing is left
// alone, because rebuilding the list folds every group back up.
void main_window::bind_media_ui() {
	if (!m_media_ui)
		return;
	web_view_backend *v = current_view();
	if (!v) {
		// The last tab closed under it: there is no page left to list.
		m_media_ui->close();
		return;
	}
	QString node_id;
	for (auto it = m_views_by_id.cbegin(); it != m_views_by_id.cend(); ++it)
		if (it.value() == v) { node_id = it.key(); break; }
	const QString bound = node_id + QLatin1Char(' ') + v->url().toString();
	if (bound == m_media_bound)
		return;
	m_media_bound = bound;

	// Anything this site has been taught (sec 11.5) runs before the list is built,
	// so a learned stream appears beside whatever detection found on its own.
	apply_extractor(v->url().host(), v->url());

	// **This page's looked-up rows, and no other page's.** The list is kept
	// per site, so what a lookup on another video of this site left there is
	// taken away here, and this page's cached answer, where it has one, put
	// in its place.
	{
		const media_lookup *e = m_lookups.find(v->url(), QDateTime::currentDateTimeUtc());
		m_media->replace_vouched(v->url().host(),
		                         e && e->st == media_lookup::state::done ? e->rows
		                                                                 : QList<media_item>());
	}

	m_media_ui->set_page_title(v->page_title());
	m_media_ui->set_site(v->url().host(), node_id, page_context(v));
	// Looked up as it opens, from the cache where the answer is still good.
	look_up_media(false);
}

void main_window::report_annoyance() {
	web_view_backend *v = current_view();
	if (!v) {
		m_status->showMessage("Open a page first — there is nothing to report "
		                       "about an empty tab.", 5000);
		return;
	}
	const QUrl page = v->url();
	const QString host = page.host();
	if (host.isEmpty()) {
		m_status->showMessage("This page has no site to file against.", 5000);
		return;
	}

	// **The page is asked first whether an ad is on screen**, because
	// everything else this files is about what the browser did, and for a
	// pre-roll from the site's own host that can all be clean while the ad
	// plays. Asked in an isolated world, so the page cannot see the question.
	// The answer arrives asynchronously; the report is filed for the page the
	// button was pressed on even if the tab changes meanwhile, and a view
	// closed first takes the question with it, which files nothing -- the
	// page the complaint was about is gone.
	QPointer<web_view_backend> asked(v);
	// In every frame: the ad itself is usually inside one of its own.
	v->run_probe_in_frames(ad_probe::source(),
	    [this, asked, page](const QList<web_view_backend::frame_answer> &answers) {
		if (!asked)
			return;
		ad_probe::findings found;
		for (const web_view_backend::frame_answer &a : answers) {
			ad_probe::findings f;
			if (ad_probe::parse(a.answer, &f))
				ad_probe::add(&found, f, a.url.host(), a.main);
		}
		// **And what the page itself can see of this browser**, asked in its
		// own world because that is where the patches are. Added after the
		// YouTube wall of 2026-10-25, which no session here reproduced: the
		// person's own session is where it shows, and this is how a report
		// filed there says what the site could have noticed.
		asked->run_page_probe(ad_probe::tells_source(),
		    [this, asked, page, found](const QString &tells) {
			if (!asked)
				return;
			file_annoyance(asked, page, found, ad_probe::parse_tells(tells));
		});
	});
}

void main_window::file_annoyance(web_view_backend *view, const QUrl &page,
                                  const ad_probe::findings &found,
                                  const QStringList &tells) {
	const QString host = page.host();

	// **Nothing is captured here that was not already being collected.**
	// `filter_signals` accumulates the ad-shaped requests and the full corpus
	// as a side effect of the interceptor; this takes a copy of them at the
	// moment the button was pressed. That is the whole trick -- the report is a
	// marker on existing evidence, so filing one costs a click and no memory.
	annoyance_report r;
	r.when     = QDateTime::currentDateTime();
	r.host     = host;
	r.page     = page.toString();
	if (m_signals) {
		r.capabilities = m_signals->capabilities_for(host);
		r.patches = m_signals->scriptlets_for(host);
		r.suspects = m_signals->suspects_for(host);
		// `observed_for`, not `count_for`: the latter counts *suspects*, so
		// using it here made the dialog say "N requests seen, N of them
		// ad-shaped" for every page. Caught by pointing the driver at a real
		// site, where both numbers came back 0 while every check passed.
		r.observed = m_signals->observed_for(host).size();
	}
	// The one thing that was not already being collected: what the page
	// showed at the moment of the complaint. Kept with the site's signals as
	// well, so the filter dialog the report can open sends it to the model.
	r.detected = ad_probe::describe(found);
	// What sat at the centre when no cover was found -- for a report filed
	// over a cover this missed, kept out of `describe`, whose emptiness the
	// investigation reads as a clean page (#cover-probe).
	if (found.covers.isEmpty() && !found.centre.isEmpty())
		r.detected << "centre: on top in the middle of the window, " + found.centre;
	r.tells    = tells;
	if (m_signals)
		r.refused = m_signals->refused_for(host);
	if (m_signals)
		m_signals->note_detected(host, r.detected);

	// Filed *before* the dialog, deliberately. Somebody who presses this and
	// then closes the window has still told us something, and losing that
	// because they did not pick one of three tools would make the button a
	// worse version of the tools it is meant to feed.
	if (m_annoyances) {
		m_annoyances->add(r);
		// Through `saved_or_said` like every other store here: a report filed
		// against a site is the corpus a rule gets simulated against later, so
		// one that never reached the disk is worth a sentence rather than a
		// dropped return.
		if (!m_annoyances_path.isEmpty())
			saved_or_said(m_annoyances->save(m_annoyances_path),
			               "the annoyance report");
	}

	// **Non-modal**, so it can stay beside the page while the AI works on it.
	// Deleted on close, which takes its investigation and the tab's trial
	// rules with it.
	auto *dlg = new annoyed_dialog(r, this);
	dlg->setAttribute(Qt::WA_DeleteOnClose);
	dlg->setModal(false);
	{
		QString why;
		ai_provider *ai = choose_ai(&why);
		QString reason;
		if (!ai)
			dlg->set_ai(false, why);
		else if (!ai->ready(&reason))
			dlg->set_ai(false, reason);
		else
			dlg->set_ai(true, provider_note(ai,
			  "Each turn sends the page address, what the page showed, what "
			  "its patches did and the rules being tried."));
	}

	QPointer<web_view_backend> from(view);
	connect(dlg, &annoyed_dialog::chose, this,
	         [this, host, page, from](annoyed_dialog::action chose) {
		if (m_annoyances) {
			m_annoyances->set_outcome(host, annoyed_dialog::name_of(chose));
			if (!m_annoyances_path.isEmpty())
				saved_or_said(m_annoyances->save(m_annoyances_path),
				               "what you chose about this report");
		}
		switch (chose) {
		case annoyed_dialog::action::zap:     start_element_picker();   break;
		case annoyed_dialog::action::evolve:  open_filter_evolution();  break;
		case annoyed_dialog::action::consent: open_site_rules();        break;
		case annoyed_dialog::action::unwall: {
			// Under the page it was pressed on, as a link opened from it.
			const QUrl to = annoyed_dialog::unwall_url(page);
			node *n = from ? m_model->node_by_id(m_views_by_id.key(from)) : nullptr;
			if (to.isValid() && !(n && open_child_tab(n, to)))
				open_url(to);
			break;
		}
		case annoyed_dialog::action::recorded:
			m_status->showMessage(
			    QString("Recorded. %1 report%2 filed against %3.")
			        .arg(m_annoyances ? m_annoyances->count_for(host) : 0)
			        .arg((m_annoyances && m_annoyances->count_for(host) == 1)
			                 ? "" : "s")
			        .arg(host), 6000);
			break;
		}
	});

	investigation_evidence ev;
	ev.host     = host;
	ev.page     = page.toString();
	ev.detected = r.detected;
	ev.patches  = r.patches;
	ev.suspects = r.suspects;
	if (m_signals)
		ev.observed = m_signals->observed_for(host);
	dlg->set_load(settings_store::ai_load());
	connect(dlg, &annoyed_dialog::load_changed, this, &main_window::apply_ai_load);
	QPointer<web_view_backend> tab(view);
	connect(dlg, &annoyed_dialog::ai_start_requested, this,
	         [this, dlg, tab, ev] { start_investigation(dlg, tab, ev); });
	dlg->offer_cover(ad_probe::cover_rules(found, host));
	connect(dlg, &annoyed_dialog::cover_requested, this,
	         [this, dlg, tab, host](const QStringList &rules) {
		remove_cover(dlg, tab, host, rules);
	});
	dlg->show();
}

// **One investigation at a time**, because the request filter holds one trial
// and a person can answer one window's questions. Starting a second stops the
// first, whose window says so.
void main_window::start_investigation(annoyed_dialog *dlg,
                                      web_view_backend *view,
                                      const investigation_evidence &ev) {
	if (m_investigation && m_investigation->running())
		m_investigation->kill();
	if (!view) {
		dlg->log_line("error", "The tab this was about has been closed.");
		dlg->ai_finished(false, QStringLiteral("the tab is gone"), {});
		return;
	}
	QString why;
	ai_provider *ai = choose_ai(&why);
	if (!ai) {
		dlg->log_line("error", why);
		dlg->ai_finished(false, why, {});
		return;
	}
	// A run before this one in the same window gives way to it, trial and
	// all.
	delete dlg->findChild<investigation *>();
	delete dlg->findChild<tab_investigation *>();

	auto *hands = new tab_investigation(view, m_filter, ev.host, dlg);
	// Its own provider, gone with the run: an investigation goes on for
	// minutes, beside whatever else is asking the model.
	ai_provider *own = own_ai(ai, dlg);
	auto *inv   = new investigation(own, hands, ev, dlg);
	if (own != ai)
		own->setParent(inv);
	inv->set_load(settings_store::ai_load());
	m_investigation = inv;
	m_investigation_window = dlg;
	QPointer<annoyed_dialog> win(dlg);
	hands->set_asker([win](const QString &kind, const QString &question,
	                       std::function<void(const QString &)> done) {
		if (win)
			win->ask(kind, question, std::move(done));
		else
			done(QStringLiteral("nobody to ask"));
	});
	connect(inv, &investigation::logged, dlg, &annoyed_dialog::log_line);
	connect(inv, &investigation::expecting, dlg, &annoyed_dialog::expecting);
	connect(inv, &investigation::finished, dlg,
	         [dlg, inv](bool solved, const QString &summary) {
		dlg->ai_finished(solved, summary, inv->trial_rules());
	});
	connect(dlg, &annoyed_dialog::ai_stop_requested, inv, &investigation::stop);
	connect(dlg, &annoyed_dialog::ai_kill_requested, inv, &investigation::kill);
	wire_trial_ending(dlg, hands);
	// Received by the run, as Keep is (`wire_trial_ending`): with the window
	// as receiver every Work On It Again added one, and a second run's
	// question started the picker twice.
	connect(dlg, &annoyed_dialog::point_requested, hands, [this, view, dlg] {
		// **The picker works on the tab in front, so this one is brought
		// there.** It said to switch back and then began picking anyway, on
		// whichever tab was in front -- and the view was a raw pointer, so a
		// tab closed meanwhile would have been used after it was gone. Looked
		// up by its node first: a view no longer in the tree is not asked.
		const QString id = m_views_by_id.key(view);
		node *n = id.isEmpty() ? nullptr : m_model->node_by_id(id);
		if (!n) {
			dlg->log_line("error", "The tab this is about has been closed, so "
			                       "there is nothing to point at.");
			return;
		}
		if (current_view() != view)
			open_node(n);
		if (current_view() != view) {
			dlg->log_line("error", "That tab could not be brought to the front "
			                       "to point at it.");
			return;
		}
		m_pick_for_investigation = true;
		m_picker->begin(view->url().toString());
	});
	// Listed with the rest of the AI work; interactive, so it starts now.
	m_ai_jobs->add(inv);
}

// Keep and Discard for whatever is in trial on the tab.
//
// **Received by `hands`, not by the window**: Keep was connected with the
// window as its receiver and `hands` captured raw, so after Work On It
// Again -- which deletes the first run's `hands` -- the first connection
// was still there and Keep called into a deleted object. With `hands` as
// the receiver a connection goes with the run it belongs to.
void main_window::wire_trial_ending(annoyed_dialog *dlg, tab_investigation *hands) {
	connect(dlg, &annoyed_dialog::discard_requested, hands, [dlg, hands] {
		hands->end();
		dlg->log_line("done", "Discarded; the page is reloaded without them.");
	});
	connect(dlg, &annoyed_dialog::keep_requested, hands,
	         [this, dlg, hands](const QStringList &rules) {
		keep_investigated_rules(rules);
		hands->end();
		dlg->log_line("done", QString("Kept %1 rule(s) for this site.")
		                          .arg(rules.size()));
	});
}

// **A cover taken away with no model** (#cover-probe): the rules
// `ad_probe::cover_rules` made from the report go into trial on the tab as
// an investigation's would, the page is looked at again, and the window
// offers them to keep or discard. For a person with no model set up, which
// is when the holder met Medium's sign-up wall.
void main_window::remove_cover(annoyed_dialog *dlg, web_view_backend *view,
                               const QString &host, const QStringList &rules) {
	if (m_investigation && m_investigation->running())
		m_investigation->kill();
	if (!view) {
		dlg->log_line("error", "The tab this was about has been closed.");
		dlg->ai_finished(false, QStringLiteral("the tab is gone"), {});
		return;
	}
	delete dlg->findChild<investigation *>();
	delete dlg->findChild<tab_investigation *>();
	QList<filter_rule> parsed;
	QStringList tried;
	for (const QString &text : rules) {
		filter_rule r;
		if (filter_list::parse_rule(text, &r)) {
			parsed << r;
			tried << text;
		}
	}
	auto *hands = new tab_investigation(view, m_filter, host, dlg);
	wire_trial_ending(dlg, hands);
	for (const QString &t : tried)
		dlg->log_line("trial", "In trial: " + t);
	dlg->expecting("the page to reload", 5);
	QPointer<annoyed_dialog> win(dlg);
	hands->trial(parsed, {}, [win, tried](const QStringList &seen) {
		if (!win)
			return;
		QStringList left;
		for (const QString &line : seen)
			if (line.startsWith(QLatin1String("cover: ")) ||
			    line.startsWith(QLatin1String("scroll: ")))
				left << line;
		for (const QString &line : left)
			win->log_line("step", "Still there: " + line);
		win->ai_finished(left.isEmpty(),
		                 left.isEmpty() ? QStringLiteral("the cover is gone and the page scrolls")
		                                : QStringLiteral("something still covers the page"),
		                 tried);
	});
}

// Into the person's own list, as rules accepted from filter evolution go, and
// then the lists are re-read so a kept scriptlet is injected too.
void main_window::keep_investigated_rules(const QStringList &rules, const QString &note) {
	if (!m_filters)
		return;
	int added = 0;
	for (const QString &text : rules) {
		filter_rule r;
		if (!filter_list::parse_rule(text, &r) || m_filters->contains(r.text))
			continue;
		r.note = note;
		m_filters->add(r);
		++added;
	}
	if (!m_filters_path.isEmpty())
		saved_or_said(m_filters->save(m_filters_path), "the filter list");
	reload_subscriptions_now();
	m_status->showMessage(QString("%1 rule(s) kept.").arg(added), 6000);
}

void main_window::open_filter_evolution() {
	web_view_backend *v = current_view();
	if (!v) {
		m_status->showMessage("Open a page first — filter evolution works from "
		                      "what that page requested.", 5000);
		return;
	}
	QString why;
	ai_provider *chosen = choose_ai(&why);
	if (!chosen) {
		// **A pick needs no AI to be hidden** (2026-12-14, #android-features:
		// on a phone, with no Ollama and no key, Zap ended at "No AI
		// provider"). The element picked has its selector; hiding it on this
		// site is one cosmetic rule, offered as it is and kept only if said.
		const picked_element &e = m_picker->last();
		const QString host = v->url().host();
		if (e.is_valid() && !e.selector.isEmpty() && QUrl(e.page_url).host() == host) {
			const QString rule = host + QStringLiteral("##") + e.selector;
			filter_rule parsed;
			if (filter_list::parse_rule(rule, &parsed) && m_filters) {
				const auto answer = QMessageBox::question(
				  this, QStringLiteral("Hide This Element"),
				  QStringLiteral("%1\n\nWithout an AI to propose a better rule, Hydra can hide "
				                 "what you picked on %2 with this one:\n\n%3")
				    .arg(why, host, rule));
				if (answer == QMessageBox::Yes) {
					keep_investigated_rules({ rule }, QStringLiteral("zapped, without an AI"));
					v->reload();
				}
				return;
			}
		}
		m_status->showMessage(why, 8000);
		return;
	}

	// What the list held before, so what the proposal added can be named
	// afterwards. The dialog does not report it and does not need to: a rule is
	// its text, and the difference of two sets of texts is exactly the set that
	// would have to be removed to undo this.
	QSet<QString> before;
	if (m_filters)
		for (const filter_rule &r : m_filters->rules())
			before.insert(r.text);

	// **Whether this site's shield has ads allowed**, so the dialog can say that
	// what it accepts will not apply here. The interceptor skips the whole list
	// for such a site and the cosmetic half now does the same, which means every
	// rule accepted below is inert on the one page in front of somebody.
	const QString host = v->url().host();
	filter_dialog dlg(m_signals, m_filters, chosen, host, m_picker->last(),
	                   m_policy && m_policy->is_allowed(policy::feature::ads,
	                                                     host),
	                   this);
	dlg.set_cosmetic_probe([this](const QString &selector, const QString &scope,
	                              std::function<void(const QStringList &)> done) {
		probe_cosmetic(selector, scope, std::move(done));
	});
	if (dlg.exec() != QDialog::Accepted)
		return;
	if (!m_filters_path.isEmpty())
		saved_or_said(m_filters->save(m_filters_path), "the filter list");

	QStringList added;
	if (m_filters)
		for (const filter_rule &r : m_filters->rules())
			if (!before.contains(r.text))
				added << r.text;
	offer_confirmation(added, v->url().host());
}

// Put the question only when there is one to put. Nothing added means nothing
// to have broken, and an "is it still working?" after a no-op is the kind of
// prompt that teaches people to ignore prompts.
void main_window::offer_confirmation(const QStringList &added,
                                      const QString &host) {
	if (added.isEmpty() || host.isEmpty())
		return;

	// **"Applied to" was not true on a site whose shield allows ads**, and
	// neither was the question that followed. The interceptor skips the whole
	// imported list for such a site and the cosmetic half does the same, so the
	// rules were saved and are not in force here -- nothing on the page changed,
	// so nothing on the page can have broken.
	//
	// The comment on the guard above is the same argument: "Nothing added means
	// nothing to have broken, and an 'is it still working?' after a no-op is the
	// kind of prompt that teaches people to ignore prompts." Rules that cannot
	// apply are a no-op with a count attached.
	//
	// Said rather than silent, because the person has just accepted rules and a
	// browser that answers that with nothing is worse than one that explains.
	if (m_policy && m_policy->is_allowed(policy::feature::ads, host)) {
		m_status->showMessage(
		    QString("%1 rule%2 saved. Ads are allowed for %3 in the shield, so "
		             "they are not in force here and nothing on this page has "
		             "changed.")
		        .arg(added.size()).arg(added.size() == 1 ? "" : "s").arg(host),
		    12000);
		return;
	}

	m_unconfirmed_rules = added;
	m_unconfirmed_host  = host;
	if (m_confirm_action)
		m_confirm_action->setVisible(true);
	m_status->showMessage(
	    QString("%1 rule%2 applied to %3. If the page stops working, the "
	             "toolbar can undo them.")
	        .arg(added.size()).arg(added.size() == 1 ? "" : "s").arg(host),
	    9000);
}

void main_window::probe_cosmetic(const QString &selector, const QString &scope,
                                 std::function<void(const QStringList &)> done) {
	struct tally {
		int waiting = 0;
		bool finished = false;
		QMap<QString, int> hits;   // host -> elements, summed over its tabs
		std::function<void(const QStringList &)> done;
		void finish() {
			if (finished)
				return;
			finished = true;
			QStringList out;
			for (auto it = hits.cbegin(); it != hits.cend(); ++it)
				out << QString("%1 (%2)").arg(it.key()).arg(it.value());
			done(out);
		}
	};
	auto t = std::make_shared<tally>();
	t->done = std::move(done);

	// Counted visible, because an element already hidden -- by this list or
	// the page -- is not one the rule would take away. Isolated world, like
	// every other question asked of a page here, so it cannot answer for show.
	const QString quoted = QString::fromUtf8(
	  QJsonDocument(QJsonArray{ selector }).toJson(QJsonDocument::Compact));
	const QString js = QString(
	  "(function(){try{var n=0;document.querySelectorAll(%1[0]).forEach("
	  "function(e){var r=e.getBoundingClientRect();"
	  "if(r.width>0&&r.height>0)n++;});return String(n);}"
	  "catch(e){return '';}})()").arg(quoted);

	web_view_backend *front = current_view();
	QList<web_view_backend *> asked;
	for (web_view_backend *v : std::as_const(m_views_by_id)) {
		if (!v || v == front || asked.contains(v))
			continue;
		const QString host = v->url().host();
		if (host.isEmpty() || (!scope.isEmpty() && !filter_list::scope_matches(scope, host)))
			continue;
		asked << v;
	}
	t->waiting = int(asked.size());
	if (asked.isEmpty()) {
		t->finish();
		return;
	}
	for (web_view_backend *v : asked) {
		const QString host = v->url().host();
		v->run_probe(js, [t, host](const QString &answer) {
			bool ok = false;
			const int n = answer.toInt(&ok);
			if (ok && n > 0)
				t->hits[host] += n;
			if (--t->waiting == 0)
				t->finish();
		});
	}
	// A view destroyed before it answers never calls back (run_probe's
	// contract), so the question has a deadline as well as a count.
	QTimer::singleShot(3000, this, [t] { t->finish(); });
}

void main_window::confirm_rules() {
	if (m_unconfirmed_rules.isEmpty()) {
		if (m_confirm_action)
			m_confirm_action->setVisible(false);
		return;
	}
	QMessageBox box(this);
	box.setWindowTitle("Did those rules break anything?");
	box.setObjectName("confirm_rules");
	box.setText(QString("%1 rule%2 %3 applied to <b>%4</b>.")
	                .arg(m_unconfirmed_rules.size())
	                .arg(m_unconfirmed_rules.size() == 1 ? "" : "s")
	                .arg(m_unconfirmed_rules.size() == 1 ? "was" : "were")
	                .arg(m_unconfirmed_host.toHtmlEscaped()));
	// The rules themselves, because "undo the thing you cannot see" is not a
	// question anybody can answer well.
	box.setDetailedText(m_unconfirmed_rules.join('\n'));
	box.setInformativeText(
	    "Over-blocking is silent — a rule that kills a player or a login form "
	    "produces no error at all. If something here stopped working, this is "
	    "the moment to say so.");
	QPushButton *keep = box.addButton("Still &Works", QMessageBox::AcceptRole);
	QPushButton *undo = box.addButton("It &Broke — Undo Them",
	                                   QMessageBox::DestructiveRole);
	box.setDefaultButton(keep);
	box.exec();

	QAbstractButton *answer = box.clickedButton();
	if (answer == undo) {
		int removed = 0;
		for (const QString &text : std::as_const(m_unconfirmed_rules)) {
			if (m_filters && m_filters->remove(text))
				++removed;
			// And remembered as having broken this site, so the next proposal
			// for it is refused rather than offered as new (sec 12).
			if (m_filters)
				m_filters->mark_undone(text, m_unconfirmed_host);
		}
		if (m_filters && !m_filters_path.isEmpty())
			saved_or_said(m_filters->save(m_filters_path), "the filter list");
		m_status->showMessage(
		    QString("Removed %1 rule%2. Reloading %3.")
		        .arg(removed).arg(removed == 1 ? "" : "s").arg(m_unconfirmed_host),
		    8000);
		// Reloaded, because a cosmetic rule is applied at page load and the
		// page in front of somebody who just said it is broken is still broken
		// until it is fetched again.
		if (web_view_backend *v = current_view())
			v->reload();
	} else if (answer == keep) {
		m_status->showMessage(
		    QString("Kept %1 rule%2 for %3.")
		        .arg(m_unconfirmed_rules.size())
		        .arg(m_unconfirmed_rules.size() == 1 ? "" : "s")
		        .arg(m_unconfirmed_host), 6000);
	}
	// Answered either way -- including dismissed, which is an answer of "do not
	// ask me again about this" rather than a reason to keep nagging.
	m_unconfirmed_rules.clear();
	m_unconfirmed_host.clear();
	if (m_confirm_action)
		m_confirm_action->setVisible(false);
}

void main_window::toggle_password_manager() {
	if (!keepass_bridge::supported()) {
		// The reason, not a guess at it: on a desktop without libsodium the
		// answer is to install it, and on Android there is nothing to install.
		m_status->showMessage(keepass_bridge::unavailable_reason(), 8000);
		return;
	}
	link_keepass(/*ask=*/true, {});
}

// **Connect and the key share one way up**, since a connection does not outlive
// the program and a pairing does. `ask` is whether a person is here to answer
// KeePassXC's window: Connect is, and a page's login form is not, so a form can
// bring back a pairing but never ask for a new one.
//
// A stored pairing is tested rather than re-created, so nobody is asked to
// confirm on every launch (sec 13.1). A refused one is asked for again.
void main_window::link_keepass(bool ask, std::function<void()> then) {
	const bool running = bool(m_keepass_then);
	m_keepass_ask = m_keepass_ask || ask;
	m_keepass_then = [earlier = m_keepass_then, then] {
		if (earlier)
			earlier();
		if (then)
			then();
	};
	if (running)
		return;
	if (m_keepass->connected()) {
		if (m_keepass->associated())
			m_keepass->test_association();
		else if (m_keepass_ask)
			ask_to_pair();
		else
			keepass_settled();
		return;
	}
	if (ask)
		m_status->showMessage("Connecting to KeePassXC…", 4000);
	m_keepass->start();
	if (!m_keepass->connected()) {
		m_keepass_failed.restart();
		m_keepass_then = nullptr;
		m_keepass_ask  = false;
	}
}

void main_window::keepass_settled() {
	const std::function<void()> then = std::move(m_keepass_then);
	m_keepass_then = nullptr;
	m_keepass_ask  = false;
	if (then)
		then();
}

// For a login form. Only where there is a pairing to bring back, or a browser
// that has never met KeePassXC would look for it on every form, and not again
// for a while after failing, or it would say so on every form as well.
bool main_window::keepass_link_for_form(std::function<void()> then) {
	if (!keepass_bridge::supported() ||
	    (m_keepass_failed.isValid() && m_keepass_failed.elapsed() < 30000))
		return false;
	// A keyring that has not answered yet is not asked here, on every login
	// form, in the window's thread: no pairing is assumed this time.
	if (!m_keepass->connected() && !m_keepass->associated() &&
	    (credential_store::answered() < 0 || !keepass_bridge::pairing_is_stored()))
		return false;
	link_keepass(/*ask=*/false, std::move(then));
	return true;
}

// **KeePassXC answers a pairing with a window of its own**, like its
// generator: it asks the person to name this connection and allow it. Said
// on the status bar first, so the request does not read as having done
// nothing while the answer waits in another program.
void main_window::ask_to_pair() {
	m_status->showMessage("KeePassXC is asking whether to allow this browser: "
	                      "name the connection there and press Save.", 20000);
	m_keepass->associate();
}

void main_window::refresh_keepass_menu() {
	if (!m_keepass_action || !keepass_bridge::supported())
		return;
	// **Not while the keyring has not answered**: asking would freeze the
	// menu on the bus for as long as the answer takes, 25 s with no Secret
	// Service running. Neutral entries until then; the next opening has it.
	if (credential_store::answered() < 0) {
		const bool live = m_keepass && m_keepass->connected() && m_keepass->associated() &&
		                  m_keepass_verified;
		m_keepass_action->setCheckable(true);
		m_keepass_action->setChecked(live);
		m_keepass_action->setText(keepass_bridge::menu_label(
		    live, m_keepass && m_keepass->associated(), true,
		    m_keepass ? m_keepass->association_id() : QString()));
		m_keepass_action->setStatusTip(QStringLiteral(
		    "Pair with a running KeePassXC for autofill (still asking the keyring "
		    "whether the pairing can be kept)"));
		if (m_keepass_forget)
			m_keepass_forget->setEnabled(true);
		return;
	}
	const bool stored = keepass_bridge::pairing_is_stored();
	const bool live   = m_keepass && m_keepass->connected() &&
	                    m_keepass->associated() && m_keepass_verified;
	const QString name = m_keepass ? m_keepass->association_id() : QString();
	// Checked and named while it works; pressing it again only re-tests,
	// which is harmless and is what somebody wondering would want.
	const bool keepable = credential_store::available();
	m_keepass_action->setCheckable(true);
	m_keepass_action->setChecked(live);
	m_keepass_action->setText(keepass_bridge::menu_label(
	    live, stored || (m_keepass && m_keepass->associated()), keepable, name));
	// Where it cannot be kept, why, from libsecret's own words: a session
	// whose message bus has gone looks exactly like a working one otherwise.
	m_keepass_action->setStatusTip(!keepable
	  ? credential_store::unavailable_reason()
	  : live ? QStringLiteral("Paired and answering; choose it to check again")
	         : QStringLiteral("Pair with a running KeePassXC for autofill"));
	if (m_keepass_forget) {
		m_keepass_forget->setEnabled(stored);
		m_keepass_forget->setStatusTip(keepable
		  ? QStringLiteral("Remove the stored pairing; KeePassXC will ask again next time")
		  : credential_store::unavailable_reason());
	}
}

void main_window::forget_keepass_pairing() {
	if (!keepass_bridge::pairing_is_stored()) {
		m_status->showMessage(credential_store::available()
		                          ? QStringLiteral("No stored KeePassXC pairing.")
		                          : credential_store::unavailable_reason(),
		                      6000);
		return;
	}
	// Confirmed, because the cost of undoing it is the one step that needs a
	// human at the KeePassXC end -- this is cheap to click and not cheap to
	// reverse.
	if (QMessageBox::question(
	        this, "Forget KeePassXC pairing",
	        "Remove the stored pairing?\n\nKeePassXC will ask you to confirm a "
	        "new connection the next time this browser asks for a password. "
	        "Nothing in your vault is changed.") != QMessageBox::Yes)
		return;
	const bool gone = m_keepass->forget_pairing();
	m_status->showMessage(gone ? QStringLiteral("KeePassXC pairing forgotten.")
	                           : QStringLiteral(
	                                 "Could not remove the stored pairing."),
	                      6000);
}

void main_window::undo_delete() {
	if (m_undo_delete_button)
		m_undo_delete_button->hide();
	if (!m_model)
		return;
	const int back = m_model->undo_delete();
	if (back > 0)
		m_status->showMessage(back == 1 ? QStringLiteral("Put back")
		                                : QString("Put back %1 items").arg(back), 4000);
}

void main_window::undo_reorganize() {
	if (!m_undo.valid())
		return;
	const int n = m_model->restore_snapshot(m_undo);
	m_undo = tree_snapshot{};        // one level, as sec 9.4 specifies
	m_undo_action->setEnabled(false);
	// **Nothing is expanded here, and expanding was undoing the preservation
	// that already exists.** `restore_snapshot` wraps itself in
	// `beginResetModel`/`endResetModel`, and the view's
	// `remember_open_folders`/`reopen_folders` are connected to exactly that
	// pair -- so the folds are carried across the restore already, and the
	// sweep threw them away a moment later. An undo also returns the tree to
	// a shape the person had just been looking at, which is the one case
	// needing no reveal at all.
	mark_dirty();
	m_status->showMessage(QString("Reverted the reorganization (%1 nodes).").arg(n),
	                       5000);
}

void main_window::refresh_kiosk_tip() {
	if (!m_kiosk_action)
		return;
	// Read rather than remembered: the setting can change in the dialog while
	// this window is open, and a second copy of it here would be a second
	// thing to keep right.
	m_kiosk_action->setStatusTip(
	    settings_store::kiosk().allow_escape
	      ? QStringLiteral("Fullscreen chrome-less presentation; Esc returns")
	      : QStringLiteral("Fullscreen chrome-less presentation — Esc is "
	                        "turned off for this screen, so there may be no "
	                        "way out except ending the process"));
}

// The signals a per-view consent blocker raises, connected to the window: the
// status line for what it did, and the aggregator plus the badge for a banner
// it could not answer. The lambdas are what the constructor connected to the
// single shared blocker before it became the aggregator; the host they carry
// is now the blocker's own view's, which is the fix.
autofill_controller *main_window::current_autofill() const {
	web_view_backend *v = current_view();
	return v ? v->findChild<autofill_controller *>() : nullptr;
}

// A per-view autofill controller's window-level signals, connected to the
// window. These are what the constructor connected to the single shared
// controller before it became per-view; the difference is that `credentials_ready`
// and `generated_password` are NOT here -- those go to the page, on this
// controller's own object and so its own view's channel, which is the fix.
// The captured `c` is the controller that raised each signal, so `choose` and
// `confirm_save` answer the one that asked; the picker and the prompt are
// modal and shown synchronously, so `c` is still the right one when they
// return.
void main_window::wire_autofill(autofill_controller *c) {
	c->set_link_helper([this](std::function<void()> then) {
		return keepass_link_for_form(std::move(then));
	});
	connect(c, &autofill_controller::choice_needed, this,
	         [this, c](const QStringList &labels) {
		bool ok = false;
		const QString pick = QInputDialog::getItem(
		    this, "Which login?",
		    "More than one login is stored for this site:", labels, 0,
		    /*editable=*/false, &ok);
		c->choose(ok ? labels.indexOf(pick) : -1);
	});
	// The key states below are the CURRENT view's: a background tab whose
	// script asks must not repaint the key for the tab in front. The dialogs
	// above and below are per-controller because they answer a specific
	// controller and are modal.
	connect(c, &autofill_controller::requested, this, [this, c] {
		if (c != current_autofill() || !m_key_action)
			return;
		m_key_action->setEnabled(true);
		m_key_action->setText("Key");
		m_key_action->setToolTip("This page has a login form. Click to fill it "
		                          "from KeePassXC.");
	});
	connect(c, &autofill_controller::refused, this,
	         [this, c](const QString &why) {
		if (c != current_autofill())
			return;
		if (m_key_action) {
			m_key_action->setEnabled(true);
			m_key_action->setText("Key ✕");
			m_key_action->setToolTip(why);
		}
		// **On the status bar only when somebody asked.** A page asks by
		// itself on load, so this used to flash on every login page -- "KeePassXC
		// is not connected" for everybody who does not use it, and on Android,
		// where there is nothing to connect to. The key carries it either way.
		if (c == m_autofill_asked) {
			m_autofill_asked = nullptr;
			m_status->showMessage(why, 6000);
		}
	});
	connect(c, &autofill_controller::save_offered, this,
	         [this, c](const QString &login, const QString &host) {
		const QString who = login.isEmpty() ? QStringLiteral("this login")
		                                     : login;
		const bool yes = QMessageBox::question(
		    this, "Save to KeePassXC?",
		    QString("Save the password for %1 at %2?").arg(who, host)) ==
		    QMessageBox::Yes;
		c->confirm_save(yes);
	});
	// Only to retire the "press Apply Password there" line; the password
	// itself goes to the page on the controller's own channel, as above.
	connect(c, &autofill_controller::generated_password, this,
	         [this, c](const QString &) {
		if (c == m_autofill_asked)
			m_autofill_asked = nullptr;
		if (c == current_autofill())
			m_status->showMessage("KeePassXC's password is in the new-password "
			                      "field.", 6000);
	});
	connect(c, &autofill_controller::save_finished, this,
	         [this](bool, const QString &message) {
		m_status->showMessage(message, 6000);
	});
	connect(c, &autofill_controller::credentials_ready, this,
	         [this, c](const QString &) {
		if (c == m_autofill_asked)
			m_autofill_asked = nullptr;
		if (c != current_autofill() || !m_key_action)
			return;
		m_key_action->setEnabled(true);
		m_key_action->setText("Key ✓");
		m_key_action->setToolTip("Filled from KeePassXC. Click to fill again.");
	});
}

void main_window::wire_consent(consent_blocker *c) {
	connect(c, &consent_blocker::acted, this,
	         [this, c](const QString &host, const QString &choice) {
		// **Only for the tab in front.** Each view's blocker is owned by its
		// view, and a tab loading behind the current one -- a session
		// restored, a link opened in the background -- answered its banner
		// and announced it over the page somebody was reading: "Set aside the
		// consent wall on m.bild.de" with Expressen on screen (2026-10-29).
		auto *owner = qobject_cast<web_view_backend *>(c->parent());
		if (owner && owner != current_view())
			return;
		m_status->showMessage(
		    choice == QLatin1String("aside")
		        ? QString("Set aside the consent wall on %1 -- nothing was "
		                  "accepted").arg(host)
		        : QString("Answered the cookie banner on %1 (%2)").arg(host, choice),
		    6000);
	});
	// A policy change nobody asked for has to be visible when it happens, not
	// merely findable in the shield afterwards.
	connect(c, &consent_blocker::relaxed_cookies, this,
	         [this](const QString &host) {
		m_status->showMessage(
		    QString("Allowed first-party cookies for %1 so its consent choice "
		             "sticks — change it in the shield").arg(host), 9000);
	});
	// Recorded into the one list the dialog and the badge read, under the host
	// the per-view blocker reported -- its own view's, not the front tab's.
	connect(c, &consent_blocker::found_unanswerable, this,
	         [this](const QString &host, const QString &labels) {
		if (m_consent)
			m_consent->record_unhandled(host, labels);
		refresh_banner_affordance();
	});
}

void main_window::refresh_banner_affordance() {
	if (!m_banners_action)
		return;
	const int waiting = m_consent ? m_consent->unhandled().size() : 0;
	m_banners_action->setText(waiting > 0
	                            ? QString("&Cookie Banners We Missed (%1)…")
	                                  .arg(waiting)
	                            : QStringLiteral("&Cookie Banners We Missed…"));
}

void main_window::open_site_rules() {
	consent_dialog dlg(m_consent, m_site_rules_path, this);
	dlg.exec();
	// The dialog takes a banner off the list when it turns one into a rule, so
	// the count is stale the moment it closes. Refreshed here rather than from
	// a signal the dialog would have to grow: it is modal, so there is exactly
	// one moment afterwards and this is it.
	refresh_banner_affordance();
}

void main_window::start_element_picker() {
	web_view_backend *v = current_view();
	if (!v) {
		m_status->showMessage("Open a page first.", 4000);
		return;
	}
#ifdef Q_OS_ANDROID
	// No Escape on a phone; nothing is kept without being asked.
	m_status->showMessage("Tap the element to block — you will be asked before anything is kept.", 0);
#else
	m_status->showMessage("Click the element to block — Escape cancels.", 0);
#endif
	m_picker->begin(v->url().toString());
}

// **Every key the window answers to, read from the menus themselves.** Help
// held only About, so the keys were learnable only by opening each menu in
// turn (2026-12-11, the walk as a new user). Read rather than written out:
// a second list would drift from the first the day a key changed, and every
// key here is in a menu already (`test_rotation` holds the drawer's to it).
static void collect_shortcut_rows(QMenu *m, const QString &where,
                                  QList<QStringList> &out) {
	for (QAction *a : m->actions()) {
		if (a->isSeparator())
			continue;
		QString name = a->text().remove(QLatin1Char('&'));
		if (name.endsWith(QStringLiteral("…")))
			name.chop(1);
		if (QMenu *sub = a->menu()) {
			collect_shortcut_rows(sub, where + QStringLiteral(" › ") + name, out);
			continue;
		}
		QStringList keys;
		for (const QKeySequence &k : a->shortcuts())
			if (!k.isEmpty())
				keys << k.toString(QKeySequence::NativeText);
		if (!keys.isEmpty())
			out << QStringList{ where, name, keys.join(QStringLiteral(", ")) };
	}
}

QList<QStringList> main_window::shortcut_rows() const {
	QList<QStringList> rows;
	if (QMenuBar *bar = findChild<QMenuBar *>())
		for (QAction *top : bar->actions())
			if (QMenu *m = top->menu())
				collect_shortcut_rows(m, top->text().remove(QLatin1Char('&')), rows);
	return rows;
}

void main_window::show_shortcuts() {
	auto *d = new QDialog(this);
	d->setAttribute(Qt::WA_DeleteOnClose);
	d->setWindowTitle(QStringLiteral("Keyboard Shortcuts"));
	auto *v = new QVBoxLayout(d);
	auto *list = new QTreeWidget(d);
	list->setObjectName(QStringLiteral("shortcut_list"));
	list->setColumnCount(2);
	list->setHeaderLabels({ QStringLiteral("Command"), QStringLiteral("Keys") });
	list->setRootIsDecorated(false);
	list->setSelectionMode(QAbstractItemView::NoSelection);
	QTreeWidgetItem *group = nullptr;
	for (const QStringList &r : shortcut_rows()) {
		if (!group || group->text(0) != r[0]) {
			group = new QTreeWidgetItem(list, { r[0] });
			QFont f = group->font(0);
			f.setBold(true);
			group->setFont(0, f);
			group->setFirstColumnSpanned(true);
		}
		new QTreeWidgetItem(list, { QStringLiteral("    ") + r[1], r[2] });
	}
	list->resizeColumnToContents(0);
	v->addWidget(list);
	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, d);
	connect(buttons, &QDialogButtonBox::rejected, d, &QDialog::close);
	v->addWidget(buttons);
	QSize want(460, 560);
	if (const QScreen *s = screen())
		want = want.boundedTo(s->availableGeometry().size() - QSize(40, 60));
	d->resize(want);
	d->show();
}

void main_window::on_about() {
	// **The address is escaped because this box is rich text.**
	// `QMessageBox::about` renders HTML, so a bare <nabeel@vibes.se> is an
	// unknown tag and is dropped silently -- the line would read "Copyright
	// (C) 2026 Nabeel Sowan" with the address simply gone, which is the half
	// of it a reader would need to act on.
	QMessageBox::about(this, "About Hydra",
	  "<b>Hydra</b> " + QApplication::applicationVersion().toHtmlEscaped() + "<br>"
	  "A tab-tree browser over an embedded Chromium, with a per-site "
	  "security policy engine.<br><br>"
	  "Copyright (C) 2026 Nabeel Sowan &lt;nabeel@vibes.se&gt;<br>"
	  "All rights reserved. No licence is granted.");
}

void main_window::update_status() {
	const int live = m_views_by_id.size();
	// **In Settings' words.** "7 / 8 live" was this file's own vocabulary
	// and said nothing on a phone, which cannot show a tooltip; Settings
	// calls the same number "Tabs kept loaded" (try_look, 2026-11-03). The
	// "N /" opening stays, since drivers read the count from it.
	m_tab_counts->setText(QString("%1 / %2 tabs loaded").arg(live).arg(live_view_cap()));
}

bool main_window::event(QEvent *e) {
	// A QMainWindow forwards status tips to its status bar for free. Without
	// one, hovering a menu item would do nothing, so route them here.
	if (e->type() == QEvent::StatusTip) {
		const QString tip = static_cast<QStatusTipEvent *>(e)->tip();
		if (m_status)
			m_status->showMessage(tip.isEmpty() ? QStringLiteral("Ready") : tip);
		return true;
	}
	return QWidget::event(e);
}

main_window::~main_window() {
	// **Hand the observers back before they are destroyed.**
	//
	// The four below are this window's own -- parented to it, so they go when
	// it does -- while the filter is not: it is declared beside the window and
	// outlives it. `add_observer` had no counterpart being called anywhere, so
	// a filter that saw a second window kept four dangling pointers from the
	// first, and `notify` dereferences every entry unconditionally.
	//
	// One window is made in `main`, so nothing in the running program reaches
	// this. The suite does: `test_rotation` builds four windows against one
	// filter, and by the end that filter held sixteen observers of which
	// twelve were freed. It has not crashed because those windows use a fake
	// factory and issue no requests -- which is a property of the fixture, not
	// a guarantee, and it stops being true the day somebody shares a filter
	// with a real one.
	//
	// **The destructor body is the right place**, and for the reason stated
	// just below about the kiosk: it runs before QObject tears down children,
	// so the observers are still alive here and are already unregistered by
	// the time they are not.
	if (m_filter) {
		m_filter->remove_observer(m_media);
		m_filter->remove_observer(m_signals);
		m_filter->remove_observer(m_ex_signals);
		m_filter->remove_observer(m_antiadblock);
	}
	delete m_players;
	delete m_filters;
	delete m_subscribed;
	// Not a QObject, so it has no parent to take it. Kept as a raw pointer to
	// match the two above rather than being the one member with a different
	// lifetime idiom.
	delete m_annoyances;
	delete m_readings;
	delete m_channel_rules;
	// Leave kiosk while our children still exist: the controller hands the
	// presented view's widget back to the stack, and doing that after the
	// stack has been destroyed is a use-after-free. Destructor bodies run
	// before QObject tears down children, so here is the right place.
	if (m_kiosk && m_kiosk->active())
		m_kiosk->exit();
	// Last, after anything above that might still suspend a tab into it.
	// Never deleted before: one per window, LeakSanitizer in test_rotation.
	delete m_state;
	m_state = nullptr;
}

// How many copies of the tree to keep, and how long to wait between them.
// Deliberately generous and deliberately dumb: this is a safety net while
// the save path is being shaken out, so recoverability beats tidiness and a
// clever scheme is a new thing that can be wrong. At a few hundred kilobytes
// a tree that is tens of megabytes at worst.
static const int   k_backup_keep = 100;
static const qint64 k_backup_gap_ms = 5 * 60 * 1000;

// A copy of the tree exactly as it stands on disk.
//
// **Copy, never move, and never over a name already taken.** The whole point
// is that nothing here can lose what is already written -- a backup that
// overwrote the previous backup would be the defect this guards against,
// one directory along.
//
// The prune walks only the directory this creates, and only names of the
// shape this writes. It cannot reach the tree itself, the sidecars beside
// it, or anything else somebody keeps in the data directory. That is the
// bargain `CLAUDE.md` asks for where a wildcard is unavoidable: if you
// cannot vouch for the files, vouch for the directory.
//
// Returns the path written, or empty. Failure is announced and is never
// fatal: refusing to save because a backup failed would turn a safety net
// into the loss it exists to prevent.
static QString backup_tree(const QString &tree) {
	if (tree.isEmpty() || !QFileInfo::exists(tree))
		return QString();
	const QFileInfo info(tree);
	const QString dir = info.absolutePath() + "/backup";
	if (!QDir().mkpath(dir)) {
		qWarning("backup: cannot make %s; this session is not being copied",
		          qPrintable(dir));
		return QString();
	}
	const QString base   = info.completeBaseName();
	const QString suffix = info.suffix();
	const QString tail   = suffix.isEmpty() ? QString() : "." + suffix;
	const QString stamp =
	  QDateTime::currentDateTime().toString("yyyyMMdd-hhmmss");

	// Same second, twice: bounded, and the last candidate is returned rather
	// than looping, because a thousand copies inside one second is not a case
	// worth serving.
	QString name = base + "-" + stamp + tail;
	for (int n = 2; QFileInfo::exists(dir + "/" + name) && n < 1000; ++n)
		name = base + "-" + stamp + "-" + QString::number(n) + tail;
	if (QFileInfo::exists(dir + "/" + name))
		return QString();
	if (!QFile::copy(tree, dir + "/" + name)) {
		qWarning("backup: cannot copy %s to %s", qPrintable(tree),
		          qPrintable(dir + "/" + name));
		return QString();
	}

	// **The glob is a prefilter, and the shape is what decides.** A wildcard
	// after the base name is not "the names this writes": with two trees in
	// one directory, `tabs.json` and `tabs-work.json` share a `backup/`, and
	// `tabs-*.json` matches every copy of the other one. It matters in both
	// directions. Those files count toward the hundred, so the rotation fires
	// early; and a plain name sort puts every `tabs-work-...` after every
	// `tabs-2026...`, because a letter sorts above a digit -- so the other
	// tree's copies read as the newest and are kept while this tree's own are
	// deleted. The comment above this function claims the prune touches only
	// the names it writes, and a prefix is not a name.
	//
	// It also restores the premise the sort rests on. Name-order is date-order
	// only for names carrying the stamp; anything else matching the glob sorts
	// wherever its characters fall and drags real copies past the cut with it.
	// Not `static`: `base` and `tail` differ per tree, and a function-local
	// static would pin the first tree's pattern for the life of the process --
	// the same mistake one layer up from the one this is fixing.
	const QRegularExpression shape(
	  "\\A" + QRegularExpression::escape(base) +
	  "-\\d{8}-\\d{6}(-\\d+)?" + QRegularExpression::escape(tail) + "\\z");

	// Oldest first: the stamp is written most-significant-first, so a plain
	// name sort is a date sort.
	QDir d(dir);
	QStringList held;
	for (const QString &f :
	      d.entryList(QStringList{ base + "-*" + tail }, QDir::Files, QDir::Name))
		if (shape.match(f).hasMatch())
			held << f;
	for (int i = 0; i < held.size() - k_backup_keep; ++i)
		QFile::remove(d.filePath(held.at(i)));
	return dir + "/" + name;
}

// Where a session saves when its tree could not be read.
//
// **Never an existing file.** This exists because an unreadable tree used to
// be written over, and a rescue that overwrote the last rescue would repeat
// that in miniature -- two failed sessions in a row would leave the second
// one's tabs and lose the first one's. So the plain name is used only when
// nothing holds it, and a stamped one otherwise.
//
// The loop terminates on the bound, not on finding a free name: a thousand
// collisions within one second is not a case worth serving, and returning
// the last candidate is better than looping.
static QString sidecar_path(const QString &tree) {
	QString candidate = tree + ".new";
	if (!QFileInfo::exists(candidate))
		return candidate;
	const QString stamp =
	  QDateTime::currentDateTime().toString("yyyyMMdd-hhmmss");
	candidate = tree + ".new-" + stamp;
	for (int n = 2; QFileInfo::exists(candidate) && n < 1000; ++n)
		candidate = tree + ".new-" + stamp + "-" + QString::number(n);
	return candidate;
}

bool main_window::load_tree(const QString &path) {
	// **The directory has to exist already, and refusing is the fix for a bug
	// rather than fussiness.**
	//
	// Everything this window persists is derived from the tree's own
	// directory -- the state store, the view state, the policy, the filters --
	// and `state_store` creates its directory with `mkpath`, which builds
	// every missing component. So an argument that is not a real path becomes
	// a directory tree rooted wherever the browser happened to be started.
	//
	// Measured twice in this repository, by two different accounts and neither
	// noticed at the time: `hydra file:///tmp/x/page.html` left a directory
	// literally named `file:` in the checkout, holding `tmp/x/` and an empty
	// `state/` beneath it. `QFileInfo("file:///tmp/x/page.html").absolutePath()`
	// is the *relative* path `file:/tmp/x`, because a url is not a path and
	// nothing here had said so.
	//
	// A tree path naming a directory that does not exist is a typo, a url, or
	// something else that was never a tree. Creating it silently is what turned
	// both incidents into junk in a git repository instead of one line on
	// stderr. Nothing is assigned before this returns, so every writer below
	// stays guarded by the `isEmpty()` checks it already has and the refusal
	// leaves no trace anywhere.
	//
	// Whether a `file:` url should be opened as a page rather than read as a
	// tree is a separate question, deliberately decided in `main.cpp` and not
	// answered here.
	// **A scheme with no slashes walks straight through the check below.**
	// That check refuses `file:///tmp/x/page.html` because its
	// `absolutePath()` is the nonexistent `file:/tmp/x` -- it was written for
	// the incident described there, and that incident had slashes in it. A
	// `magnet:` or `mailto:` argument has none, so `absolutePath()` is simply
	// the working directory, which always exists.
	//
	// Measured rather than reasoned, from the working directory:
	//
	//     magnet:?xt=urn:btih:abc     dir=/home/funk              PASSES
	//     mailto:someone@example      dir=/home/funk              PASSES
	//     file:///tmp/x/page.html     dir=/home/funk/file:/tmp/x  refused
	//     https://example.com/page    dir=/home/funk/https:/exa   refused
	//
	// Passing means the tree comes up empty and every writer is pointed at
	// the working directory instead: a `state/`, a `view.ini` and a
	// `policy.ini` beside wherever the browser was started, and the session
	// saved into a file named after the magnet. `argument_url` classifies
	// only file, http and https as pages, so every other scheme reaches here
	// as a tree path.
	//
	// A file that really is named that way still wins, because it exists. The
	// length test leaves a Windows drive letter alone, which parses as a
	// one-character scheme.
	const QString arg_scheme = QUrl(path).scheme();
	if (!QFileInfo::exists(path) && arg_scheme.size() > 1) {
		qCritical("tree: %s is a %s url, not a tree; refusing to open it as "
		           "one, because doing so empties the tree and scatters this "
		           "window's files into the working directory",
		           qPrintable(path), qPrintable(arg_scheme));
		return false;
	}

	const QString dir = QFileInfo(path).absolutePath();
	if (!QFileInfo(dir).isDir()) {
		qCritical("tree: %s is not in an existing directory (%s); refusing to "
		           "create one, because an argument that is not a path is how "
		           "a url became a directory tree here twice",
		           qPrintable(path), qPrintable(dir));
		return false;
	}

	m_tree_path = path;
	delete m_state;
	m_state = new state_store(dir + "/state");

	// .ini, and the loader reads a policy.json left by an older build once --
	// the first save writes the new file and the old one simply stops being
	// consulted. Nobody has to migrate anything by hand.
	// The view's own state, beside the policy and for the same reason: it is
	// this window's, it is readable, and somebody who wants it forgotten can
	// delete a file rather than hunt through a store they cannot see.
	m_view_path = dir + "/view.ini";
	m_policy_path = dir + "/policy.ini";
	// **The comment here used to read "no-op if the file doesn't exist yet",
	// and that was half the truth.** The same `false` also means the file is
	// there and would not parse -- a wrong `hydra/kind`, a damaged INI, a
	// legacy JSON that failed too -- and the engine is then empty while the
	// path still points at somebody's site rules. `on_policy_changed` clears
	// and rewrites the file, so the first change made anywhere would have
	// replaced the lot.
	keep_or_disown(m_policy->load(m_policy_path), &m_policy_path,
	                "The site settings");

	// The AI/user-authored filter list lives beside the rest, kept separate
	// from any imported EasyList so upstream updates cannot clobber it (sec 12.5).
	// Beside the policy, because a record of what somebody found annoying is a
	// record of where they have been, and it belongs where they can read and
	// clear it rather than in a store they cannot see.
	m_annoyances_path = dir + "/annoyances.ini";
	if (m_annoyances)
		keep_or_disown(m_annoyances->load(m_annoyances_path),
		                &m_annoyances_path, "The annoyance log");
	m_readings_path = dir + "/readings.ini";
	if (m_readings)
		keep_or_disown(m_readings->load(m_readings_path),
		                &m_readings_path, "The reading history");
	m_channel_rules_path = dir + "/channel-rules.ini";
	if (m_channel_rules)
		keep_or_disown(m_channel_rules->load(m_channel_rules_path),
		                &m_channel_rules_path, "The channel rules");

	m_filters_path = dir + "/filters-ai.txt";
	// **Only the open failure is caught here, and that is the honest limit.**
	// `parse_rule` treats every non-blank, non-comment line as a rule, so a
	// file of nonsense loads as a list of nonsense rules rather than as
	// nothing -- there is no "content in, nothing out" to detect. And the
	// obvious test cannot be used: `save` writes two `!` header lines, so an
	// empty list is legitimately a file with content and no rules, and
	// refusing that shape would refuse what this code itself writes.
	const bool filters_read =
	    keep_or_disown(m_filters->load(m_filters_path), &m_filters_path,
	                    "The filter list");
	// Where the rules came from and how many, on request. A filter list that is
	// silently empty and one that is silently ignored look identical from a page,
	// and telling them apart by reasoning has already cost a round.
	if (qEnvironmentVariableIsSet("HYDRA_FILTER_DEBUG"))
		qWarning("filters: %s %s, %lld rule(s)", qPrintable(m_filters_path),
		          filters_read ? "read" : "MISSING",
		          static_cast<long long>(m_filters->rules().size()));
	// And hand them to the interceptor, which is the only thing that can act on
	// them. Loaded first so a rule accepted in an earlier session is in force
	// before the first request of this one.
	if (m_filter)
		m_filter->set_filter_list(m_filters);

	// **The subscribed lists, read through the gate and handed over the same
	// way.** Loaded after the user's own so that a first run with no
	// subscriptions behaves exactly as before, and before the first request
	// for the reason above: a list in force from the second request onwards is
	// a list that did not block the first page.
	m_subs_index = dir + "/filters-subscribed.json";
	m_subs_dir   = dir + "/filters-subscribed";
	// **Re-pointed at the new tree's directory, like every other path here.**
	// A fetch in flight is abandoned with its reply, which loses that fetch
	// and nothing else: a body is written with `QSaveFile` and the index at
	// the end of a pass, so there is no half-written state to inherit.
	delete m_sub_updater;
	m_sub_updater = new subscription_updater(m_subs_index, m_subs_dir, this);
	connect(m_sub_updater, &subscription_updater::note, this,
	         [this](const QString &text) {
		if (m_status)
			m_status->showMessage(text, 8000);
	});
	connect(m_sub_updater, &subscription_updater::updated, this,
	         [this](int promoted, int refused) {
		// **Rebuilt only when something was promoted.** A pass in which every
		// fetch was refused changed no cached body, so re-reading them would
		// be work with a guaranteed result -- and the message has to say that
		// the copies in hand stay in force, or a refusal reads as blocking
		// having stopped.
		if (promoted > 0) {
			const int rules = load_subscriptions();
			// **The scriptlet set moved with it**, so every live view is given
			// the new one. It takes effect at each view's next navigation,
			// which is what injecting at document creation means -- the page
			// in front of somebody keeps the patches it was created with.
			for (web_view_backend *v : m_views_by_id)
				inject_scriptlets(v);
			if (m_status)
				m_status->showMessage(
				  QString("%1 subscription(s) updated — %2 rule(s) in force.")
				      .arg(promoted).arg(rules), 8000);
		} else if (refused > 0 && m_status) {
			m_status->showMessage(
			  QString("%1 subscription(s) could not be updated; the copies "
			           "in hand stay in force.").arg(refused), 8000);
		}
	});

	const int subscribed_rules = load_subscriptions();
	if (m_filter)
		m_filter->set_subscription_list(m_subscribed);
	if (qEnvironmentVariableIsSet("HYDRA_FILTER_DEBUG"))
		qWarning("subscriptions: %lld list(s), %d rule(s) in force",
		          static_cast<long long>(
		            m_sub_updater->subscriptions().size()),
		          subscribed_rules);

	// **Not on startup, and not on a short interval.** A list changes over a
	// day and the cached copy is in force meanwhile, so the first check waits
	// until the window has finished opening -- fetching while the first page
	// is loading spends the network somebody is waiting on -- and after that
	// it is every six hours, which only matters to a session left running.
	// `update()` decides what is actually due; this only asks.
	if (!m_subs_timer) {
		m_subs_timer = new QTimer(this);
		m_subs_timer->setInterval(6 * 60 * 60 * 1000);
		connect(m_subs_timer, &QTimer::timeout, this, [this] {
			if (m_sub_updater)
				m_sub_updater->update();
		});
	}
	m_subs_timer->start();
	QTimer::singleShot(60000, this, [this] {
		if (m_sub_updater)
			m_sub_updater->update();
	});

	// Consent-banner rules, beside the rest and in the same spirit: data, not
	// code. The built-in set is always present; the file adds to it. This is
	// the unit a future exchange between users would move, which is why it is a
	// file from the start rather than something to be extracted from the binary
	// later (sec 7.1, `cookie_notices`).
	m_site_rules_path = dir + "/site-rules.ini";
	site_rules cr;
	// **The failure was handled, and the handling is what caused the loss.**
	// Substituting the built-in defaults keeps the browser working, which is
	// right -- but the path stayed set, so the first rule anybody added or
	// forgot wrote those defaults over a file whose contents had never been
	// read. Keep the defaults in memory; give up the file.
	const bool rules_read = cr.load(m_site_rules_path);
	if (!rules_read)
		cr = site_rules::defaults();
	keep_or_disown(rules_read, &m_site_rules_path, "The consent rules");
	m_consent->set_rules(cr);
	m_antiadblock->set_rules(cr);

	// **A tree that would not load must not be saved over -- but the session
	// still has to be able to save.** `m_tree_path` is assigned near the top
	// of this function because everything else here is derived from the
	// tree's directory, and every writer below is guarded by an `isEmpty()`
	// check on the path it uses.
	//
	// Clearing it was the first answer, and it was half right: it protected
	// the file and cost the session everything. Measured from use -- a tree
	// that would not open left a browser running for hours with every tab it
	// opened, moved and closed reaching nothing, and `main.cpp` cannot
	// recover that either, because its fallback retries only when the refused
	// path was not already the default.
	//
	// So give up the file and take another name beside it. The unreadable
	// tree is untouched, which was the whole point of refusing it, and this
	// session lands somewhere a person can find and rename.
	//
	// The load fails only when the file is there and could not be read; an
	// absent file is an ordinary first run and still succeeds. See
	// `tree_outline::load` for why the two had to be told apart, and for the
	// measurement that says an unreadable file is still replaceable.
	const bool ok = m_model->load(path);
	if (!ok) {
		m_tree_path = sidecar_path(path);
		if (m_status)
			m_status->showMessage(
			    QString("%1 could not be read, and is left as it is. This "
			             "session is being saved to %2 instead.")
			        .arg(path, QFileInfo(m_tree_path).fileName()), 0);
		qCritical("tree: %s could not be read; saving this session to %s",
		           qPrintable(path), qPrintable(m_tree_path));
	} else if (const int lost = m_model->last_unparsed(); lost > 0) {
		// **A partial read is the dangerous one, because everything looks
		// fine.** The tree opens, the tabs that parsed are all there, and the
		// next save writes back exactly what parsed -- so the lines that did
		// not are gone, silently, and the file that had them is already
		// overwritten by the time anybody wonders.
		//
		// Refusing the whole file would be worse: that loses every tab to
		// save a few lines, which is the trade the depth clamp already
		// declines. So keep the original beside itself, once, before the
		// first save can reach it, and say where it went. A copy costs a few
		// kilobytes; the alternative costs somebody their tabs.
		const QString kept = path + ".unparsed";
		const bool saved_copy = !QFileInfo::exists(kept) &&
		                         QFile::copy(path, kept);
		if (m_status)
			m_status->showMessage(
			    saved_copy
			      ? QString("%1 line(s) of %2 were not in a form this reads. "
			                 "The file as it was is kept at %3 — what is on "
			                 "screen is the rest.")
			            .arg(lost).arg(QFileInfo(path).fileName()).arg(kept)
			      : QString("%1 line(s) of %2 were not in a form this reads, "
			                 "and are not in what you see. Saving will drop "
			                 "them.").arg(lost).arg(QFileInfo(path).fileName()),
			    0);
		qWarning("tree: %d line(s) of %s did not parse%s", lost,
		          qPrintable(path),
		          saved_copy ? "; the original is kept alongside" : "");
	} else if (const int again = m_model->last_reminted(); again > 0) {
		// **Before the flattening branch, because this one is about identity
		// rather than shape.** A tab moved up is still the tab it was; a tab
		// whose id was minted again has lost whatever was filed under the old
		// name -- its state sidecar, its zoom, its place in the recently-used
		// list -- to the node that kept it. Saying so is the only way anybody
		// could connect a tab opening at the top of a page it had been part
		// way down to a file they edited by hand.
		if (m_status)
			m_status->showMessage(
			    QString("%1 tab(s) in %2 shared an id with another and have "
			             "been given new ones. The first of each pair keeps "
			             "what was saved under it.")
			        .arg(again).arg(QFileInfo(path).fileName()), 0);
		qWarning("tree: %d id(s) in %s were used more than once and have been "
		          "minted again", again, qPrintable(path));
	} else if (const int flat = m_model->last_flattened(); flat > 0) {
		// The accessor for this existed from the beginning and **nothing ever
		// called it** -- the header said the count was there "so the caller
		// can say so", and no caller did. A tree that quietly changed shape
		// on load is exactly what its comment describes as the kind of thing
		// somebody discovers much later and cannot explain, and it stayed
		// unexplainable because the sentence was never printed.
		if (m_status)
			m_status->showMessage(
			    QString("%1 tab(s) in %2 were nested deeper than this can "
			             "hold and have been moved up. Their nesting is not "
			             "kept; the tabs are.")
			        .arg(flat).arg(QFileInfo(path).fileName()), 0);
	}
	// After the nodes exist and before anything draws: the tree shows a count
	// from this, so restoring it later would flash a row that claimed no past
	// and then quietly gained one.
	// **The tree as it was found, before this session can touch it.** The
	// most valuable copy there is: everything after this point is a state
	// somebody may want to get back from, and this is the one state nothing
	// in this session has had a chance to spoil. Taken whether or not the
	// read was clean -- a partial parse is exactly when the original is worth
	// keeping, and `.unparsed` covers only the case that reported lost lines.
	if (ok) {
		backup_tree(path);
		m_last_backup_ms = QDateTime::currentMSecsSinceEpoch();
	}

	restore_histories();
	restore_view_state();
	// **Deferred, not inline.** Loading pages is the slowest thing this
	// program does and the window is not on screen yet, so warming here would
	// trade a blank window for a shorter wait later -- which is the complaint
	// this answers, arriving from the other direction.
	QTimer::singleShot(0, this, [this] { preload_recent_tabs(); });
	return ok;
}

// **Both of these, because `saveGeometry` records size and position.** Keeping
// only the resize would remember a window that had been dragged to another
// corner as still being in the old one, which looks less like a missing feature
// than like the restore being broken.
void main_window::moveEvent(QMoveEvent *event) {
	QWidget::moveEvent(event);
	save_view_soon();
}

void main_window::resizeEvent(QResizeEvent *event) {
	QWidget::resizeEvent(event);
	save_view_soon();
	update_layout_mode();
	layout_drawer();
}

// Where the drawer sits and how wide it is, in one place because three
// callers need it: a resize, a rotation, and the grip being dragged.
void main_window::layout_drawer() {
	if (!m_drawer_mode || !m_sidebar)
		return;
	// Keep the drawer the right size and where it belongs, whichever state it
	// is in -- a rotation while it is open must not leave it half off.
	//
	// **The dragged width wins where there is one**, clamped to the window it
	// is in: a profile carried from a tablet to a phone must not open a drawer
	// wider than the screen, and the formula is what a profile that has never
	// been dragged still gets.
	const int fitted = qMin(int(width() * 0.82), 420);
	const int w = m_drawer_width > 0
	                  ? qBound(160, m_drawer_width, width() - 48)
	                  : fitted;
	const int top = m_splitter ? m_splitter->y() : 0;
	m_sidebar->resize(w, height() - top - (m_status ? m_status->height() : 0));
	m_sidebar->move(m_drawer_open ? 0 : -w, top);
	if (m_drawer_grip) {
		// Along the inside of the right edge, full height, and raised so the
		// tree cannot take the press.
		//
		// **Standing clear of the scrollbar, which is on that edge too.** The
		// raise is what makes the drag work and it is exactly what would take
		// a scrollbar's presses away: a phone with more tabs than fit puts a
		// vertical bar at the right of the tree, and the first version of this
		// sat on top of it -- grip 458..471 over a bar at 453..466, so
		// dragging the bar resized the drawer instead of scrolling it. A
		// person with enough tabs to need the bar is exactly the person who
		// has the drawer open.
		//
		// So the grip steps inside the bar while the bar is there. It costs a
		// sliver of each row's right end, which is a count rather than
		// anything you press, and it costs nothing at all when the tree fits.
		//
		// **The bar's own width, asked after the layout that shows it.** The
		// first attempt asked `isVisible()` inline from `rangeChanged` and got
		// "no" every time, because Qt shows the bar in the layout that
		// follows -- so the grip never moved. The second measured the
		// viewport's right edge instead, which is accurate and also inset by
		// the tree's frame, leaving five undraggable pixels at the one place a
		// finger aims. The queued connection below is what makes the simple
		// question answerable, and the simple question is the right one.
		// Three arrangements were tried and the numbers are why this one:
		// subtracting the bar's WIDTH from the drawer's assumes the tree
		// reaches the drawer's edge, and it does not -- the sidebar holds it
		// six pixels in, so the grip landed at 444..457 across a bar at
		// 453..466 and still took its presses. Asking where the bar IS
		// answers for whatever the layout did.
		const int grip = k_drawer_grip_width;
		QScrollBar *const bar = m_tree ? m_tree->verticalScrollBar() : nullptr;
		int right = w;
		if (bar && bar->isVisible()) {
			const int at = bar->mapTo(m_sidebar, QPoint(0, 0)).x();
			if (at > grip && at <= w)
				right = at;
		}
		m_drawer_grip->setGeometry(qMax(0, right - grip), 0, grip,
		                            m_sidebar->height());
		m_drawer_grip->raise();
	}
}

void main_window::update_layout_mode() {
	const bool narrow = width() < k_drawer_threshold;
	if (narrow == m_drawer_mode || !m_sidebar || !m_splitter)
		return;
	m_drawer_mode = narrow;

	// **The empty page told people to use something that was not on screen.**
	// At this width the tree is an overlay behind the drawer button, so "select
	// a tab from the tree" names a thing the window is not showing -- and the
	// button that reveals it had just appeared, unexplained, in a toolbar the
	// person had been using without it.
	refresh_placeholder_text();

	if (narrow) {
		// Out of the splitter and on top of the window. The stack then takes
		// the whole width, which is the entire point: a page on a phone gets
		// the screen rather than a third of it.
		m_sidebar->setParent(this);
		m_sidebar->setAutoFillBackground(true);
		m_sidebar->raise();
		// **The handle the splitter used to provide.** A pane has one and an
		// overlay does not, so the edge that was draggable a pixel ago stops
		// being draggable when the window narrows -- which is what "I can't
		// resize the right side of the tab window when in mobile mode"
		// describes. Made once and kept: it belongs to the sidebar, which
		// survives both directions of the switch.
		if (!m_drawer_grip) {
			m_drawer_grip = new QWidget(m_sidebar);
			m_drawer_grip->setObjectName("drawer_grip");
			m_drawer_grip->setCursor(Qt::SizeHorCursor);
			// **It draws a handle now, and the earlier reasoning was half an
			// answer.** This said "nothing is drawn: a line of chrome on a
			// 360-pixel screen is a line of page lost", which is true of a
			// full-height rule and was the wrong conclusion. The report that
			// started this was "I can't resize the right side of the tab
			// window when in mobile mode" -- and making it draggable answers
			// only half of that, because an invisible drag target is one
			// nobody discovers. A person who could not resize it still has no
			// way to learn that they now can.
			//
			// So: a short bar, in the strip already reserved, costing no
			// layout at all. Full height would be the line of chrome; forty
			// pixels in the middle is a handle, which is what every other
			// splitter on a desktop draws and what a thumb goes looking for.
			m_drawer_grip->installEventFilter(this);
		}
		m_drawer_grip->setParent(m_sidebar);
		m_drawer_grip->show();
		set_drawer_open(false, false);
		m_sidebar->show();
		layout_drawer();
	} else {
		// Back where it came from, at the position it had. The grip goes with
		// it -- hidden rather than destroyed, because the window can be
		// narrowed again and a splitter pane has its own handle.
		if (m_drawer_grip)
			m_drawer_grip->hide();
		m_splitter->insertWidget(0, m_sidebar);
		m_sidebar->move(0, 0);
		// Back in the splitter it is on screen again, so it takes the keyboard
		// back too -- a drawer that was shut when the window widened would
		// otherwise leave the pane permanently unreachable by Tab.
		m_sidebar->setEnabled(true);
		// This path does not go through `set_drawer_open` -- `m_drawer_mode`
		// is already false above, so it would return at its guard -- and the
		// drawer is gone, so nothing it was covering is covered any more.
		set_drawer_cover(false);
		// **Whether the tree was on screen a moment ago**, captured before
		// the flag is cleared, because it decides something below.
		const bool was_showing = m_drawer_open;
		m_drawer_open = false;
		// Whatever it was before the window was narrowed. A window dragged
		// wide again should show the tree it was showing, and one that had it
		// hidden should not have it reappear because the width changed.
		m_sidebar->setVisible(m_tree_visible);
		if (m_tree_visible)
			m_splitter->setSizes({m_tree_width,
			                       qMax(400, width() - m_tree_width)});
		// **Only when the tree was hidden and is now shown.** A shut drawer
		// becoming a pane is exactly that, and it arrived at whatever scroll
		// position it was left at -- measured, the current row at y=665 in a
		// 573-tall viewport.
		//
		// An OPEN drawer becoming a pane is not: the tree was on screen the
		// whole time, somebody may have scrolled it deliberately a moment
		// ago, and moving it under them would be the surprise rather than the
		// fix. Widening a window is not a request to go anywhere.
		if (m_tree_visible && !was_showing && m_tree)
			m_tree->reveal_current();
	}
	// The drawer starts closed and the pane starts as it was, so the button
	// has to agree with whichever one is now on screen.
	if (m_drawer_action)
		m_drawer_action->setChecked(narrow ? false : m_tree_visible);
}

void main_window::set_tree_visible(bool visible) {
	if (m_drawer_action)
		m_drawer_action->setChecked(visible);
	if (m_drawer_mode) {
		set_drawer_open(visible);
		return;
	}
	if (!m_sidebar || !m_splitter)
		return;
	m_tree_visible = visible;
	if (!visible) {
		// Remembered before hiding, or the width is gone by the time anybody
		// asks for it back: a hidden splitter pane reports zero.
		const int was = m_splitter->sizes().value(0);
		if (was > 0)
			m_tree_width = was;
		m_sidebar->hide();
	} else {
		m_sidebar->show();
		m_splitter->setSizes({m_tree_width, qMax(400, width() - m_tree_width)});
		// The pane has the same fault as the drawer: it comes back at
		// whatever scroll position it was hidden at, which need not be
		// anywhere near the tab in front of you.
		if (m_tree)
			m_tree->reveal_current();
	}
	save_view_soon();
}

bool main_window::eventFilter(QObject *watched, QEvent *event) {
	// **The way out of a page's fullscreen** (#page-fullscreen-in-place):
	// Esc and F11 from anything in this window, before the page can keep
	// them; F only once it reaches the window, which is when the page had
	// no use for it -- a player's own F and a letter typed into a field
	// stay the page's, as in mplayer and most players.
	if (m_fs_in_place && event->type() == QEvent::KeyPress && watched->isWidgetType() &&
	    static_cast<QWidget *>(watched)->window() == this) {
		const auto *ke = static_cast<QKeyEvent *>(event);
		const bool plain = !(ke->modifiers() & ~Qt::KeypadModifier);
		// Let go by the page: Qt WebEngine hands a key the page did not use
		// to the engine view's parent, which is our wrapper -- `widget()` --
		// and it goes up from there. The page's own press lands deeper, on
		// the engine's input widget, and is never this.
		auto *at = static_cast<QWidget *>(watched);
		QWidget *page = m_fs_view ? m_fs_view->widget() : nullptr;
		const bool let_go = page && (at == page || at->isAncestorOf(page));
		if (ke->key() == Qt::Key_Escape || ke->key() == Qt::Key_F11 ||
		    (let_go && ke->key() == Qt::Key_F && plain)) {
			leave_page_fullscreen(true);
			return true;
		}
	}
	// **A tap anywhere but the address editor and its list closes it.** The
	// page under it is a picture in a label, and a label takes no focus -- so
	// tapping the page left the editor open and the page hidden (emulator,
	// 2026-10-30). Queued, so the press still reaches what it was for.
	if (m_editor_panel && m_editor_panel->isVisible() &&
	    (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::TouchBegin) &&
	    watched->isWidgetType()) {
		QWidget *w = static_cast<QWidget *>(watched);
		const bool inside = w == m_editor_panel || m_editor_panel->isAncestorOf(w) ||
		                    (m_suggest_list && (w == m_suggest_list || m_suggest_list->isAncestorOf(w)));
		// At once on the menu bar: queued, the editor's focus and the keyboard
		// went after the menu had opened and took it with them, leaving its
		// title lit over nothing (emulator, 2026-11-05).
		if (!inside && qobject_cast<QMenuBar *>(w))
			close_address_editor();
		else if (!inside)
			QTimer::singleShot(0, this, [this] { close_address_editor(); });
	}
	// **The drawer's right edge, which had no handle at all.** In drawer mode
	// the sidebar is an overlay rather than a splitter pane, so the splitter's
	// handle is not there to drag -- reported from use as "I can't resize the
	// right side of the tab window when in mobile mode", and the width was a
	// formula recomputed on every resize.
	//
	// Filtered here rather than subclassed: the grip is a plain `QWidget` whose
	// only job is to be dragged, and three event types is less than a class.
	// The width is stored in window coordinates because that is what
	// `resizeEvent` positions with, and the press is remembered so the drag is
	// relative -- tracking the absolute pointer instead makes the edge jump to
	// the finger on the first move.
	if (m_drawer_grip && watched == m_drawer_grip) {
		if (event->type() == QEvent::Paint) {
			// **Palette colours, not a picked grey.** `harmonization.md`
			// settles that a program detects whether the desktop is dark and
			// paints its own scheme rather than sampling the desktop's hue --
			// and the ground here is the drawer's own, so `Mid` against
			// `Window` is a pair the style already guarantees is visible in
			// both schemes. A literal grey is how an earlier control in this
			// tree ended up dark-on-dark.
			QPainter p(m_drawer_grip);
			p.setRenderHint(QPainter::Antialiasing, true);
			const int w = m_drawer_grip->width();
			const int h = m_drawer_grip->height();
			// Forty pixels or a third of the drawer, whichever is smaller, so
			// a short window gets a proportionate mark rather than a rule.
			const int bar = qMin(40, h / 3);
			const int thick = 3;
			const QRectF at((w - thick) / 2.0, (h - bar) / 2.0, thick, bar);
			p.setPen(Qt::NoPen);
			// **`Shadow`, chosen by measuring rather than by eye.** Against
			// this palette's `Window` the shading roles come out Mid 1.73:1,
			// Dark 2.30:1, Shadow 3.95:1, and WindowText 18.26:1. WCAG 2.1
			// asks 3:1 of a user-interface component, which rules out the
			// first two -- and Mid was the first choice, so the number is why
			// this is not it. WindowText clears the floor and is full black:
			// that is a mark that reads as content rather than as chrome, on
			// a strip beside somebody's tabs.
			p.setBrush(m_drawer_grip->palette().color(QPalette::Shadow));
			p.drawRoundedRect(at, thick / 2.0, thick / 2.0);
			return true;
		}
		if (event->type() == QEvent::MouseButtonPress) {
			auto *m = static_cast<QMouseEvent *>(event);
			m_grip_from  = m->globalPosition().toPoint().x();
			m_grip_width = m_sidebar ? m_sidebar->width() : 0;
			return true;
		}
		if (event->type() == QEvent::MouseMove && m_sidebar) {
			auto *m = static_cast<QMouseEvent *>(event);
			const int by = m->globalPosition().toPoint().x() - m_grip_from;
			// **Bounded on both sides, and the lower bound is not zero.** A
			// drawer narrower than its own toolbar is one nobody can grab
			// again, and one wider than the window leaves no page to tap on to
			// close it -- which is the only way back on a phone.
			m_drawer_width = qBound(160, m_grip_width + by, width() - 48);
			layout_drawer();
			save_view_soon();
			return true;
		}
	}


#ifdef Q_OS_ANDROID
	// **Press only.** Consuming the release as well is not needed and would be
	// one more thing to get wrong; Qt raises the activity's back handling from
	// the press, so refusing that is enough to keep the browser open.
	if (event->type() == QEvent::KeyPress) {
		auto *key = static_cast<QKeyEvent *>(event);
		if (key->key() == Qt::Key_Back && handle_back())
			return true;
	}

	// **A tap outside a popup closes it**, which Qt does for itself on a desktop
	// and does not do here.
	//
	// A `Qt::Popup` grabs the mouse and dismisses itself on a press outside its
	// own rectangle -- that is how every combo-box drop-down and every menu is
	// closed with a click elsewhere. On Android that grab does not produce the
	// press this needs, so drop-downs stayed open until something else was
	// tapped and the shield had no way out at all short of the Back button.
	// Reported from the phone as exactly that, twice: "drop down lists don't
	// close when tapping outside them" and "no button to close shield menu".
	//
	// `activePopupWidget` is the innermost one, so a drop-down inside the shield
	// closes first and the shield closes on the next tap -- the order somebody
	// expects, rather than both vanishing together.
	if (event->type() == QEvent::MouseButtonPress) {
		if (QWidget *popup = QApplication::activePopupWidget()) {
			auto *mouse = static_cast<QMouseEvent *>(event);
			if (!popup->geometry().contains(mouse->globalPosition().toPoint())) {
				popup->close();
				return true;
			}
		}
	}

	// **Tapping beside the drawer closes it**, which is what every drawer does
	// and what this one did not. A `QMenu` gets this from Qt for nothing --
	// `Qt::Popup` grabs the mouse and closes itself on a press outside -- but
	// the tab drawer is an ordinary widget slid into place, so nothing was
	// dismissing it and the only way out was the button it came from.
	//
	// The press is consumed, so the first tap closes the drawer and does not
	// also press whatever was under it. That is the same bargain a scrim makes
	// everywhere else: while the drawer is open the rest of the window is a way
	// of closing it rather than a set of controls.
	if (event->type() == QEvent::MouseButtonPress && m_drawer_open && m_sidebar) {
		auto *mouse = static_cast<QMouseEvent *>(event);
		const QPoint global = mouse->globalPosition().toPoint();
		QWidget *hit = QApplication::widgetAt(global);
		const bool in_drawer = hit && (hit == m_sidebar || m_sidebar->isAncestorOf(hit));
		// Only presses that land on this window: a press in a dialog or a menu
		// over the top is that widget's business, not the drawer's.
		const bool ours = hit && (hit == this || isAncestorOf(hit));
		// **Not the status bar**, which the drawer does not cover and which
		// holds controls a person reaches for while it is open: the Undo
		// offered after deleting a tab from the drawer was the first, and on
		// the emulator the tap on it closed the drawer instead and the offer
		// ran out (2026-11-03).
		const bool in_status = hit && m_status &&
		                       (hit == m_status || m_status->isAncestorOf(hit));
		// **Nor the menu bar, which it does not cover either.** A tap on File
		// shut the drawer and opened nothing, so every menu took two taps from
		// here (emulator, 2026-11-05). The drawer shuts and the press carries on.
		if (ours && !in_drawer && !in_status) {
			set_drawer_open(false);
			return !qobject_cast<QMenuBar *>(hit);
		}
	}
#endif
	return QWidget::eventFilter(watched, event);
}

bool main_window::handle_back() {
	// **A page's fullscreen, or kiosk, before anything else** -- it is what
	// covers the screen. A fullscreen video was missing from this list, so
	// Back fell through every step and left the app, where every phone
	// player leaves fullscreen (2026-11-02, seen on the emulator). A locked
	// kiosk keeps Back: not leaving is what locked means, and closing the
	// app would be the same escape by another door.
	// A page's fullscreen in this window (the desktop's, a mouse's Back
	// button) is left the same way (#page-fullscreen-in-place).
	if (m_fs_in_place) {
		leave_page_fullscreen(true);
		return true;
	}
	if (m_kiosk && m_kiosk->active()) {
		if (m_page_fullscreen || settings_store::kiosk().allow_escape)
			toggle_kiosk();
		return true;
	}
	// **A popup first, because it is the thing in front of everything else.**
	// `activePopupWidget` is any `Qt::Popup` -- every menu, every combo-box
	// drop-down. Closing it is what Back means while one is open, and it was
	// closing the browser instead.
	if (QWidget *popup = QApplication::activePopupWidget()) {
		popup->close();
		return true;
	}
	// Then a dialog. Rejected rather than accepted: Back is a way out, not a
	// way of agreeing to something, and every dialog in this project treats a
	// dismissal as the safe answer.
	if (QWidget *modal = QApplication::activeModalWidget()) {
		if (auto *dlg = qobject_cast<QDialog *>(modal))
			dlg->reject();
		else
			modal->close();
		return true;
	}
	// **And a window that is not modal.** Downloads, the media list and the
	// Annoyed report stay open beside the page by design, which on a phone
	// means over it, filling the screen, and `activeModalWidget` does not see
	// them: Back went past to the page underneath, and the only way out was the
	// window's own Close (emulator, 2026-11-05). The active one first.
	{
		QDialog *open = qobject_cast<QDialog *>(QApplication::activeWindow());
		if (!open || open->parent() != this)
			for (QDialog *d : findChildren<QDialog *>(Qt::FindDirectChildrenOnly))
				if (d->isVisible())
					open = d;
		if (open && open->isVisible()) {
			open->reject();
			return true;
		}
	}
	// The address editor, which covers the window while somebody types: a
	// panel of this window rather than a dialog, so neither test above sees
	// it, and Back went past it to the page or out of the app.
	if (m_editor_panel && m_editor_panel->isVisible()) {
		close_address_editor();
		return true;
	}
	// The tab drawer, which is over the page in the same sense.
	if (m_drawer_open) {
		set_drawer_open(false);
		return true;
	}
	// Then the page's own history, which is what Back means to somebody
	// browsing and is the reason the button exists.
	if (web_view_backend *v = current_view()) {
		if (v->can_go_back()) {
			go_back();
			return true;
		}
	}
	// **Then up the tree** (architecture sec 19.4: "web history, then close
	// the drawer, then go up the tree -- never insta-quit"). A tab opened from
	// another is filed under it, so a tab with no history left goes back to
	// the tab it came from, as Back does in every phone browser. This step was
	// missing: Back on a fresh child tab left the app.
	if (web_view_backend *v = current_view()) {
		node *n = m_model->node_by_id(m_views_by_id.key(v));
		if (n && n->parent && !n->parent->is_folder() && !n->parent->url.isEmpty()) {
			open_node(n->parent);
			return true;
		}
	}
	// Nothing left to undo. Not consumed, so Android does what it does with an
	// unhandled Back -- which at the root of a browser is the right thing.
	return false;
}

void main_window::refresh_placeholder_text() {
	if (!m_placeholder)
		return;

	// **Nothing at all while the drawer is open, and the reason is not
	// tidiness.** With no tab open the page area holds a hint saying "the list
	// of tabs is behind the button left of the address bar". The drawer *is*
	// that list and it covers the left of the window, so while it is open the
	// sentence advises somebody to do the thing they have just done -- and
	// only its right-hand end is still on screen to say so. Photographed at
	// 360 pixels it read "lress bar." floating beside the drawer: not a label
	// anybody can act on, and not obviously text at all.
	//
	// Emptied rather than hidden. `m_placeholder` is a page of `m_stack`, so
	// its visibility belongs to the stack; calling `setVisible` on a stacked
	// widget fights whichever page the stack means to show, and the failure
	// would be a placeholder drawn over a live page rather than a clipped
	// sentence beside a drawer. The text is what renders, so the text is what
	// this changes.
	//
	// Not re-centred in the uncovered strip either: that strip is narrower
	// than the sentence, and the sentence has nothing left to say while the
	// drawer is open.
	if (m_drawer_mode && m_drawer_open) {
		m_placeholder->setText(QString());
		return;
	}
	// **And nothing while a search is hiding the tree it names.** With a
	// filter that matches nothing, the tree says "Nothing matches that search.
	// Clear the box above to see the whole tree again" -- correct, and in the
	// right place -- while the page area went on saying "Select a tab from the
	// tree" beside it. There is no tab to select: the instruction names an
	// action the window is not currently offering, which is the same fault as
	// the drawer hint above, arrived at from the other direction.
	//
	// Suppressed rather than reworded, because the tree already owns the
	// explanation and two messages about one empty list is one more than
	// anybody needs. Only while a search is responsible: an empty tree with no
	// search is a different state and not one this hides.
	if (m_search && !m_search->text().trimmed().isEmpty() &&
	    m_proxy && m_proxy->rowCount() == 0) {
		m_placeholder->setText(QString());
		return;
	}
	// **The empty page told people to use something that was not on screen.**
	// At drawer width the tree is an overlay behind the drawer button, so
	// "select a tab from the tree" names a thing the window is not showing --
	// and the button that reveals it had just appeared, unexplained, in a
	// toolbar the person had been using without it.
	m_placeholder->setText(m_drawer_mode
	    ? "No tab open.\n\nThe list of tabs is behind the button at the left "
	       "end of the toolbar."
	    : "Select a tab from the tree");
}

void main_window::set_drawer_cover(bool covered) {
	// Only the find bar for now. The page stack is the other thing under the
	// drawer and is deliberately not here: disabling it reaches the engine
	// view, whose focus and compositing are the backend's, and `set_obscured`
	// is the channel that exists for telling the page.
	if (m_find)
		m_find->setEnabled(!covered);
}

void main_window::set_drawer_open(bool open, bool animate) {
	if (!m_drawer_mode || !m_sidebar)
		return;
	m_drawer_open = open;
	// **Synced here rather than at the button**, because this is not the only
	// way the drawer closes: a tap on the page closes it, and so does Back on
	// Android. A toggle that only learns about the presses somebody makes on
	// it is the shape this tree has met before -- two consumers of one state
	// and only the obvious one wired.
	if (m_drawer_action)
		m_drawer_action->setChecked(open);

	// **Tell the page it is being covered.** On a backend Qt draws, this is a
	// no-op and the stacking below is the whole story. On Android the page is
	// a native View in the Activity, composited above everything Qt paints, so
	// the drawer slides out underneath it and cannot be seen -- correctly
	// positioned, correctly sized, `isVisible()` true, and behind the web
	// view. Measured on an SM-N960F: with no page open the tree appeared, with
	// one open it did not, and the log said x=0 337x703 visible=1 both times.
	//
	// The page comes back only once the drawer has finished sliding away, or
	// it reappears over a drawer still in motion and the animation reads as
	// the tree vanishing rather than closing.
	if (web_view_backend *v = current_view()) {
		if (open)
			v->set_obscured(true);
		else if (!animate)
			v->set_obscured(false);
	}

	// **Focus is the third consumer of this state, and it was not wired.**
	//
	// The note above says two consumers and only the obvious one; keyboard
	// focus is the one that was still missing, and it fails in both
	// directions. Measured on a 360-wide phone:
	//
	//     open    drawer 0,61 295x557 covers the find bar at 0,587 360x31,
	//             and `find_input` KEEPS focus -- so what is typed goes to a
	//             field the drawer is standing in front of, while the tree
	//             the drawer was opened for gets none of it.
	//     close   the sidebar moves to x=-295, fully off screen, and focus
	//             stays inside it.
	//
	// The second is the ordinary path rather than a corner: picking a tab is
	// what closes the drawer, so every tab chosen on a phone left the
	// keyboard talking to a tree nobody can see.
	//
	// Opening gives the tree focus, which is what the drawer was opened for
	// and makes the arrow keys work on it without a second tap. Closing hands
	// focus back the way the find bar already does -- to the page, and to the
	// address bar when there is no page -- but only when the sidebar is
	// holding it, so a drawer closed while somebody was typing somewhere else
	// does not steal it.
	if (open) {
		// **Enabled first, because `setFocus` on a disabled widget does
		// nothing.** Taking the shut drawer out of the tab chain below is
		// what made this ordering matter: the handover was written when the
		// sidebar was always enabled, and with the enable left further down
		// it silently stopped working -- the keyboard stayed on the find
		// bar, which is the fault the handover exists to fix.
		m_sidebar->setEnabled(true);
		// **And the find bar goes the other way, for the same reason.**
		//
		// The drawer covers it -- 0,61 295x557 over a bar at 0,587 360x31 --
		// and covering it is not enough: measured with both open, Tab walked
		// out of the drawer and into the find input and its three buttons,
		// all of them behind the drawer. That is this section's own fault
		// with the two widgets swapped, the covered one on screen and the
		// cover over it.
		//
		// The drawer is treated as modal everywhere else here -- Escape
		// closes it, a tap outside closes it -- so the keyboard leaving it
		// for something it is standing in front of contradicts what the rest
		// of the code says it is.
		//
		// **The page stack is deliberately not disabled with it.** It is the
		// other thing the drawer covers, and disabling it reaches the engine
		// view, whose focus and compositing are the backend's business --
		// `set_obscured` above is how the page is told instead. The find bar
		// is this project's own widget and safe to take out of the chain.
		set_drawer_cover(true);
		// **Show the tab you are on.** The tree keeps the scroll position it
		// was left at, so a drawer opened after somebody had browsed the list
		// showed a tree scrolled somewhere the current tab is not -- measured
		// at 40 tabs, current row at y=665 in a 493-tall viewport.
		if (m_tree)
			m_tree->reveal_current();
		// Focus to whichever list is up: the flat one stands in the tree's
		// place, and focus in a hidden widget is keys going nowhere.
		if (m_flat && m_flat->isVisibleTo(m_flat->parentWidget()))
			m_flat->setFocus(Qt::OtherFocusReason);
		else if (m_tree)
			m_tree->setFocus(Qt::OtherFocusReason);
	} else {
		// Handed back when the drawer shuts, and before the handover below,
		// so a find bar that was open is usable again immediately.
		set_drawer_cover(false);
		QWidget *const had = QApplication::focusWidget();
		if (had && m_sidebar->isAncestorOf(had)) {
			web_view_backend *v = current_view();
			if (v && v->widget())
				v->widget()->setFocus(Qt::OtherFocusReason);
			else if (m_address_editor)
				// Not the address: focus there opens the editor over the
				// toolbar, for a person who only closed the drawer.
				m_stack->setFocus(Qt::OtherFocusReason);
			else if (m_address)
				m_address->setFocus(Qt::OtherFocusReason);
		}
	}

	// The hint behind the drawer is now both wrong and unreadable; see
	// refresh_placeholder_text().
	refresh_placeholder_text();

	// **A closed drawer is off the screen and was still in the tab chain.**
	//
	// Closing moves the sidebar to `-w`; it stays `isVisible()`, because
	// nothing hid it, so Qt goes on offering its children to Tab. Measured
	// from the address bar on a 360-wide window with the drawer shut, one Tab
	// landed in the tree -- invisible, 295 pixels off the left edge, holding
	// the keyboard.
	//
	// That is the same fault the focus handover above fixes, arriving by the
	// other road: the handover covers the moment the drawer closes, and this
	// covers every moment afterwards. Fixing one and not the other leaves a
	// window that behaves correctly when the drawer shuts and wrongly on the
	// next Tab.
	//
	// `setEnabled(false)` takes the whole subtree out of the chain, which is
	// what `setFocusPolicy` on the container would not do. It is applied when
	// the drawer has finished sliding rather than at the start, so the tree
	// is not drawn greyed on its way out.
	const int w = m_sidebar->width();
	const int to = open ? 0 : -w;
	if (!animate) {
		m_sidebar->move(to, m_sidebar->y());
		if (!open)
			m_sidebar->setEnabled(false);
		return;
	}
	if (!m_drawer_anim)
		m_drawer_anim = new QPropertyAnimation(m_sidebar, "pos", this);
	m_drawer_anim->stop();
	m_drawer_anim->setDuration(180);
	m_drawer_anim->setEasingCurve(QEasingCurve::OutCubic);
	m_drawer_anim->setStartValue(m_sidebar->pos());
	m_drawer_anim->setEndValue(QPoint(to, m_sidebar->y()));
	// Restore the page when the close animation ends. `SingleShotConnection`
	// because a new connection is made on every toggle and they would
	// otherwise accumulate, each one firing on somebody else's animation.
	if (!open) {
		connect(m_drawer_anim, &QPropertyAnimation::finished, this, [this] {
			web_view_backend *v = m_drawer_open ? nullptr : current_view();
			if (v && !(m_suggest_list && m_suggest_list->isVisible()))
				v->set_obscured(false);
			// Guarded the same way, so a drawer reopened mid-slide is not
			// disabled by the animation it interrupted.
			if (!m_drawer_open && m_sidebar)
				m_sidebar->setEnabled(false);
		}, Qt::SingleShotConnection);
	}
	m_drawer_anim->start();
	if (open)
		m_sidebar->raise();
}

web_view_backend *main_window::current_view() const {
	// Linear over at most `live_view_cap()` entries, which beats keeping a
	// second piece of state in sync with the stack.
	QWidget *w = m_stack->currentWidget();
	for (web_view_backend *v : m_views_by_id)
		if (v->widget() == w)
			return v;
	return nullptr;
}

// **A folder has no page; an empty tab does.** This used to refuse any node
// with an empty url, which quietly took `new_tab` with it: `add_tab` makes a
// row with no address on purpose -- that is what a new tab *is* -- so opening
// one returned here having done nothing.
//
// Nothing said so. The row appeared in the tree, and the stack kept showing the
// previous tab, so `current_view()` -- which reads the stack rather than the
// tree -- went on answering with the tab before. `new_tab` then focuses the
// address bar, inviting an address, and `navigate_to_address` loaded it into
// whatever was showing. That is one defect wearing both of the reported
// symptoms: the new row keeps the title `add_tab` gave it because no page ever
// loads into it, and the address typed for it opens somewhere else.
//
// So the guard is about being a *folder*, which is the thing that genuinely has
// no page, and an empty tab opens `about:blank` -- already this tree's spelling
// for "no address yet", the properties dialog having used it as the address
// placeholder since before this.
void main_window::open_node(node *n, bool load_now) {
	if (!n || n->is_folder())
		return;

	n->last_seen = QDateTime::currentDateTime();

	// **Built or found, and not shown.** `ensure_view` is the half of this
	// that is about the view; everything below is about the chrome, which is
	// why a background tab can have the first without the second.
	web_view_backend *view = ensure_view(n, load_now);
	if (!view)
		return;

	n->type = node_type::open_tab;
	m_model->refresh_node(n);
	apply_zoom(view, n->id);
	m_stack->setCurrentWidget(view->widget());
	// A page brought up under an open drawer stays covered: on Android it is
	// composited above the drawer, which would otherwise vanish behind it.
	if (m_drawer_mode && m_drawer_open)
		view->set_obscured(true);
	// The tree follows the page. Without this the highlight stayed on whatever
	// was last clicked, so the row that was showing and the row that looked
	// selected were different rows -- and `selected_parent()` reads the second
	// one to decide where the next new tab is filed.
	if (m_tree)
		m_tree->show_node(n);
	// **And so does the flat list**, for the same reason: a tab reached by
	// Ctrl+PageDown or from the tree left the list's highlight on the row
	// last clicked there.
	if (m_flat && m_flat_sort && m_flat_proxy) {
		const QModelIndex at = m_flat_sort->mapFromSource(
		  m_flat_proxy->mapFromSource(m_model->index_for_node(n)));
		if (at.isValid()) {
			m_flat->setCurrentIndex(at);
			m_flat->scrollTo(at);
		} else {
			m_flat->clearSelection();
		}
	}
	// Everything the chrome asserts belongs to the page in front of you: the
	// bar would otherwise report the last tab's load against this one, the
	// button would offer to stop a load that is not this tab's, and the find
	// count would claim matches from a page this is not.
	sync_page_context();
	update_address(view->url().toString(), /*force=*/true);
	page_changed();
	touch_lru(n->id);
	enforce_live_cap(n->id);
	mark_dirty();
	update_status();
}

// **This node's live view, built if it has none, and never shown.**
//
// Split out of `open_node` so that a tab can be given a view and a page
// without being brought to the front. `open_node` is "load it and show it";
// this is the loading half and `preload_node` is the other caller.
//
// The split is an extraction and nothing else: every line below was
// `open_node`'s, in this order, and the `return`s in it are all inside
// lambdas -- checked before the move, because one at this function's own
// level would have changed from "stop opening the tab" to "hand back no
// view", which the caller would then read as a failure.
// Every row that could hold a page, in tree order.
//
// **Not `collect_open_tabs`, and the difference is the whole point.** That one
// gathers tabs that are open or suspended, for the strip and for cycling --
// it deliberately leaves out `unopened_tab`, which is precisely the kind this
// warms. Sharing it would have warmed only the tabs that were already loaded.
static void collect_loadable_tabs(node *p, QList<node *> &out) {
	for (node *k : p->children) {
		if (!k->is_folder())
			out << k;
		collect_loadable_tabs(k, out);
	}
}

// **The tabs most recently used, warmed after a restore.**
//
// This is where the reported problem bites hardest: a restored session is
// entirely rows, so the first visit to each tab pays its whole fetch, and on
// a site that answers slowly that is the wait. Warming the ones a person was
// last in makes the common case a switch rather than a load.
//
// **Ordered by `last_seen`, descending**, which is the only ordering that
// means anything here -- the tree's own order is where tabs live, not when
// they were used, and warming the top of the tree would warm whatever happens
// to be filed first.
void main_window::preload_recent_tabs() {
	if (!m_model || !m_warm_tabs || !settings_store::preload_background_tabs())
		return;
	// **One slot left free for the tab the person opens next.** Filling the
	// cap would mean the very first click goes over it, evicting a warmed
	// view and writing its state blob -- churn bought with the work that was
	// supposed to save time. With a cap of one there is no headroom at all,
	// which is the honest answer rather than a special case.
	const int room = live_view_cap() - 1 - int(m_views_by_id.size());
	if (room <= 0)
		return;

	QList<node *> rows;
	collect_loadable_tabs(m_model->root(), rows);
	std::sort(rows.begin(), rows.end(), [](const node *a, const node *b) {
		return a->last_seen > b->last_seen;
	});
	int warmed = 0;
	for (node *n : rows) {
		if (warmed >= room)
			break;
		// **Only a tab somebody has been in**: seen after it was made. One
		// never looked at since -- the example's, a link filed for later --
		// is not "where the person was", and loading it uninvited is the
		// browser fetching sites nobody asked for (2026-12-11).
		if (!(n->last_seen > n->created))
			continue;
		const int before = int(m_views_by_id.size());
		preload_node(n);
		// **Counted from what happened, not from what was attempted.**
		// `preload_node` declines a folder, a magnet row, an empty url and a
		// tab that is already live, so counting calls would stop the warm-up
		// early on a tree full of rows it skipped.
		if (int(m_views_by_id.size()) > before)
			++warmed;
	}
	if (warmed > 0)
		qInfo("tabs: warmed %d background tab(s) into a cap of %d",
		       warmed, live_view_cap());
}

// **A background tab, loaded before anybody asks for it.**
//
// The reported problem: a row that never took the foreground has no view, so
// nothing is fetched until it is clicked -- and on a site that takes seconds
// to answer, the click is where the whole wait lands. Nothing was wrong with
// the tab; it had simply never been asked to do anything.
//
// Four refusals, and each is about not making the cure worse than the
// complaint.
void main_window::preload_node(node *n) {
	if (!n || n->is_folder())
		return;
	if (!settings_store::preload_background_tabs())
		return;
	if (m_views_by_id.contains(n->id))
		return;            // already live; nothing to warm
	// **Only into headroom the cap already allows.** Going over it would have
	// `enforce_live_cap` evict somebody's least-recently-used page to make
	// room for one nobody has asked for -- trading a page in use for a guess,
	// which is worse than the wait it saves. The budget is the person's
	// already: it is the live-views setting.
	if (m_views_by_id.size() >= live_view_cap())
		return;
	// A row with nothing to fetch gains nothing from a view, and a magnet row
	// would hand its url back to the scheme handler and start the download
	// again -- the defect `open_new_window` records, which a preloader would
	// otherwise reintroduce by a new route.
	const QUrl target = n->url.isEmpty() ? QUrl()
	                                      : QUrl::fromUserInput(n->url);
	if (target.isEmpty() || !renders_as_page(target))
		return;
	if (!ensure_view(n, /*load_now=*/true))
		return;

	// **`open_tab` is the honest type**, because this tree's vocabulary says
	// what a row HAS rather than where it is: `unopened_tab` means no view,
	// `suspended_tab` means a view written to a blob, and `open_tab` means a
	// live one. A preloaded row has a live view and is not in front, and the
	// second half is not what the type records.
	n->type = node_type::open_tab;
	m_model->refresh_node(n);
	// **`last_seen` is deliberately NOT touched.** It is what the startup
	// warm-up sorts by and what a person reads as "when I was last here";
	// moving it because the browser loaded something would make every
	// preloaded tab look recently visited and push the real answer out.

	// **The back of the LRU, not the front.** `touch_lru` is for a tab
	// somebody used. A preloaded one must be the first evicted, or warming up
	// would push out the pages the person has actually been reading -- the
	// same trade the headroom check above refuses, arriving a moment later.
	m_lru.removeAll(n->id);
	m_lru.append(n->id);
	update_status();
}

web_view_backend *main_window::ensure_view(node *n, bool load_now) {
	web_view_backend *view = m_views_by_id.value(n->id, nullptr);
	if (!view) {
		view = m_factory->create_view(this);
		m_views_by_id.insert(n->id, view);
		m_stack->addWidget(view->widget());

		apply_policy(view, QUrl::fromUserInput(n->url).host());

		// Autofill plumbing (architecture doc sec 13.2): the content script runs
		// in an isolated world and talks to a bridge object the shell owns.
		// The page never sets its own origin -- the shell does, on navigation.
		//
		// **One controller per view, because one shared one delivered a filled
		// credential to every open tab.** Its `credentials_ready` signal was
		// registered in every view's QWebChannel, and a QWebChannel publishes a
		// shared object's signal to every channel with a subscriber -- so a
		// password filled on the focused tab reached every other tab's script.
		// Confirmed on device; see project.md. Per view, the signal is on this
		// view's own object and reaches only this view's channel. The shared
		// keepass_bridge is still one, and tags are unique across controllers
		// (a static counter) so a reply reaches the view that asked.
		auto *autofill = new autofill_controller(m_keepass, m_policy, view);
		autofill->set_https_only(settings_store::autofill_https_only());
		autofill->set_page_origin(
		  QUrl::fromUserInput(n->url).adjusted(
		    QUrl::RemovePath | QUrl::RemoveQuery |
		    QUrl::RemoveFragment).toString());
		wire_autofill(autofill);
		view->set_script_bridge(autofill, "hydraAutofill");
		view->inject_script("hydra-autofill",
		                     QString::fromUtf8(autofill_script::source()));
		// The element picker rides the same seam -- that is why it waited for
		// step 7 rather than shipping with the rest of sec 12.
		view->set_script_bridge(m_picker, "hydraPicker");
		view->inject_script("hydra-picker",
		                     QString::fromUtf8(picker_script::source()));
		// sec 11.6, in two halves. The relay is privileged and stays isolated with
		// the others; the hook is the only thing that goes into the page's own
		// world, and it carries nothing.
		// The consent banner, answered rather than merely hidden (sec 7.1's
		// cookie_notices). Same isolated world as the others: it clicks the
		// page's own buttons, so the page must not be able to rewrite it.
		//
		// **One consent blocker per view, for the reason the cosmetic one is,
		// found in the same report.** The shared blocker kept the page host
		// from `sync_page_context`, which reads the current view, while every
		// view held the same object -- so a background tab asked whether to
		// answer its banner and was told for the front tab's host, and a
		// banner it could not answer was reported under the front tab's host
		// too, which would teach a rule for the wrong site.
		//
		// Unlike cosmetic, the state does not all go per view: the rules and
		// the missed-banner list the dialog reviews are the window's. So the
		// window keeps `m_consent` as the aggregator behind the dialog and the
		// badge, and each view gets a blocker of its own that carries the host,
		// answers the script for it, follows the aggregator's rules, and hands
		// findings back through `wire_consent`.
		auto *consent = new consent_blocker(m_policy, view);
		if (m_consent)
			consent->set_rules(m_consent->rules());
		consent->set_page_host(QUrl::fromUserInput(n->url).host());
		wire_consent(consent);
		view->set_script_bridge(consent, consent_blocker::bridge_name());
		// On subframes too, which is the whole difference between answering a
		// CMP and looking at one: vendors ship them as iframes.
		view->inject_script("hydra-consent", consent_blocker::script_source(), true);
		// **One cosmetic bridge per view, because one for all of them answered
		// for the wrong site.** The bridge keeps the page's host itself -- the
		// page never names it, so no page can ask what rules exist for any
		// site but its own, and that stays true here. But the shared object
		// took its host from `sync_page_context`, which reads the CURRENT
		// view, while every view was handed the same object. A page loading
		// in a background tab therefore asked for its selectors and was given
		// the front tab's: Teams loaded behind YouTube got YouTube's rules.
		// Reported from use as the same site showing its icons in one tab and
		// not in another, and that is what it was -- which rules a page got
		// depended on what happened to be in front when it loaded.
		//
		// Parented to the view, so it goes when the view does, and given the
		// host from this view's own navigation below.
		//
		// **`consent_blocker` had the same fault and no longer does**, which
		// this comment went on asserting. It was true when written and false a
		// few hours later: the next commit gave each view its own blocker and
		// kept `m_consent` as the window aggregator -- which is the code twenty
		// lines above. A comment saying a bug is outstanding sends the next
		// reader hunting one that is gone, and points them at a project.md entry
		// that was updated in the same commit that falsified this.
		//
		// **The policy**, so the shield's "allow ads here" reaches the cosmetic
		// half as well as the interceptor. `on_policy_changed` reloads the
		// current view, which is what makes the change visible: a stylesheet
		// is written at load and nothing removes it afterwards.
		auto *cosmetic = new cosmetic_filters(m_filters, m_policy, view);
		cosmetic->set_subscription_list(m_subscribed);
		cosmetic->set_generic(&m_generic);
		cosmetic->set_page_host(QUrl::fromUserInput(n->url).host());
		view->set_script_bridge(cosmetic, cosmetic_filters::bridge_name());
		view->inject_script("hydra-cosmetic", cosmetic_filters::script_source());
		view->set_script_bridge(m_mse, mse_tap::bridge_name());
		view->inject_script("hydra-mse-relay", mse_tap::relay_source());
		view->inject_main_world_script("hydra-mse-hook", mse_tap::hook_source());
		// YouTube told the engine's name in its own frames (#youtube-engine-name).
		if (m_factory && !m_factory->engine_user_agent().isEmpty())
			view->inject_main_world_script("hydra-engine-name",
			                               user_agent::engine_name_shim(m_factory->engine_user_agent()));
		inject_scriptlets(view);
		// **Sponsor segments: a bridge, a relay in this frame and a worker in
		// every frame.** The worker needs the DOM of the frame the player is
		// in -- an embedded player is a subframe -- and Qt installs the
		// channel transport in the main frame alone, which is why there are
		// two scripts rather than one. Nothing is fetched unless the shield
		// allows it for this site, and it does not by default.
		auto *sponsor = new sponsor_skip(m_policy, view);
		sponsor->set_page_host(QUrl::fromUserInput(n->url).host());
		view->set_script_bridge(sponsor, sponsor_skip::bridge_name());
		view->inject_script("hydra-sponsor-relay",
		                     sponsor_skip::relay_source());
		view->inject_script("hydra-sponsor-frame",
		                     sponsor_skip::frame_source(), true);

#ifdef Q_OS_ANDROID
		// **Android only, because only Android has something to hide here.** The
		// desktop's brand list says `Chromium`, which is true and is what a site
		// expects from a Chromium-based browser; the WebView's says
		// `Android WebView`, which is read as "not a browser" -- measured on the
		// handset, where Teams refused a corrected user-agent string of
		// Chrome/140 while the brands still named the WebView.
		//
		// Main world rather than isolated, necessarily: the point is to replace
		// an object the page itself will read.
		view->inject_main_world_script("hydra-client-hints",
		                                user_agent::client_hints_shim());
#endif

		// The page's own name for itself, which the tree had no way to hear.
		// `set_page_title` refuses it on a tab somebody has named, so this can
		// be connected unconditionally.
		connect(view, &web_view_backend::title_changed, this,
		        [this, view](const QString &t) {
			if (view == current_view())
				update_window_title();
			const QString id = m_views_by_id.key(view);
			if (node *n = id.isEmpty() ? nullptr : m_model->node_by_id(id))
				if (m_model->set_page_title(n, t))
					save_tree_soon();
		});
		connect(view, &web_view_backend::url_changed, this,
		         [this, view, cosmetic, consent, autofill,
		          sponsor](const QUrl &u) {
			// **What the tap heard was the page before this one.** It keeps
			// a running count per site and nothing reset it, so an article
			// after a video still said "This page is playing video", with
			// the video's bytes. A page that is playing reports again on
			// its next append.
			if (m_mse)
				m_mse->clear_site(u.host());
			apply_policy(view, u.host());
#ifndef Q_OS_ANDROID
			// Said, because a page that quietly lost its scripts reads as broken.
			// Once a run: it is a rule to learn, not news about each page.
			if (!m_said_local_scripts && view == current_view() &&
			    local_document_runs_no_scripts(u) &&
			    m_policy->setting_for("local-files", policy::feature::javascript) !=
			      policy::setting::allow) {
				m_said_local_scripts = true;
				m_status->showMessage("Scripts do not run in files from this disk: "
				                      "one could read your other files.", 8000);
			}
#endif
			// And an open Find Media goes with this tab when it is the one
			// in front of you -- a new video on the same site included.
			if (view == current_view())
				bind_media_ui();
			// This view's own host, for this view's own bridges -- not the
			// current view's, which is the fault described where the bridges
			// are made.
			cosmetic->set_page_host(u.host());
			consent->set_page_host(u.host());
			// The first-party host, which is what the sponsor feature's
			// policy is read against -- not the frame's, which for an
			// embedded player is the player's own site.
			sponsor->set_page_host(u.host());
			// This view's own autofill origin, and the current HTTPS-only
			// setting, so a fill asked for after a same-tab navigation is
			// gated for where the tab actually is now.
			autofill->set_page_origin(
			  u.adjusted(QUrl::RemovePath | QUrl::RemoveQuery |
			              QUrl::RemoveFragment).toString());
			autofill->set_https_only(settings_store::autofill_https_only());
			// **And the rules, pulled fresh from the aggregator.** The
			// injected consent script reads `rules_json` once per page load,
			// so a rule learned in the dialog reaches an open tab exactly
			// when it matters -- its next navigation -- without a signal to
			// fan out. The aggregator is the one source of truth; this view's
			// blocker mirrors it at the moment the page will ask.
			if (m_consent)
				consent->set_rules(m_consent->rules());
			// For every view, not only the current one: a background tab that
			// navigates is exactly the one whose address nothing else records.
			track_node_url(view, u);
			if (view == current_view()) {
				sync_page_context();
				update_navigation();
				update_address(u.toString());
			}
		});
		connect(view, &web_view_backend::history_changed, this, [this, view] {
			if (view == current_view())
				update_navigation();
		});
		connect(view, &web_view_backend::certificate_rejected, this,
		         [this, view](const QUrl &u, const QString &why) {
			if (view == current_view())
				report_certificate_rejected(u, why);
		});
		connect(view, &web_view_backend::new_window_requested, this,
		         [this, view](const QUrl &u, bool user, bool background,
		                       web_view_backend **adopt) {
			if (view == current_view())
				open_new_window(u, user, background, adopt);
		});
		// `window.close()`. Queued rather than acted on inside the signal: the
		// view is about to be destroyed with the node, and Chromium is still
		// on the stack that emitted this.
		connect(view, &web_view_backend::close_requested, this, [this, view] {
			const QString id = m_views_by_id.key(view);
			if (id.isEmpty())
				return;
			QMetaObject::invokeMethod(this, [this, id] {
				if (node *n = m_model->node_by_id(id))
					m_model->remove_node(n);
			}, Qt::QueuedConnection);
		});

		connect(view, &web_view_backend::render_process_gone, this,
		         [this, view] {
			if (view == current_view())
				report_render_crash(view->url().host());
		});

		// **What the page told its own console, on request.**
		//
		// Off by default: a busy page writes hundreds of lines and none of
		// them are this program's business. Behind `HYDRA_CONSOLE` for the
		// same reason `HYDRA_FILTER_DEBUG` is -- a question somebody is
		// asking deliberately, in a session where they want the answer.
		//
		// It exists because a request log cannot answer the question that is
		// open: a player that fails only when embedded never issued its first
		// API call, and blocked requests still reach the observers, so the
		// call was absent rather than refused. Nothing this program logs can
		// see a script deciding not to ask.
		//
		// The frame's own address is printed with it, since the interesting
		// case is a message from an iframe rather than from the page somebody
		// typed.
		// Read once and captured, rather than a braceless `if` around the
		// connect: that shape puts the lambda a level deeper than the style
		// gate's brace model expects, and bracing it to suit the tool is the
		// deformation `code-style.md` records having cost 22 lines across
		// five projects. The cost is one captured bool per message, and only
		// a page that logs sends any.
		const bool want_console = qEnvironmentVariableIsSet("HYDRA_CONSOLE");
		const bool want_filter_debug =
		  qEnvironmentVariableIsSet("HYDRA_FILTER_DEBUG");
		connect(view, &web_view_backend::console_message, this,
		         [this, view, want_console, want_filter_debug](
		           int level, const QString &text, int line,
		           const QString &source) {
			// **The page patches' account of themselves**, filed with the
			// site's other signals rather than printed. Keyed on the tab's
			// site, not the frame's, because that is the page a person is
			// looking at when they ask why an ad got through; the frame's
			// own host is inside the line.
			scriptlets::report rep;
			if (scriptlets::parse_report(text, &rep)) {
				const QString said = scriptlets::describe(rep);
				if (m_signals)
					m_signals->note_scriptlets(view->url().host(), said);
				if (want_filter_debug)
					qWarning("scriptlets: %s", qPrintable(said));
				return;
			}
			if (!want_console)
				return;
			static const char *const names[] = { "info", "warn", "error" };
			qWarning("console %-5s %s:%d  %s",
			          names[level >= 0 && level <= 2 ? level : 0],
			          qPrintable(source.isEmpty() ? QStringLiteral("(page)")
			                                       : source),
			          line, qPrintable(text));
		});
		connect(view, &web_view_backend::download_requested, this,
		         [this, view](const QUrl &u, const QMap<QString, QString> &headers,
		                       const QString &file_name) {
			if (view != current_view())
				return;
			// **A file the page made itself cannot be fetched again**, and
			// fetching again is how this path saves: a `blob:` lives in the
			// page and a `data:` address is its own content. Said rather than
			// dropped, which is the fault this signal exists to end.
			const QString scheme = u.scheme().toLower();
			if (scheme == QLatin1String("blob") || scheme == QLatin1String("data")) {
				m_status->showMessage("This page made the file itself, and this "
				                      "build cannot save one of those yet.", 8000);
				return;
			}
			// The rule the media dialog keeps (Play's, on YouTube), kept here
			// too: a page's own download is not a way around it.
			QString why;
			if (!media_saving_allowed(view->url().host(), u, &why)) {
				m_status->showMessage(why, 8000);
				return;
			}
			// Vouched for: the server answered with a file, or the person
			// chose Save. Either way its address's shape is not the question.
			start_download(u, headers, file_name, /*vouched=*/true);
		});
		connect(view, &web_view_backend::link_hovered, this,
		         [this, view](const QUrl &u) {
			if (view == current_view())
				show_link_target(u);
		});
		// Not guarded on being the current view, unlike its neighbours here. A
		// print survives navigating away or switching tabs, and the outcome is
		// the one thing about printing the window cannot otherwise show -- a
		// job that failed after the user moved on would report nothing at all.
		connect(view, &web_view_backend::fullscreen_requested, this,
		         [this, view](bool on) { present_fullscreen(view, on); });
		connect(view, &web_view_backend::print_finished, this, [this](bool ok) {
			m_status->showMessage(ok ? "Printed." : "Nothing was printed.", 5000);
		});
		connect(view, &web_view_backend::page_saved, this, [this](const QString &where) {
			m_status->showMessage(where.isEmpty()
			                        ? QStringLiteral("The page could not be saved.")
			                        : QStringLiteral("Saved a copy of this page to Downloads."),
			                      6000);
		});
		connect(view, &web_view_backend::find_result, this,
		         [this, view](int matches, int active) {
			if (view == current_view())
				m_find->set_result(matches, active);
		});
		connect(view, &web_view_backend::load_progress, this, [this, view](int p) {
			// **Recorded for every view, shown only for the current one.**
			// The chrome belongs to the tab in front of you; whether a tab is
			// loading is a fact about that tab, and `page_changed` needs it
			// for a tab it is switching *to*, which by definition was not
			// current when its last progress arrived.
			load_state &st = m_loading_views[m_views_by_id.key(view)];
			if (st.started == 0)
				st.started = m_clock.elapsed();
			st.percent = p;
			if (view == current_view())
				on_load_progress(p);
		});
		// **A new view starts out of reader mode**, even one that lands at the
		// address of a view since destroyed. Cleared here rather than from the
		// old view's `destroyed`: views die in the window's base destructor,
		// after this hash, and a slot run then wrote into freed memory --
		// test_rotation crashed tearing down its window.
		m_reader.remove(view);
		m_crawler_copy.remove(view);
		m_crawler_pending.remove(view);
		m_https_tries.remove(view);
		connect(view, &web_view_backend::load_finished, this, [this, view](bool ok) {
			// A tab in reader mode leaves it on the load after the reader
			// document's own: a link followed, Back, a reload.
			if (auto it = m_reader.find(view); it != m_reader.end() && ++it->loads > 1) {
				m_reader.erase(it);
				if (view == current_view())
					refresh_reader_action();
			}
			// **A typed address that had no https is tried over http, once.**
			// `typed_url` sends a bare domain to https first, as every current
			// browser does; a site with nothing on 443 fails the load, and the
			// person typed an address rather than asked for a scheme. Said in
			// the status line, and the bar's not-secure mark says the rest.
			if (auto it = m_https_tries.find(view); it != m_https_tries.end()) {
				const QUrl tried = it.value();
				m_https_tries.erase(it);
				if (!ok && view->url().host() == tried.host()) {
					QUrl plain = tried;
					plain.setScheme(QStringLiteral("http"));
					view->load(plain);
					if (view == current_view())
						m_status->showMessage(
						  QString("%1 did not answer over HTTPS, so it was opened over "
						          "plain HTTP.").arg(tried.host()), 8000);
					return;
				}
			}
			if (ok)
				try_crawler_copy(view);
			// Removed *after* the chrome is told, because
			// `on_load_finished` reads when this load began.
			if (view == current_view())
				on_load_finished(ok);
			m_loading_views.remove(m_views_by_id.key(view));
			// **Every view, not only the current one**, which is the whole
			// reason this is not inside the branch above. A background tab
			// finishing a load has moved its history exactly as much as the
			// one in front, and its past is worth the same. The chrome only
			// needs updating for the tab being looked at; the record does not
			// care which tab is visible.
			//
			// A failed load still counts: a navigation that ends in an error
			// page is a history entry, and Chromium records it as one.
			Q_UNUSED(ok)
			save_blobs_soon(m_views_by_id.key(view));
		});

		// Feature permissions (geo/cam/mic/notifications) answered from policy,
		// and from the person when policy says to ask. The backend maps its
		// engine's own feature enum onto policy::feature, so what arrives here
		// is already in this project's vocabulary.
		//
		// **This was a one-line policy lookup returning a bool**, which is why
		// `ask` could not exist: there was nowhere for "wait, I am going to put
		// a dialog on the screen" to go. A blocked camera reached the page as a
		// `NotAllowedError` and reached the person as nothing, so a video call
		// that Hydra had deliberately stopped was indistinguishable from one
		// that was simply broken -- which cost a real diagnosis here.
		policy_engine *pe = m_policy;
		view->set_permission_decider(
		  [this, pe](const QUrl &origin, policy::feature f,
		              web_view_backend::permission_answer answer) {
			const QString host = origin.host();
			const policy::setting s = pe->effective_setting(f, host);

			// **Recorded where a person can see it**, which is the whole
			// difference from the debug switch this used to have. A capability
			// answered invisibly is the failure this browser exists to make
			// visible, and the evidence belongs beside the requests that got
			// through rather than in a log only a developer with a cable can
			// read.
			//
			// Noted before the prompt rather than after, so a question that is
			// still on screen is already in the record: somebody who gives up
			// on a dialog and files a report instead has told us the more
			// interesting thing.
			if (m_signals)
				m_signals->note_capability(host, policy::feature_label(f),
				                            origin.toString(),
				                            policy::setting_word(s));

			if (s != policy::setting::ask) {
				const bool granted = (s == policy::setting::allow);

				// **Refused out loud, which this was not.** `policy_engine`'s
				// own note on the `ask` defaults says why: "a blocked camera
				// reaches the page as a `NotAllowedError` and reaches the person
				// as nothing at all, so a video call that Hydra deliberately
				// stopped is indistinguishable from one that is simply broken --
				// which is exactly how it presented here, and cost a diagnosis
				// before the cause was found to be this line." That was fixed by
				// moving three features to `ask`, which is the half that suits a
				// capability a prompt can reach somebody about.
				//
				// Two are still refused silently by default -- notifications and
				// clipboard reading -- and neither wants a prompt: a browser that
				// asks about notifications on every site is the thing browsers
				// stopped doing, and reading the clipboard is not a question
				// worth interrupting for. So they get the other half, which is
				// the one `popups` has always had twenty lines of this file
				// away: say it, name the setting, and let the shield be where it
				// is changed.
				//
				// Said once per site per capability per run, for the reason the
				// prompt is: a page may ask in a loop.
				if (!granted) {
					const QString said = host + QChar('\n') +
					  QString::fromLatin1(policy::feature_name(f));
					if (!m_capability_said.contains(said)) {
						m_capability_said.insert(said);
						m_status->showMessage(
						  QString("Blocked %1 for %2. The shield can allow it "
						           "for this site.")
						      .arg(QString::fromLatin1(policy::feature_label(f))
						             .toLower(),
						            host.isEmpty() ? QStringLiteral("this page")
						                           : host),
						  8000);
					}
				}

				// The ordinary case otherwise, answered without touching the
				// screen. `allow` or anything else -- `block`, and `unset`,
				// which the engine resolves to block rather than leaving a
				// feature nobody configured wide open.
				answer(granted);
				return;
			}

			// Asked once per site per feature per run. The alternative is a
			// page that calls `getUserMedia` in a retry loop putting a dialog
			// on the screen as fast as one can be dismissed, which is not a
			// hypothetical failure mode -- it is how a page bullies someone
			// into pressing Allow.
			const QString key = host + QChar('\n') +
			                     QString::fromLatin1(policy::feature_name(f));
			const auto seen = m_session_permissions.constFind(key);
			if (seen != m_session_permissions.constEnd()) {
				answer(*seen);
				return;
			}

			permission_dialog dlg(host, f, origin.scheme() == "https", this);
			const bool grant = dlg.exec() == QDialog::Accepted && dlg.granted();

			if (dlg.remember()) {
				// Written to the site rules, where the shield can show it and
				// the person can take it back. Saved immediately rather than on
				// the debounce: an answer to a permission prompt is exactly the
				// kind of decision somebody would be furious to have to give
				// twice because the browser was killed in between.
				pe->set_setting(host, f, grant ? policy::setting::allow
				                                : policy::setting::block);
				saved_or_said(pe->save(m_policy_path),
				               "that answer for " + host);
			} else {
				m_session_permissions.insert(key, grant);
			}
			answer(grant);
		});

		// What to share, once the shield has said the site may share at all.
		//
		// **Nothing is remembered here, and that is the design rather than an
		// omission.** The permission above offers to stick to a site; this
		// deliberately does not, because "may this site present" and "send
		// *that* window, now" are different decisions and only the first is
		// about the site. A meeting allowed to present last week has not been
		// allowed to present whatever happens to be open today.
		view->set_capture_chooser(
		  [this](const QUrl &origin, QAbstractListModel *screens,
		          QAbstractListModel *windows,
		          web_view_backend::capture_answer answer) {
			screen_picker dlg(origin.host(), screens, windows, this);
			dlg.exec();
			// `chosen_row()` is the answer on every path -- it is cleared on
			// `rejected`, so Escape and the close button need no special case
			// here and there is no result code to remember to check.
			answer(dlg.is_screen(), dlg.chosen_row());
		});

		// What the shield *would* say, without asking anybody. Used to build the
		// Permissions API shim on Android, where a page that politely checks
		// before calling is otherwise told "no" whatever the truth is.
		view->set_capability_peek(
		  [pe](const QUrl &origin, policy::feature f) {
			return pe->effective_setting(f, origin.host());
		});

		// The rest of the story, from below the shield. The decider above
		// records what this browser decided; this records what happened next,
		// so a report can say "we allowed it and the system did too" -- which
		// is the sentence that moves a complaint about a page off this browser.
		view->set_capability_note(
		  [this](const QUrl &origin, policy::feature f, const QString &outcome) {
			if (m_signals)
				m_signals->note_capability(origin.host(),
				                            policy::feature_label(f),
				                            origin.toString(), outcome);
		});

		// **Asked, rather than declined on the person's behalf.** Nothing
		// answered this, so a site wanting HTTP authentication simply failed
		// to load and said nothing about why. The dialog runs inside the
		// callback because that is when Qt can still use the answer.
		view->set_authenticator([this](const QUrl &url, const QString &realm,
		                                QString *user, QString *password) {
			auth_dialog dlg(url.host(), realm, url.scheme() == "https", this);
			if (dlg.exec() != QDialog::Accepted)
				return false;
			*user     = dlg.user();
			*password = dlg.password();
			return true;
		});

		// The proxy asking, in words that say it is the proxy. Same dialog,
		// different framing -- see auth_dialog::asker for why the distinction
		// is the whole point rather than a nicety.
		view->set_proxy_authenticator([this](const QString &proxy_host,
		                                      const QString &realm,
		                                      QString *user, QString *password) {
			// Encryption is unknown here and assumed absent, which is the safe
			// direction: proxy credentials on a plain CONNECT are readable, and
			// a warning shown when it was not needed costs a sentence, while
			// one withheld when it was needed costs the password.
			auth_dialog dlg(proxy_host, realm, false, this,
			                 auth_dialog::asker::proxy);
			if (dlg.exec() != QDialog::Accepted)
				return false;
			*user     = dlg.user();
			*password = dlg.password();
			return true;
		});

		// Which certificate identifies you to this site, if any.
		view->set_certificate_chooser(
		  [this](const QUrl &url,
		          const QList<web_view_backend::certificate_offer> &offered) {
			cert_dialog dlg(url.host(), offered, this);
			dlg.exec();
			return dlg.chosen();
		});

		// A locked tab keeps its page: the navigation opens a sub-tab below it
		// instead (sec 5.5). Answered here rather than in the backend because the
		// lock is a property of the *node*, and the seam deliberately knows
		// nothing about the tree.
		view->set_navigation_decider([this, view](const QUrl &u, bool main_frame,
		                                           bool user_initiated) {
			return allow_navigation(view, u, main_frame, user_initiated);
		});


		// The row's own address, loaded. Named because two paths below need
		// it: the ordinary open, and a restore that did not work.
		//
		// A row whose url is not a page is one of the magnet tabs described
		// in `open_new_window`. Loading it would hand the url straight back
		// to the scheme handler and start the download again, so such a row
		// opens blank -- the tabs already saved to disk under the old
		// behaviour are the reason this is checked here as well as at the
		// door.
		const auto load_the_url = [n, view] {
			const QUrl target = n->url.isEmpty() ? QUrl()
			                                      : QUrl::fromUserInput(n->url);
			view->load(target.isEmpty() || !renders_as_page(target)
			               ? QUrl(QStringLiteral("about:blank"))
			               : target);
		};

		if (!load_now) {
			// Left empty on purpose: the caller is adopting an engine window
			// request, which navigates the page itself.
		} else if (n->type == node_type::suspended_tab && m_state &&
		            m_state->has_state(n->id)) {
			// Restore the session blob this node was suspended into.
			//
			// **The answer is read, which it was not.** `restore_state` is
			// declared `bool` precisely so a caller can know, and this
			// discarded it -- so a blob the engine refused left the view
			// blank, the row's url never loaded, and the blob deleted a line
			// later so nothing could try again. The tab was simply empty, and
			// nothing anywhere said why.
			//
			// **The reachable case is a Qt upgrade.** WebEngine's
			// serialisation is versioned: a blob written by one version is
			// not promised to the next. So the failure is not an exotic
			// corruption but the ordinary consequence of updating Qt, and it
			// would have blanked *every* suspended tab at once while
			// discarding each one's address.
			const bool restored = view->restore_state(m_state->load(n->id));
			// Removed either way: a blob this build cannot read is of no use
			// to it, and keeping it would mean trying and failing again on
			// every open.
			m_state->remove(n->id);
			if (!restored) {
				// Said once per tab, in the log rather than the status bar:
				// after an engine update this is every suspended tab, and a
				// message per tab would bury whatever else was being said.
				qWarning("state: %s could not be restored; loading %s instead",
				          qPrintable(n->id),
				          n->url.isEmpty() ? "a blank page"
				                           : qPrintable(n->url));
				load_the_url();
			}
		} else {
			load_the_url();
		}
	}
	return view;
}


// Which site the page-scoped bridges are answering about.
//
// This used to happen in one place -- the current view's `url_changed` -- and
// that was wrong twice over.
//
// **Switching tabs did not update it.** Activating an already-loaded tab
// navigates nothing, so no signal arrived and the consent blocker went on
// answering `active_now()` and `rules_json()` for the site of the tab before it.
// A bridge deliberately built so the page cannot name its own host is not much
// use if the shell then names the wrong one.
//
// **And the ordering only worked by accident.** `activate_node()` calls
// `view->load()` before `setCurrentWidget()`. Qt WebEngine emits `urlChanged`
// asynchronously, so the signal landed after the switch and the
// `view == current_view()` test passed. The Android backend emits it from inside
// `load()`, synchronously, so it arrived while the previous view was still
// current, the test failed, and the host was never set at all -- cosmetic
// filtering silently did nothing there while every unit test passed. Reading it
// from whatever is current, after the switch, does not depend on which way a
// backend emits.
// **A button that does nothing is the worst kind of button**, and Back, Forward
// and Reload were all three of them on an empty tab: always enabled, silently
// no-ops. The same argument that put a status message behind the Media button
// applies here, except that a navigation button has a better answer than a
// message -- it can simply look unavailable, which is what every other browser
// does and what somebody is already reading the toolbar for.
//
// Asked of the view each time rather than cached. The alternative is mirroring
// two booleans that Chromium changes underneath us, and history is exactly the
// kind of state that moves without asking (redirects, in-page navigations,
// restored sessions).
void main_window::update_navigation() {
	// Both, and the stack is the one that matters: this is called from the
	// toolbar builder to set the initial state, which runs *before* the stacked
	// widget exists. Guarding only on the actions segfaulted every window.
	if (!m_back_action || !m_stack)
		return;
	web_view_backend *v = current_view();
	show_cached_lookup(v);
	// Capture saves what a page plays, so it is not offered where saving is
	// against a service's terms -- YouTube on Android -- unless a capture is
	// already running, which must stay stoppable.
	if (m_capture_action)
		m_capture_action->setVisible(m_capture_action->isChecked() || !v ||
		                             media_saving_allowed(v->url().host(), QUrl(), nullptr));

	// A locked tab does not walk out of its page backwards either (sec 5.5).
	// Greying the buttons is the honest way to say so: the alternative is a
	// button that looks available and refuses, which is the shape this window
	// spent a whole pass removing. Reload stays on -- reloading a pinned page
	// is still the same page.
	bool pinned = false;
	if (v) {
		const QString id = m_views_by_id.key(v);
		if (node *n = id.isEmpty() ? nullptr : m_model->node_by_id(id))
			pinned = n->locked;
	}

	// Printing is not navigation, so a locked tab prints like any other: the
	// lock pins where the tab may go, not what may be done with the page it is
	// already showing.
	if (m_print_action)
		m_print_action->setEnabled(v && v->can_print());
	refresh_reader_action();
	if (m_source_action)
		m_source_action->setEnabled(v && has_viewable_source(v->url()));

	// **Its checked state comes from the view, not from the last click.** The
	// toggle is per tab, so switching tabs has to show that tab's answer --
	// otherwise it reports whatever the previously-focused tab was set to,
	// which is the sort of control that teaches people not to trust it.
	//
	// Disabled where the backend does not implement it. On the desktop the base
	// class answers false and ignores the setter, and a menu entry that
	// silently does nothing is worse than one that is greyed.
	if (m_desktop_site_action) {
		const bool live = v != nullptr;
#ifdef Q_OS_ANDROID
		m_desktop_site_action->setEnabled(live);
#else
		m_desktop_site_action->setEnabled(false);
#endif
		QSignalBlocker block(m_desktop_site_action);
		m_desktop_site_action->setChecked(live && v->desktop_site());
	}

	// Per tab, and greyed where the backend cannot mute (Android's WebView).
	// The check comes from the view rather than the last click; a checkable
	// action does not re-fire `triggered` on setChecked, so no blocker here.
	if (m_mute_action) {
		m_mute_action->setEnabled(v && v->can_mute());
		m_mute_action->setChecked(v && v->is_muted());
	}

	if (m_save_page_action)
		m_save_page_action->setEnabled(v && v->can_save_page());

	if (m_close_tab_action)
		m_close_tab_action->setEnabled(v != nullptr);

	m_back_action->setEnabled(v && !pinned && v->can_go_back());
	m_fwd_action->setEnabled(v && !pinned && v->can_go_forward());
	m_reload_action->setEnabled(v != nullptr);
	if (m_hard_reload_action)
		m_hard_reload_action->setEnabled(v != nullptr);
	// Shown only where the current page is plain http; hidden otherwise and
	// when there is no page.
	//
	// **And the whole field repainted when it changes.** Hiding a leading
	// action moves the text left, and on Android only part of the field was
	// redrawn: after the open tab was deleted the bar read "htt|http://...",
	// the new text's start beside the old text's stale pixels (emulator,
	// 2026-11-03).
	if (m_insecure_action) {
		const bool show = v && scheme_is_insecure(v->url());
		if (m_insecure_action->isVisible() != show) {
			m_insecure_action->setVisible(show);
			if (m_address)
				m_address->update();
		}
	}
}

// **A window called "Hydra" tells the task switcher nothing.** Every window
// carried the same name whatever it was showing, so two of them side by side
// were indistinguishable, and a tab opened five minutes ago could not be found
// again from a window list. Every browser puts the page in the title for this
// reason.
//
// The page's own title where it has one, the host where it does not -- a
// document with no <title> is usually one where the address is the only thing
// that identifies it. Truncated, because a title is a label rather than a
// document: some pages carry a paragraph in theirs, and a window manager given
// one either elides it in the middle or lets it push everything else out of
// the switcher.
// **Nothing to search is a message, not a silent no-op.** The bar would
// otherwise open over an empty window and report no matches, which reads as a
// broken search rather than as an absent page.
namespace {

// The ladder, in the order a person steps through it. Chromium's own set, so
// that a page zoomed here looks like the same page zoomed anywhere else.
constexpr double k_zoom_steps[] = {
	  0.25, 0.33, 0.50, 0.67, 0.75, 0.90, 1.00,
	  1.10, 1.25, 1.50, 1.75, 2.00, 2.50, 3.00, 4.00, 5.00,
};
constexpr int k_zoom_count = int(sizeof(k_zoom_steps) / sizeof(k_zoom_steps[0]));

// The nearest rung to where the page actually is. Asked of the view rather
// than remembered, because something else may have set it -- kiosk mode does,
// and a remembered index would then step from a level that is no longer true.
int nearest_step(double factor) {
	int best = 0;
	for (int i = 1; i < k_zoom_count; ++i)
		if (qAbs(k_zoom_steps[i] - factor) < qAbs(k_zoom_steps[best] - factor))
			best = i;
	return best;
}

}  // namespace

// Zoom is **per tab and remembered**, which is the behaviour that makes it
// worth having: one site wants 125% permanently and the rest do not, and a
// zoom that resets on every navigation has to be redone constantly.
void main_window::step_zoom(int direction) {
	web_view_backend *v = current_view();
	if (!v) {
		m_status->showMessage("Open a page first \u2014 there is nothing to "
		                       "zoom.", 5000);
		return;
	}
	double factor = 1.0;
	if (direction != 0) {
		int at = nearest_step(v->zoom_factor()) + direction;
		factor = k_zoom_steps[qBound(0, at, k_zoom_count - 1)];
	}
	v->set_zoom_factor(factor);

	const QString id = m_views_by_id.key(v);
	if (!id.isEmpty()) {
		// 100% is the absence of a setting, not a setting: keeping it would
		// grow an entry for every tab ever looked at.
		if (qFuzzyCompare(factor, 1.0))
			m_zoom.remove(id);
		else
			m_zoom.insert(id, factor);
		// Returned on rather than ignored: the confirmation below would
		// overwrite the failure a line later, and of the two the failure is
		// the one the person cannot see for themselves -- the page has
		// visibly changed size either way.
		if (!saved_or_said(save_zoom(), "the zoom for this tab"))
			return;
	}
	m_status->showMessage(QString("Zoom %1%").arg(qRound(factor * 100)), 3000);
}

bool main_window::save_zoom() const {
	if (m_zoom_path.isEmpty())
		return true;   // nothing to write to is not a failed write
	// Atomic, so a crash mid-write cannot leave a half-file that fails to parse
	// and loses every remembered zoom at once.
	QSaveFile f(m_zoom_path);
	if (!f.open(QIODevice::WriteOnly))
		return false;
	const QByteArray json = zoom_store::to_json(m_zoom);
	if (f.write(json) != json.size())
		return false;   // the destructor discards; the previous file stays
	return f.commit();
}

void main_window::apply_zoom(web_view_backend *view, const QString &node_id) {
	if (view)
		view->set_zoom_factor(m_zoom.value(node_id, 1.0));
}

void main_window::open_find() {
	if (!current_view()) {
		m_status->showMessage("Open a page first \u2014 there is nothing to "
		                       "search yet.", 5000);
		return;
	}
	// **Searching the page means you want to see the page, so the drawer gets
	// out of the way** -- the same reason picking a tab closes it, which
	// `on_tree_activated` states in as many words.
	//
	// It is not only tidiness. The drawer covers the find bar, and the bar is
	// disabled while it does, so without this Ctrl+F with the drawer open
	// appeared to do nothing at all: a bar shown behind the drawer, inert,
	// with nowhere for the focus to land. That was worse before this window
	// took the covered bar out of the keyboard's reach -- then it was shown,
	// enabled, invisible, and typing went into it.
	if (m_drawer_mode && m_drawer_open)
		set_drawer_open(false);
	m_find->begin();
}

// **The Reload button becomes Stop while a page is arriving**, which is what
// every browser does with that slot and the reason it works: the two are never
// wanted at the same moment, and a page that will not finish loading is exactly
// when somebody reaches for the toolbar.
//
// One action rather than two, so the Go menu gets it as well without a second
// entry that would be wrong half the time. Only offered while a load is
// actually running, because `stop()` does nothing on a backend that cannot
// abandon one, and a button that does nothing is the worst kind.
// **The status bar, not a tooltip.** A tooltip follows the pointer and covers
// the thing being pointed at; the status bar is where a browser has put this
// since before tooltips existed, and it is out of the way of the page.
//
// Elided in the *middle*, which is the whole point: a long url that keeps its
// scheme and host but loses its query still answers "where does this go", while
// one truncated from the right loses the host -- the only part that matters for
// deciding whether to click.
// **A tab whose renderer dies goes blank and used to say nothing.** Only kiosk
// mode listened for this, because kiosk needs to self-heal on an unattended
// screen; interactively the page simply vanished, with no explanation and no
// hint that anything could be done about it.
//
// Not reloaded automatically, which is the difference from kiosk. A page that
// crashes on load crashes again on reload, and an automatic retry turns one
// blank page into a loop that also eats the machine. Reload is offered instead,
// and it genuinely recovers: Qt starts a new render process for it.
//
// The message has no timeout. It describes a state the window is still in, and
// a state that expires after five seconds leaves somebody looking at a blank
// page wondering what they missed.
// **Another window is a child tab**, which is this browser's whole answer to
// the question: the tree already shows what came from what, and a link that
// spawns a window is exactly that relationship. A separate top-level window
// would throw the relationship away and leave two trees to reconcile.
//
// **A click is not a popup.** Chromium's own rule, and the right one: the popup
// setting exists to stop pages opening windows nobody asked for, not to break
// target="_blank" links. So a user-initiated request opens and is switched to,
// while a script-initiated one is checked against the policy for the page that
// asked -- and refused *out loud*, because a blocked popup that says nothing is
// indistinguishable from the broken silence this whole change is fixing.
// **What failed, not just that it failed.** Before the load-failure message
// existed this was silent; with it, a certificate problem read as "could not be
// loaded", which is what a site being down reads as too. Those want different
// responses from a person -- try later, versus do not type anything into this
// -- so they must not share a sentence.
//
// No timeout, for the reason the crash notice has none: it describes why the
// window is showing what it is showing, and that stays true until something
// else loads.
void main_window::report_certificate_rejected(const QUrl &url,
                                               const QString &reason) {
	const QString host = url.host();
	m_cert_url = url;
	m_status->showMessage(
	  // The fault first: on a phone the bar shows about half of this.
	  QString("The certificate of %1 could not be trusted, so it was not "
	           "loaded (%2).")
	      .arg(host.isEmpty() ? QStringLiteral("That site") : host,
	            reason.isEmpty() ? QStringLiteral("no reason given") : reason));
}

// Whether `view` may go to `url`, and what happens instead when it may not.
//
// **Only a locked tab ever says no**, so the ordinary path through here is one
// hash lookup and a false. The engine calls this while it is deciding, so it
// has to be cheap and it has to answer synchronously.
//
// What counts as leaving the page, and why each case is what it is:
//
// - **A subframe** navigating is not the page going anywhere. An ad slot or an
//   embedded player changing its own url would otherwise spawn a sub-tab for
//   something the user never clicked.
// - **The same document** -- a fragment jump, or the same address again -- is
//   where the tab already is. Pinning would make an in-page anchor unusable and
//   a reload spawn a duplicate.
// - **A person** clicking, typing or submitting gets a sub-tab, which is the
//   feature.
// - **A page** redirecting itself or navigating by script gets refused and
//   said so. It is not the user browsing, and a page that could spawn tabs by
//   scripting its own location would turn one pinned tab into a stream of
//   them. This is the same line the popup rule already draws.
//
// Back and forward never arrive here for a locked tab: `update_navigation`
// greys them, because a pinned tab that could still be walked backwards out of
// its page is not pinned.
bool main_window::allow_navigation(web_view_backend *view, const QUrl &url,
                                    bool in_main_frame, bool user_initiated) {
	if (!view || !in_main_frame || !url.isValid())
		return true;

	// **A page a list says not to visit** is not opened: a warning is shown in
	// its place, naming the rule, with a way through (`blocked_page`). The
	// way through comes back here as the same address carrying this warning's
	// token -- the person chose, so the host is let through for the session
	// and the address loaded without the token.
	if (m_filter) {
		// **Every value of the key, and the address without any of them.** A
		// page that already carried a token -- a forged one, or the way
		// through of an earlier warning -- got a second added by the next
		// warning, the first was the one read, and the person was refused
		// again past a warning they had answered (found by
		// `tool/emulator_checks.py`, 2026-10-30).
		QUrlQuery query(url);
		const QStringList offered = query.allQueryItemValues(blocked_page::token_key());
		query.removeAllQueryItems(blocked_page::token_key());
		QUrl bare = url;
		bare.setQuery(query);
		if (query.isEmpty())
			bare.setQuery(QString());
		QString token;
		for (const QString &t : offered)
			if (m_page_block_tokens.contains(t))
				token = t;
		if (!token.isEmpty()) {
			const QUrl target = m_page_block_tokens.take(token);
			m_filter->proceed(target.host());
			QPointer<web_view_backend> v(view);
			QMetaObject::invokeMethod(this, [v, target] {
				if (v)
					v->load(target);
			}, Qt::QueuedConnection);
			return false;
		}
		const QString rule = m_filter->page_block(bare);
		if (!rule.isEmpty()) {
			const QString made = QString::number(QRandomGenerator::global()->generate64(), 36);
			m_page_block_tokens.insert(made, bare);
			const bool dark = palette().color(QPalette::Window).lightness() < 128;
			const QString html = blocked_page::build(bare, rule, made, dark);
			QPointer<web_view_backend> v(view);
			// Not from inside the engine's own decision, as with the locked
			// tab's sub-tab below.
			QMetaObject::invokeMethod(this, [v, html, bare] {
				if (v)
					v->show_html(html, bare);
			}, Qt::QueuedConnection);
			if (m_status)
				m_status->showMessage(QString("Did not open %1: a filter list names it as a "
				                              "page not to visit.").arg(url.host()), 8000);
			return false;
		}
	}

	const QString id = m_views_by_id.key(view);
	node *n = id.isEmpty() ? nullptr : m_model->node_by_id(id);
	if (!n || !n->locked)
		return true;

	// **Compared against the node's url, not the view's.** The node's url is
	// the pin -- written when the lock was applied -- and the view's is
	// unreliable exactly when it matters: opening a locked tab loads its page
	// through this same check, and at that moment the view is still empty, so
	// comparing against it would make a locked tab spawn a sub-tab of itself
	// instead of loading.
	//
	// The fragment is dropped from both: an anchor within the pinned document
	// is not leaving it, and pinning those would make an in-page link unusable.
	QUrl pinned(n->url);
	QUrl there = url;
	pinned.setFragment(QString());
	there.setFragment(QString());
	if (pinned == there)
		return true;

	if (!user_initiated) {
		m_status->showMessage(
		  QString("%1 is locked, so the page could not send it to %2.")
		      .arg(n->title.isEmpty() ? QStringLiteral("This tab") : n->title,
		            url.host().isEmpty() ? url.toString() : url.host()), 6000);
		return false;
	}

	// The sub-tab, and then the browsing continues in it -- but **not from
	// inside this call**. This runs while the engine is deciding a navigation,
	// and building a second view underneath it there means creating a page,
	// wiring a profile and starting a load re-entrantly. The answer the engine
	// needs is `false`, now; the tab can be a moment later.
	//
	// The parent is carried by **id rather than by pointer** for the reason
	// everything else in this window is: a node can be deleted between the
	// queueing and the running, and an id that no longer resolves is a lookup
	// that fails instead of a pointer that crashes.
	const QString parent_id = n->id;
	const QUrl target = url;
	QMetaObject::invokeMethod(this, [this, parent_id, target] {
		if (node *p = m_model->node_by_id(parent_id))
			open_child_tab(p, target);
	}, Qt::QueuedConnection);

	m_status->showMessage(
	  QString("%1 is locked, so %2 opens below it.")
	      .arg(n->title.isEmpty() ? QStringLiteral("That tab") : n->title,
	            url.host().isEmpty() ? url.toString() : url.host()), 6000);
	return false;
}

// Pin or unpin a node, with the address it is pinned to.
//
// The shell does this rather than the tree because locking means "keep this
// page" -- the one showing right now -- and only the live view knows which
// address that is. A non-locked node's stored url follows the page, but the
// pin wants the exact page in front of the user at the instant the lock is
// applied, fragment included, so the view is what gets read.
void main_window::toggle_lock(node *n) {
	if (!n)
		return;
	QString pin;
	if (web_view_backend *v = m_views_by_id.value(n->id, nullptr))
		if (!v->url().isEmpty())
			pin = v->url().toString();
	if (m_model->set_locked(n, !n->locked, pin))
		update_navigation();
}

// A child tab under `parent`, opened and switched to. The shared half of "a
// new tab came from this one", which a locked tab's navigation and a page's
// window request both mean.
node *main_window::open_child_tab(node *parent, const QUrl &url) {
	if (!parent || !url.isValid())
		return nullptr;
	node *made = m_model->add_tab(parent,
	                               url.host().isEmpty() ? url.toString() : url.host(),
	                               url.toString());
	if (!made)
		return nullptr;
	save_tree_soon();
	open_node(made);
	return made;
}

// **Built with `FullyEncoded`**, which is the whole of the difficulty. The
// address becomes the tail of another url, so a query string that survives
// `toString()` unencoded -- an `&`, a `#`, a space -- is re-parsed as part of
// the outer one and the source view opens somewhere else, or nowhere. The
// encoded form has no character that means anything to the outer parse.
//
// Routed through open_new_window() rather than add_tab() so the source lands
// as a child of the page it belongs to, and so a page whose popups are blocked
// cannot have that policy applied to a tab the user asked for by name: this is
// user-initiated by construction, since a menu item and a keystroke are the
// only two ways to reach it.
void main_window::view_page_source() {
	web_view_backend *v = current_view();
	if (!v)
		return;
	const QUrl page = v->url();
	if (!has_viewable_source(page)) {
		m_status->showMessage("This page has no source to show.", 5000);
		return;
	}
	// Foreground: somebody asking to see a page's source is asking to look at
	// it now, which is the opposite of a middle-click.
	open_new_window(QUrl("view-source:" + page.toString(QUrl::FullyEncoded)),
	                 /*user_initiated=*/true, /*background=*/false);
}

// A link that is not a page: a magnet, a mailto, anything registered as a
// custom scheme. Two paths reach this -- the engine's scheme handler, and a
// link that asked for a new window -- and they must answer it the same way,
// which is why the body is here rather than in either caller.
void main_window::open_external_url(const QUrl &url) {
	// **Every arrival, counted, on request.** The dedupe in `enqueue` means a
	// second call for one click produces one row exactly as a single call
	// does, so the downloads window can no longer answer whether a click
	// arrives here once or twice -- the fix removed the symptom that was the
	// only evidence. One line per arrival restores it: a single click that
	// logs two lines is the doubled call caught in the act, and one that logs
	// one has ruled it out for that link.
	static int arrivals = 0;
	++arrivals;
	if (qEnvironmentVariableIsSet("HYDRA_DOWNLOAD_DEBUG"))
		qWarning("external #%d: %s", arrivals, qPrintable(url.toString()));
	if (renders_as_page(url))
		return;
	if (!m_downloads->source_for(url)) {
		m_status->showMessage(
		  QString("Nothing here can open %1").arg(url.scheme() + ":"), 6000);
		return;
	}
	start_download(url);
}

node *main_window::open_new_window(const QUrl &url, bool user_initiated,
                                    bool background,
                                    web_view_backend **adopt) {
	if (!url.isValid() || url.isEmpty())
		return nullptr;

	// **A magnet link with `target="_blank"` was becoming a tab.** Nothing
	// here consulted `renders_as_page`, so any scheme the engine handed over
	// as a window request got a node -- url set to the magnet, and a title of
	// the whole magnet string, since `url.host()` is empty for one.
	//
	// The tab could never render, and it was worse than untidy: `open_node`
	// loads `n->url` whenever it builds a view, so clicking that row after
	// the live cap had evicted its view -- or after a restart -- navigated to
	// the magnet again and started the download a second time. That is one
	// mechanism behind a click producing two rows.
	//
	// The download still has to happen, because refusing the request without
	// doing anything would abandon the navigation and lose the link
	// altogether: the engine is waiting on this, and the scheme handler only
	// runs if something navigates.
	if (!renders_as_page(url)) {
		open_external_url(url);
		return nullptr;
	}

	web_view_backend *from = current_view();
	const QString asker = from ? from->url().host() : QString();
	// **A window the lists name is refused, clicked or not.** The popup
	// policy below stops a window a script opens by itself, and lets one a
	// click opens through -- which is exactly how a popunder arrives: a click
	// anywhere on the page opens the ad. uBlock's `$popup` rules (3,049 in
	// the holder's lists, read since 2026-10-29) name those windows.
	if (m_filter && m_filter->blocks_popup(url, asker)) {
		m_status->showMessage(
		  QString("Blocked a popup to %1 -- the filter lists name it.")
		      .arg(url.host().isEmpty() ? url.toString() : url.host()), 8000);
		return nullptr;
	}
	if (!user_initiated &&
	     !m_policy->is_allowed(policy::feature::popups, asker)) {
		m_status->showMessage(
		  QString("Blocked a window %1 tried to open. Allow popups for this "
		           "site to let it through.")
		      .arg(asker.isEmpty() ? QStringLiteral("this page") : asker), 8000);
		return nullptr;
	}

	// Under the tab that asked, where the tree shows the relationship; at the
	// root if the asking tab cannot be found, which beats dropping it.
	//
	// **This comment described the design and the code did something else** for
	// as long as a tab could hold no children: the node went to `n->parent`, so
	// a window opened from a link became a *sibling* of the page that opened it
	// and the relationship the tree was supposed to show was not recorded
	// anywhere. Sub-tabs (sec 5.5) lifted that restriction, and this is the line
	// that had been waiting for it.
	node *parent = nullptr;
	if (from) {
		const QString id = m_views_by_id.key(from);
		if (node *n = id.isEmpty() ? nullptr : m_model->node_by_id(id))
			parent = n;
	}
	node *made = m_model->add_tab(parent, url.host().isEmpty() ? url.toString()
	                                                            : url.host(),
	                               url.toString());
	if (!made)
		return nullptr;
	save_tree_soon();

	if (user_initiated && background) {
		// **A middle-click or Ctrl+click: a tab, and do not take me to it.**
		// The engine says so and nothing was listening, so this arrived as an
		// ordinary user-initiated request and went straight to `open_node`,
		// which shows what it opens. The standard gesture for a background
		// tab did the one thing it is chosen to avoid.
		//
		// **The request is declined rather than adopted**, which leaves
		// `window.opener` null -- and that is the right answer here rather
		// than a shortcut. An opener exists so a popup can talk back to the
		// page that spawned it, which is the `InNewWindow` and `InNewDialog`
		// case; a middle-clicked link has nothing to say to anybody, and the
		// comment above `allow_navigation` records why an opener is given as
		// narrowly as possible. Declining is explicitly supported: the seam's
		// own header says leaving `adopt` null means "I have handled the url
		// myself".
		//
		// So this loads the page here, through the same bounded warm-up a
		// background tab gets -- which also means it respects the live-view
		// cap rather than making a renderer the person did not ask for.
		preload_node(made);
	} else if (user_initiated) {
		// Without loading when the request is being adopted: `openIn` does the
		// navigation, and doing it here as well would fetch a one-time url
		// twice -- which for an OAuth popup means spending the state parameter
		// before the real navigation uses it.
		open_node(made, /*load_now=*/adopt == nullptr);
		if (adopt)
			*adopt = m_views_by_id.value(made->id, nullptr);
	} else {
		// Allowed, but not given the foreground: a page that opens a window
		// while you are reading is not entitled to take the page away from you.
		//
		// **It does get loaded, though, which it did not before.** Not taking
		// the foreground used to mean not being fetched either, so the row sat
		// there and the click paid for it later. The two are separate
		// questions and this answers them separately: no, it may not have the
		// screen; yes, it may have its page.
		m_status->showMessage(QString("%1 opened a window; it is a new tab.")
		                          .arg(asker.isEmpty() ? QStringLiteral("This page")
		                                                : asker), 6000);
		preload_node(made);
	}
	return made;
}

void main_window::refresh_reader_action() {
	if (!m_reader_action)
		return;
	web_view_backend *v = current_view();
	const QString scheme = v ? v->url().scheme() : QString();
	const bool web = scheme == QLatin1String("http") || scheme == QLatin1String("https");
	m_reader_action->setEnabled(v && v->can_show_html() && (web || m_reader.contains(v)));
	m_reader_action->setChecked(v && m_reader.contains(v));
}

// **Reader mode, in the tab itself.** The extractor reads the page in the
// isolated world (`reader_extract.h`), and the document built from its answer
// (`reader_page.h`) is shown with the page's address as its base -- so Back
// returns to the page, the tree keeps its address, and the article's links
// and pictures resolve. Turning it off loads the page again rather than going
// back, which would leave somewhere else if a link had been followed.
void main_window::toggle_reader() {
	web_view_backend *v = current_view();
	if (!v || !v->can_show_html())
		return;
	if (auto it = m_reader.find(v); it != m_reader.end()) {
		const QUrl page = it->page;
		m_reader.erase(it);
		v->load(page);
		refresh_reader_action();
		return;
	}
	const QUrl page = v->url();
	if (page.scheme() != QLatin1String("http") && page.scheme() != QLatin1String("https")) {
		refresh_reader_action();
		return;
	}
	m_status->showMessage("Finding the article…", 3000);
	QPointer<QObject> alive(v);
	v->run_probe(reader_extract::source(), [this, v, alive, page](const QString &json) {
		if (!alive || v != current_view() || v->url() != page) {
			refresh_reader_action();
			return;
		}
		reader_extract::article a;
		QString why;
		if (!reader_extract::parse(json, &a, &why)) {
			m_status->showMessage(why, 6000);
			refresh_reader_action();
			return;
		}
		const bool dark = palette().color(QPalette::Window).lightness() < 128;
		m_reader.insert(v, reader_state{ page, 0 });
		v->show_html(reader_page::build(a, page, dark), page);
		refresh_reader_action();
	});
}

// **A page that keeps its article from the person, shown as a crawler is
// sent it** -- the holder's decision, 2026-10-30: "we load pages as crawlers
// if it helps". Only for a page that says in its JSON-LD that it is not free
// and whose paid part is not in the tab: a subscriber who is signed in has
// that part, and is never asked about. Then the address is fetched as each
// client in `agent_fetch`'s catalog, with no cookies, and an answer that
// holds more (`agent_fetch::helps`) is shown in the tab without its scripts,
// at the page's own address. The status line says so, and a reload shows
// the page as sent to the person.
void main_window::try_crawler_copy(web_view_backend *view) {
	if (!view || !view->can_show_html())
		return;
	const QUrl page = view->url();
	// The copy's own load, and any later load of the same page in this tab
	// -- the reload that shows it as sent to the person -- are left alone;
	// going anywhere else ends it.
	if (auto it = m_crawler_copy.find(view); it != m_crawler_copy.end()) {
		if (it->page == page) {
			++it->loads;
			return;
		}
		m_crawler_copy.erase(it);
	}
	if (m_reader.contains(view) ||
	    (page.scheme() != QLatin1String("http") && page.scheme() != QLatin1String("https")) ||
	    m_crawler_refused.contains(page.host()))
		return;
	QPointer<QObject> alive(view);
	if (m_crawler_pending.value(view) == page)
		return;
	// The page itself is sent only when its JSON-LD says it is not free:
	// every load asks, and the rest are answered with nothing rather than
	// with their whole document (908 KB for one news front page).
	m_crawler_pending.insert(view, page);
	view->run_probe(QStringLiteral(
	  "(function () {"
	  "  var ld = '';"
	  "  document.querySelectorAll('script[type=\"application/ld+json\"]')"
	  "    .forEach(function (s) { ld += s.textContent; });"
	  "  if (!/\"isAccessibleForFree\"\\s*:\\s*\"?false/i.test(ld)) return '';"
	  "  var h = document.documentElement.outerHTML;"
	  "  return h.length < 4000000 ? h : ''; })()"),
	  [this, view, alive, page](const QString &html) {
		if (!alive)
			return;
		if (view->url() != page || html.isEmpty()) {
			m_crawler_pending.remove(view);
			return;
		}
		const agent_fetch::reading tab =
		  agent_fetch::read(QStringLiteral("this tab"), 200, html.toUtf8());
		if (!tab.declared_paywall) {
			m_crawler_pending.remove(view);
			return;
		}
		// **The paid part is in the page.** Either somebody signed in has
		// it, or the page sent it and hides it -- a soft paywall. Which, the
		// page itself says.
		if (tab.paywalled_present) {
			m_crawler_pending.remove(view);
			reveal_paid_part(view, page, tab.paywalled_selector);
			return;
		}
		auto *fetcher = new agent_fetcher(this);
		fetcher->fetch_all(page, [this, view, alive, page, tab, fetcher](
		                           const QList<agent_fetch::reading> &answers) {
			fetcher->deleteLater();
			if (!alive)
				return;
			m_crawler_pending.remove(view);
			if (view->url() != page || m_reader.contains(view))
				return;
			const int i = agent_fetch::helps(tab, answers);
			const QString html = i < 0 ? QString() : agent_fetch::servable(answers[i]);
			if (html.isEmpty()) {
				m_crawler_refused.insert(page.host());
				if (view == current_view())
					m_status->showMessage(
					  QString("%1 keeps the rest of this article from crawlers "
					          "too.").arg(page.host()), 6000);
				return;
			}
			const QString &name = answers[i].agent;
			const QString who =
			  name == QLatin1String("browser")     ? QStringLiteral("a first-time visitor")
			: name == QLatin1String("from-google") ? QStringLiteral("a visitor from Google")
			: name == QLatin1String("googlebot")   ? QStringLiteral("Google's crawler")
			: name == QLatin1String("bingbot")     ? QStringLiteral("Bing's crawler")
			: name == QLatin1String("facebook")    ? QStringLiteral("Facebook's link preview")
			: name == QLatin1String("twitterbot")  ? QStringLiteral("X's link preview")
			                                       : name;
			m_crawler_copy.insert(view, reader_state{ page, 0 });
			view->show_html(html, page);
			if (view == current_view())
				m_status->showMessage(
				  QString("Showing the article as %1 is sent it: the page sent "
				          "you a teaser. Reload to see it as sent to you.")
				    .arg(who), 12000);
		});
	});
}

// **A paywall that hides what it sent** -- the paid part is in the page,
// under the selector the JSON-LD names, and the page keeps it from view: it
// is not displayed, it is hidden, faded or blurred, or it is cut to a sliver
// of its height. A subscriber who is signed in sees it, so nothing is done
// unless most of its text is out of sight. Then a stylesheet shows it, and
// lets the page scroll again, since a paywall's overlay usually stops it.
//
// The stylesheet is adopted, not inserted as a `<style>`, for the reason the
// cosmetic filter learned: a page whose policy refuses inline style would
// refuse that, and be told. Only a class selector is used, the shape
// `agent_fetch::servable` already accepts; anything else is left alone
// rather than put into script.
//
// Shown in the tab it is in, with no load, and Reload shows the page as sent
// to the person -- the crawler copy's record and rule, which is why it is
// kept there.
void main_window::reveal_paid_part(web_view_backend *view, const QUrl &page,
                                   const QString &selector) {
	static const QRegularExpression cls(QStringLiteral("^\\.([A-Za-z0-9_-]+)$"));
	const QRegularExpressionMatch m = cls.match(selector.trimmed());
	if (!m.hasMatch())
		return;
	QPointer<QObject> alive(view);
	view->run_probe(QString::fromLatin1(
	  "(function (cls) {"
	  "  var els = document.getElementsByClassName(cls), text = 0, hidden = 0;"
	  "  for (var i = 0; i < els.length; i++) {"
	  "    var e = els[i], t = (e.textContent || '').replace(/\\s+/g, ' ').length;"
	  "    var cs = getComputedStyle(e);"
	  "    text += t;"
	  "    if (!e.getClientRects().length || cs.visibility === 'hidden' ||"
	  "        parseFloat(cs.opacity) < 0.2 || /blur/.test(cs.filter) ||"
	  "        (e.scrollHeight > 200 && e.clientHeight < e.scrollHeight / 2))"
	  "      hidden += t;"
	  "  }"
	  "  if (text < 200 || hidden * 2 < text) return 'shown';"
	  "  try {"
	  "    var s = new CSSStyleSheet();"
	  "    s.replaceSync('.' + cls + '{display:block!important;"
	  "visibility:visible!important;max-height:none!important;height:auto!important;"
	  "overflow:visible!important;opacity:1!important;filter:none!important}"
	  "html,body{overflow:auto!important}');"
	  "    document.adoptedStyleSheets ="
	  "      Array.prototype.slice.call(document.adoptedStyleSheets).concat([s]);"
	  "  } catch (x) { return 'refused'; }"
	  "  return 'revealed ' + hidden;"
	  "})('%1')").arg(m.captured(1)),
	  [this, view, alive, page](const QString &said) {
		if (!alive || view->url() != page || !said.startsWith(QLatin1String("revealed")))
			return;
		m_crawler_copy.insert(view, reader_state{ page, 0 });
		if (view == current_view())
			m_status->showMessage(
			  QStringLiteral("The rest of this article was in the page, hidden; it "
			                 "is shown now. Reload to see the page as sent to you."),
			  12000);
	});
}

void main_window::report_render_crash(const QString &host) {
	set_loading(false);
	if (m_progress)
		m_progress->hide();
	m_status->showMessage(host.isEmpty()
	                          ? QStringLiteral("This page stopped responding. "
	                                            "Reload to try again.")
	                          : QString("%1 stopped responding. Reload to try "
	                                     "again.").arg(host));
	m_page_note = true;

	// **And hold fewer pages from here on.** A renderer that died is most often
	// a machine that ran out of memory, and the browser's answer to that must
	// not be to go on keeping the same number of engine processes alive. Halved
	// per crash down to a floor, for the rest of the session only: it is a
	// response to what this machine is doing today, not a decision about what
	// the person wants, so it is never written to the settings file.
	const int before = live_view_cap();
	m_crash_cap = qMax(k_crash_floor, before / 2);
	if (m_crash_cap < before) {
		qWarning("live views: %d -> %d after a renderer crash", before,
		          m_crash_cap);
		// Keep whatever is showing; everything else is fair game.
		QString showing;
		if (web_view_backend *v = current_view())
			showing = m_views_by_id.key(v);
		enforce_live_cap(showing);
		update_status();
	}
}

void main_window::show_link_target(const QUrl &url) {
	// **Only when a target was actually on screen**, which this did not check.
	// An engine emits an empty `linkHovered` on an ordinary page load as well
	// as when the pointer leaves a link, so clearing unconditionally wiped
	// whatever else the status bar was saying every time a page came up --
	// including `suspend_node`'s "could not save this tab's history", which is
	// posted one beat before the tab it made room for starts loading. Same
	// rule as `page_changed` below, which is where `m_link_shown` came from.
	const bool was_shown = m_link_shown;
	m_link_shown = !url.isEmpty();
	if (url.isEmpty()) {
		// Not a timed message: the pointer left the link, and a target left on
		// screen after that is a claim about where the pointer is now.
		if (was_shown)
			m_status->clearMessage();
		return;
	}
	const QString text = url.toString();
	const int room = 110;
	m_status->showMessage(text.size() <= room
	                          ? text
	                          : text.left(room / 2) + QChar(0x2026) +
	                                text.right(room / 2 - 1));
}

// The page in front of you changed, whether by opening a tab, switching to
// another, or losing the one that was there. Everything the chrome asserts
// about a page is re-derived here rather than at each of the four callers.
void main_window::page_changed() {
	if (!m_stack)
		return;              // still being built; nothing to say yet
	show_suggest_list(false);
	set_loading(false);
	if (m_progress) {
		m_progress->hide();
		m_progress->setValue(0);
	}
	// **And then ask the tab actually in front of you.** The reset above is
	// right for the tab being left and was applied to the tab being arrived
	// at as well, so switching back to a page still on its way showed no
	// progress bar and a Reload button where the only useful thing to do is
	// Stop -- and pressing it restarted the load rather than stopping it.
	// `open_node` records the direction that was fixed, where it calls this:
	// "the bar would otherwise report the last tab's load against this one".
	// That is the same claim, made false the other way round -- and it
	// survived the fix that named it.
	//
	// Measured with a navigation to 192.0.2.1, which is routed nowhere: the
	// button went back to Reload on return and stayed there while the tab
	// went on loading.
	//
	// The media affordance is the same claim in the toolbar and was the sixth
	// piece of state this function did not re-derive.
	// `refresh_media_affordance` runs only when something is *detected*, and a
	// page with no media raises no detection -- so a tab that had found two
	// streams left "Media (2)" on the toolbar of every page switched to
	// afterwards, offering a list belonging to a site no longer on screen.
	// The count is kept per host, which is why asking it again is enough.
	if (web_view_backend *v = current_view()) {
		const auto at = m_loading_views.constFind(m_views_by_id.key(v));
		if (at != m_loading_views.constEnd()) {
			set_loading(true);
			if (m_progress) {
				m_progress->setValue(at->percent);
				m_progress->show();
			}
		}
		refresh_media_affordance(v->url().host());
	} else {
		// No page at all, so there is nothing to offer media for. Said
		// separately because `refresh_media_affordance` asks the current view
		// for its host and there is not one.
		if (m_media_action)
			m_media_action->setVisible(false);
		// Nor an address: the bar went on naming the tab just closed. Something
		// typed there is the person's, and stays.
		if (m_address && !m_address->isModified())
			m_address->clear();
	}
	if (m_find)
		m_find->clear_result();
	// Only what this window put there. Clearing unconditionally would wipe
	// whatever else the status bar was saying -- "Ready" at startup, or the
	// result of the action that caused this.
	if (m_link_shown) {
		m_status->clearMessage();
		m_link_shown = false;
	}
	update_navigation();
	update_window_title();
	// An open Find Media follows the tab in front of you.
	bind_media_ui();
}

void main_window::set_loading(bool loading) {
	if (m_loading == loading || !m_reload_action)
		return;
	m_loading = loading;
	if (loading) {
		m_reload_action->setText("&Stop");
		m_reload_action->setToolTip("Stop loading");
		m_reload_action->setIcon(themed_icon("stop", { "process-stop" }, style(),
		                                      QStyle::SP_BrowserStop));
	} else {
		m_reload_action->setText("&Reload");
		m_reload_action->setToolTip("Reload");
		m_reload_action->setIcon(themed_icon("reload", { "view-refresh" }, style(),
		                                      QStyle::SP_BrowserReload));
	}
}

void main_window::on_load_progress(int percent) {
	// Something is loading, so whatever the status bar was saying about the
	// last page -- a crash notice, in particular -- has been acted on.
	//
	// **Only what a page put there, which this used to ignore.** The two
	// sticky lines it exists to retire are the crash notice and the startup
	// "Ready"; it was clearing the bar unconditionally, so any message posted
	// in the moments before a navigation was wiped before anybody could read
	// it. That is not hypothetical -- `suspend_node`'s "could not save this
	// tab's history" is posted from inside `open_node`, one beat before the
	// tab it made room for starts loading, so the notice was destroyed every
	// single time by the very load that caused it. `page_changed` above
	// already draws this distinction with `m_link_shown` and says why;
	// this is the same rule, applied to the other clearer.
	if (!m_loading && m_page_note) {
		m_status->clearMessage();
		m_page_note = false;
	}
	set_loading(true);
	m_progress->setValue(percent);
	if (!m_progress->isVisible())
		m_progress->show();
}

// **A page that does not arrive has to say so.** Chromium draws its own error
// document for a network failure, but nothing was drawn for the cases it
// handles silently, and the bar would simply have sat at whatever it reached.
// The host rather than the whole url: what failed is a site, and a url long
// enough to be interesting is long enough to push the rest of the status bar
// off the end.
void main_window::on_load_finished(bool ok) {
	set_loading(false);
	m_progress->hide();
	m_progress->setValue(0);
	if (ok) {
		m_cert_url.clear();
		return;
	}
	// **The specific answer wins, for the page it was about.** A refused
	// certificate fails the load, so this arrives immediately afterwards, and
	// replacing "its certificate could not be trusted" with "could not be
	// loaded" would lose the only part that said what to do differently.
	// Matched on the host rather than remembered as a flag: an unrelated
	// failure later has a different host and speaks for itself.
	web_view_backend *failed = current_view();
	if (!m_cert_url.isEmpty() && failed &&
	     failed->url().host() == m_cert_url.host()) {
		m_cert_url.clear();
		return;
	}
	web_view_backend *v = current_view();

	// **And a notice that arrived while this load was still running wins for
	// the same reason the certificate one does: it is more specific.** The
	// person pressed Stop, or refused a popup, or was told a setting could not
	// be saved -- all of those are about something they just did, and "it
	// could not be loaded" is about a navigation that had already given up.
	//
	// Measured as an intermittent in `try_navigate`: a blocked popup says so,
	// and a DNS failure for a *previous* navigation lands a moment later and
	// replaces the only sentence that said why the window did not open. Which
	// of the two a person sees was decided by a resolver.
	//
	// Only while the load's own start is known -- a load that never reported
	// progress leaves no entry, and then this says its piece as before.
	const auto at = v ? m_loading_views.constFind(m_views_by_id.key(v))
	                  : m_loading_views.constEnd();
	if (at != m_loading_views.constEnd() && at->started > 0 &&
	     m_status_at > at->started && !m_status->currentMessage().isEmpty())
		return;

	const QString host = v ? v->url().host() : QString();
	m_status->showMessage(host.isEmpty()
	                          ? QStringLiteral("That page could not be loaded.")
	                          : QString("%1 could not be loaded.").arg(host),
	                       6000);
}

void main_window::update_window_title() {
	web_view_backend *v = current_view();
	QString page = v ? v->page_title().trimmed() : QString();
	// **An empty page is named as its row is**, "New tab": Chromium titles
	// it with its address, and the window said "about:blank -- Hydra" over a
	// row that said "New tab" (2026-12-11, a new user's Ctrl+T).
	if (v && (v->url().isEmpty() || v->url().scheme() == QLatin1String("about") ||
	          page.startsWith(QLatin1String("about:")))) {
		node *n = m_model ? m_model->node_by_id(m_views_by_id.key(v)) : nullptr;
		page = n ? m_model->index_for_node(n).data(Qt::DisplayRole).toString().trimmed()
		         : QString();
	}
	if (page.isEmpty() && v)
		page = v->url().host();
	if (page.size() > 70)
		page = page.left(69) + QChar(0x2026);
	setWindowTitle(page.isEmpty() ? QStringLiteral("Hydra")
	                               : page + QStringLiteral(" \u2014 Hydra"));
}

void main_window::sync_page_context() {
	web_view_backend *v = current_view();
	if (!v)
		return;
	const QUrl u = v->url();
	// The key belongs to the page that raised it: a new document has not asked
	// for anything yet, and a tick left over from the last one would claim a
	// fill that did not happen here. The button stays where it is; only what
	// it says and whether it can be pressed go back to the start.
	reset_key_action();
	// **A page change abandons an in-progress element pick.** `begin()` armed
	// it with the url of the view that was in front then, so a pick made after
	// switching tabs (or after this view navigated) would be scoped to the
	// wrong page. Cancelling here, with the gate in `element_picked`, makes a
	// pick after the change a no-op until the user starts one afresh.
	if (m_picker && m_picker->active())
		m_picker->cancelled();
	// The autofill origin is this view's own, set on its per-view controller
	// from that view's navigation -- not from here, which reads the current
	// view and was the shared object's cross-tab bug.
}

void main_window::suspend_node(node *n) {
	if (!n)
		return;
	web_view_backend *view = m_views_by_id.value(n->id, nullptr);
	if (!view)
		return;

	// Never tear down the view a kiosk session is presenting. Without this the
	// live-view cap could suspend the tab that is currently fullscreen.
	if (m_kiosk && m_kiosk->active() && m_kiosk->view() == view)
		return;

	// **Nor the one that is recording**, which is the same case and was not
	// covered. Capture is armed on a view and left to run while you use other
	// tabs -- `toggle_capture` says so, removing the hook from the view that
	// was armed rather than the one showing -- so the capturing tab is exactly
	// the tab the LRU picks first. Suspending it destroys the view, and with
	// it the injected `MediaSource` hook that feeds the proxy: bytes stop
	// arriving, the action stays checked, and twelve seconds later the window
	// says "the page has stopped feeding its player", which blames the page
	// for something the browser did.
	//
	// Declined rather than stopped-and-reported, matching kiosk above: the
	// cap's job is to reclaim memory from tabs nobody is using, and a tab
	// writing a file is being used.
	if (!m_capture_url.isEmpty() && m_capture_view == view)
		return;

	// **The one save whose failure cannot be "in this session only".** Every
	// other store keeps its copy in memory when a write fails, so
	// `saved_or_said`'s line is true there. Here the view is torn down four
	// statements below and the blob is the only copy of where this tab had
	// been: a write that did not land is the back/forward history gone, and
	// the tab comes back next launch at its address with nothing behind it.
	//
	// Torn down anyway, because the alternative is worse. Refusing to suspend
	// on a full disk leaves the live-view cap unable to evict anything, which
	// is unbounded memory on a machine that is already in trouble. The url
	// survives in the tree either way; what is lost is the history, so that
	// is what the message names.
	if (m_state && !m_state->save(n->id, view->save_state()) && m_status)
		m_status->showMessage(
		    QString("Could not save this tab's history — %1 will come back at "
		             "its address with nothing behind it.")
		        .arg(n->title.isEmpty() ? QStringLiteral("the tab") : n->title),
		    12000);

	// **The zoom the window did not set itself.** `step_zoom` records what it
	// applies, so a zoom chosen from the menu survives a suspend. Chromium
	// also zooms on Ctrl+wheel, on its own and without telling anybody --
	// measured on a bare QWebEngineView, 1.00 to 1.10 from one notch -- and
	// that route wrote only the engine's own factor. So the same feature was
	// remembered by one of its two routes: `apply_zoom` restored 1.0 on the
	// way back and the page came back unzoomed.
	//
	// Read here rather than watched for, because this is the moment the value
	// is about to stop existing, which is the same reason the blob above is
	// written here. 100% is the absence of a setting rather than a setting, as
	// in `step_zoom`, or every tab ever looked at grows an entry.
	if (const double z = view->zoom_factor(); qFuzzyCompare(z, 1.0))
		m_zoom.remove(n->id);
	else
		m_zoom.insert(n->id, z);
	// `saved_or_said`'s wording is honest here where it is not for the blob
	// above: `m_zoom` is the window's, not the view's, so a failed write
	// really does leave the zoom in this session only.
	saved_or_said(save_zoom(), "the zoom for this tab");

	if (view == current_view())
		m_stack->setCurrentIndex(0);  // back to placeholder
	QWidget *w = view->widget();
	m_stack->removeWidget(w);
	m_views_by_id.remove(n->id);
	m_lru.removeAll(n->id);
	w->deleteLater();   // the backend is parented to its widget and goes too

	n->type = node_type::suspended_tab;
	m_model->refresh_node(n);
	mark_dirty();
	update_status();
	page_changed();
}

void main_window::touch_lru(const QString &id) {
	m_lru.removeAll(id);
	m_lru.prepend(id);
}

// **Asked rather than stored**, because all three inputs can move while the
// browser runs: the setting from the dialog, the crash ceiling from a renderer
// dying, and the environment override which is fixed but read here so there is
// one place that knows the order.
int main_window::live_view_cap() const {
	int n = settings_store::live_view_cap();
	if (qEnvironmentVariableIsSet("HYDRA_MAX_LIVE_VIEWS")) {
		const int forced = qEnvironmentVariableIntValue("HYDRA_MAX_LIVE_VIEWS");
		if (forced > 0)
			n = forced;
	}
	if (m_crash_cap > 0)
		n = qMin(n, m_crash_cap);
	if (m_pressure_cap > 0)
		n = qMin(n, m_pressure_cap);
	return qBound(1, n, 64);
}

// **One tab per check while memory stays short**, the least recently used,
// rather than down to the floor at once: a machine that is short by one
// tab's worth gives up one tab. The figures have a gap between short and
// recovered, so a machine at the line does not suspend and restore in turn.
// `HYDRA_MEMINFO` names another file, for the tests.
void main_window::check_memory_pressure() {
	const QString path = qEnvironmentVariableIsSet("HYDRA_MEMINFO")
	                       ? qEnvironmentVariable("HYDRA_MEMINFO")
	                       : QStringLiteral("/proc/meminfo");
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly))
		return;
	const double share = memory_pressure::available_share(f.read(1 << 16));
	if (share < 0)
		return;
	if (share >= memory_pressure::k_recovered) {
		if (m_pressure_cap > 0) {
			m_pressure_cap = 0;
			update_status();
		}
		return;
	}
	if (share >= memory_pressure::k_low)
		return;
	const int live = int(m_views_by_id.size());
	const int lowered = qMax(k_crash_floor, live - 1);
	if (m_pressure_cap > 0 && lowered >= m_pressure_cap)
		return;   // already at the floor, or nothing more to give
	if (lowered >= live)
		return;
	m_pressure_cap = lowered;
	QString showing;
	if (web_view_backend *v = current_view())
		showing = m_views_by_id.key(v);
	enforce_live_cap(showing);
	update_status();
	m_status->showMessage(QString("Memory is short (%1% free): a tab you have not "
	                              "looked at lately was put to sleep, and reloads "
	                              "when you go back to it.")
	                        .arg(int(share * 100)), 8000);
}

void main_window::enforce_live_cap(const QString &keep_id) {
	// Victims that declined, so the loop cannot offer the same one twice.
	QSet<QString> refused;
	while (m_views_by_id.size() > live_view_cap()) {
		QString victim;
		for (auto it = m_lru.crbegin(); it != m_lru.crend(); ++it) {
			if (*it != keep_id && !refused.contains(*it) &&
			     m_views_by_id.contains(*it)) {
				victim = *it;
				break;
			}
		}
		if (victim.isEmpty())
			break;
		if (node *n = m_model->node_by_id(victim)) {
			suspend_node(n);
			// **It goes only if it agreed to go.** `suspend_node` declines for
			// a view a kiosk session is presenting and for one that is
			// recording, and this `continue` used to hand the loop the same id
			// again: over the cap with a protected view as the oldest entry,
			// it spun on the UI thread for ever. Latent since the kiosk guard
			// was written and reachable the moment a second reason to decline
			// existed -- found by a test that hung rather than failed, which is
			// how this class announces itself.
			if (m_views_by_id.contains(victim))
				refused.insert(victim);
			continue;
		}
		// A victim the tree no longer knows. This used to `break`, which meant
		// one unresolvable entry stopped the cap being enforced *at all* for the
		// rest of the session -- silently, and the symptom would have been
		// memory rather than anything pointing here. Drop the entry and carry
		// on; `forget_subtree` should have removed it already, so reaching this
		// is a belt-and-braces path rather than the expected one.
		//
		// **And drop the view, not only the entry.** This forgot the id and
		// left the widget in the stack, alive and possibly showing -- which is
		// half of the exact state `about_to_remove` exists to prevent: a view
		// "in the stack showing a page for a tab that no longer existed",
		// minus the map entry that was the only way left to reach it. The belt
		// was there and the braces were not. `forget_view` is the same
		// disposal `forget_subtree` does, shared rather than copied, because
		// two sites doing one job with one of them incomplete is how today's
		// id-collision defect went unnoticed too.
		forget_view(victim);
		m_lru.removeAll(victim);
		m_views_by_id.remove(victim);
	}
}

#ifdef Q_OS_ANDROID
// Open whatever another application asked this browser to show, if anything.
//
// `take_view_url` is destructive by design -- see `android_intents.h` -- so
// this is safe to call on every activation and does nothing on all but the
// first after a request.
void main_window::open_handed_url() {
	const QString handed = android_intents::take_view_url();
	if (handed.isEmpty())
		return;
	const QUrl url = QUrl::fromUserInput(handed);
	if (!url.isValid())
		return;
	// **A link that is not a page is answered as one clicked in a page is**
	// (`open_external_url`): a magnet becomes a download. Opened as a page, a
	// magnet handed over by another app gave a blank tab with the link in its
	// address bar (emulator, 2026-10-31).
	if (!renders_as_page(url)) {
		open_external_url(url);
		return;
	}
	// And a .torrent file handed over -- by a file manager, or another app's
	// download -- is started rather than shown as a page of bytes.
	if (url.isLocalFile() && url.path().endsWith(".torrent", Qt::CaseInsensitive) &&
	    m_downloads->source_for(url)) {
		start_download(url);
		return;
	}
	open_url(url);
}
#endif

// **The caches a backend cannot reach, dropped when somebody asks to be
// forgotten.** `clear_browsing_data` covers cookies, the cache and visited
// links, and goes straight from the settings page or from kiosk mode to the
// view factory -- so these two, which live here, survived every clear there
// was.
//
// The one that matters is `m_session_permissions`. It holds the answers given
// to permission prompts by somebody who chose **not** to have them remembered,
// and a hit in it skips the prompt entirely. On a public screen with kiosk's
// `clear_between_sessions` on, that meant the next person inherited the last
// person's camera: the site asks, the cache answers, no dialog appears. And
// the direction is the wrong way round -- an answer that *was* remembered goes
// into the site rules, where the shield shows it and anyone can take it back,
// so choosing the more private option produced the less private outcome.
//
// `m_antiadblock_fixed` goes with it as a record of which sites were visited
// and found to be running adblock detection, which is browsing history by
// another name.
// **A save that failed used to look exactly like one that worked.**
// `filter_list::save`, `policy_engine::save` and their siblings were made to
// report honestly -- `QSaveFile`, `return f.commit()`, false on a disk that is
// full or a profile that cannot be written -- and every caller discarded the
// answer. So the change was gone and nothing said so until the next launch.
//
// The policy one is the sharpest, because the code beside it says why it saves
// at that instant: an answer to a permission prompt is the kind of decision
// somebody would be furious to give twice. A failed save produces exactly the
// outcome that immediacy exists to prevent, and produced it silently.
//
// The status bar is the honest channel here. It cannot fix the disk, and a
// modal would interrupt whatever the person was doing over something they
// probably cannot act on this second -- but they can be told, and they can
// stop trusting that the setting stuck.
bool main_window::saved_or_said(bool ok, const QString &what) {
	if (!ok && m_status) {
		m_status->showMessage(
		    QString("Could not save %1 — the change is in this session only.")
		        .arg(what), 12000);
		m_page_note = false;   // as in keep_or_disown: this is the window's
	}
	return ok;
}

bool main_window::keep_or_disown(bool loaded, QString *path,
                                  const QString &what) {
	if (loaded || path->isEmpty() || !QFileInfo::exists(*path))
		return true;
	qCritical("%s: %s exists and could not be read; it will not be written to "
	           "this session", qPrintable(what), qPrintable(*path));
	if (m_status)
		m_status->showMessage(
		    QString("%1 could not be read (%2). Nothing will be saved to it "
		             "this session, so what is in it is still there.")
		        .arg(what, QFileInfo(*path).fileName()), 0);
	// Not a page note: the next navigation must not retire it. Only the
	// startup "Ready" and the crash notice are the page's to clear, and this
	// line outlives both by design -- it is true for the whole session.
	m_page_note = false;
	path->clear();
	return false;
}

void main_window::warn_no_tree(const QString &path) {
	// **A refused load is not the same as nowhere to save, and saying so when
	// there is somewhere would be a lie the person cannot check.** `load_tree`
	// returns false in two states: refused with nothing assigned, which is
	// this one, and refused but rescued to a `.new` name beside a file it
	// could not read -- where the session persists perfectly well. The caller
	// cannot tell those apart from the return value, so the condition lives
	// here beside the claim, as `keep_or_disown`'s does.
	if (!m_tree_path.isEmpty())
		return;
	qCritical("tree: nothing will be saved this session -- no tree could be "
	           "loaded (last tried %s)", qPrintable(path));
	if (m_status)
		m_status->showMessage(
		    QString("No tab tree could be opened (%1). Nothing will be saved "
		             "this session -- tabs, view state and history are this "
		             "window only.")
		        .arg(path.isEmpty() ? QStringLiteral("no path")
		                             : QFileInfo(path).fileName()), 0);
	// As in `keep_or_disown`: true for the whole session, so the next
	// navigation must not retire it.
	m_page_note = false;
}

void main_window::note_new_tree(const QString &path) {
	qWarning("tree: %s did not exist; started a new, empty tree there",
	         qPrintable(path));
	if (m_status)
		m_status->showMessage(
		    QString("%1 did not exist, so this is a new, empty tab tree. If you "
		             "meant an existing one, check the name.")
		        .arg(QFileInfo(path).fileName()), 20000);
}

stream_context main_window::page_context(web_view_backend *v) const {
	stream_context ctx;
	if (!v)
		return ctx;
	ctx.referer = v->url().toString();
	// **Left empty when the backend cannot say what it sends**, rather than
	// guessed. A wrong User-Agent is worse than the transport's own, which is
	// at least honest about being a library; `local_proxy` only sets the
	// header when this is non-empty.
	if (m_factory) {
		ctx.user_agent = m_factory->user_agent();
		// **The half that was missing.** `local_proxy` has replayed cookies to
		// the CDN since sec 11.3, and nothing ever filled the field -- so a
		// stream whose CDN checks cookies answered 403 and the context looked
		// complete. The factory watches the engine's store now; a backend that
		// cannot answer returns empty and the header is simply not sent.
		//
		// **A resolver rather than a header**, because the first version filled
		// it from `v->url()` -- the page -- and every consumer sent that to
		// somewhere else. See `stream_context::cookies_for`: what goes out is
		// now what this browser would send to the url being fetched.
		web_view_factory *factory = m_factory;
		ctx.cookies_for = [factory](const QUrl &to) {
			return factory->cookie_header_for(to);
		};
	}
	return ctx;
}

void main_window::forget_shell_caches() {
	const int answers = int(m_session_permissions.size());
	m_session_permissions.clear();
	// **And what has been said about refusals**, so the first attempt after a
	// forget is explained again. It is not a browsing record worth counting --
	// nothing in it is a site's doing -- but leaving it behind would make a
	// cleared browser quieter than a fresh one about the same refusal.
	m_capability_said.clear();

	// **The observed cookies are a browsing record and go with the rest.** The
	// engine's own jar is cleared elsewhere in this path; this is the mirror
	// kept so a stream can carry the page's context, and a clear that dropped
	// one and not the other would leave the browser able to replay cookies it
	// had been told to forget.
	if (m_factory)
		m_factory->forget_cookies();
	// What the site apps read is a browsing record too, and the most private
	// one this browser keeps.
	if (m_messages)
		m_messages->forget_all();
	// And the pictures fetched for them: whose faces were in the list
	// (#messenger-pictures). The directory is named, and only its files go.
	site_pictures::forget_disk(site_pictures::disk_dir());
	// And the photos written for another program (#site-app-export): the
	// directory is named and constant, and is Hydra's own.
	{
		const QString photos = messenger_app::photo_dir();
		if (!photos.isEmpty() && photos.endsWith(QLatin1String("/site-app-photos")))
			QDir(photos).removeRecursively();
	}

	// **The allowance goes with the record of it, or the two disagree.**
	// `m_antiadblock_fixed` is only the note that a host has been dealt with;
	// the thing that changed behaviour is an `ads: allow` rule this browser
	// wrote for that host without being asked. Dropping the note alone leaves
	// the rule standing with nothing remembering that it was automatic -- and
	// the detector's first branch then reads it back as the person's own,
	// telling them "your own setting for this site is left as it is" about a
	// setting they never made.
	//
	// Only the hosts in this set, which are exactly the ones written
	// automatically. A rule somebody set deliberately is theirs and survives a
	// clear, as every other policy does: forgetting is about what browsing
	// left behind, not about undoing decisions.
	// **A published stream carries the page's context**, which is the
	// Referer, the User-Agent and whatever headers a learned extractor named
	// -- and it stays servable on loopback for the life of the process,
	// because `unpublish_all` existed and nothing called it. Clearing is
	// exactly the moment those stop being wanted: the stream was authorised
	// by cookies that have just been deleted, and continuing to serve it from
	// a remembered context is the leak this whole sweep is about.
	//
	// It interrupts anything being watched through the proxy, which is the
	// honest outcome: the confirmation says the clear applies to every site
	// and cannot be undone.
	if (m_local_proxy)
		m_local_proxy->unpublish_all();

	// **The per-site observers, which this function used not to touch.** Five
	// of them ride the interceptor's seam and each keeps a record per host for
	// the life of the process: every url a page requested with its kind and
	// order, every media address, every MSE stream, what was blocked, and what
	// looked like an anti-adblock wall. That is a browsing record in memory,
	// and a clear that dropped cookies and the cache and left it standing was
	// forgetting the parts a site can see and keeping the parts only Hydra
	// can. The same argument the proxy publications above are cleared for.
	//
	// None of them had a caller for `clear_site` anywhere in `src/` either --
	// so nothing had ever emptied any of these, by any route.
	int records = 0;
	if (m_ex_signals)  records += m_ex_signals->clear_all();
	if (m_media)       records += m_media->clear_all();
	records += m_lookups.clear();
	save_lookups();
	if (m_mse)         records += m_mse->clear_all();
	if (m_signals)     records += m_signals->clear_all();
	if (m_antiadblock) records += m_antiadblock->clear_all();
	// What each media reading decided names the page it was on, so it is a
	// browsing record like the rest and goes with them.
	if (m_readings) {
		const int n = m_readings->clear_all();
		records += n;
		if (n > 0 && !m_readings_path.isEmpty())
			saved_or_said(m_readings->save(m_readings_path),
			               "the cleared readings");
	}
	// The rules name channels the person watched, so they go too.
	if (m_channel_rules) {
		const int n = m_channel_rules->clear_all();
		records += n;
		if (n > 0 && !m_channel_rules_path.isEmpty())
			saved_or_said(m_channel_rules->save(m_channel_rules_path),
			               "the cleared channel rules");
	}

	int allowances = 0;
	for (const QString &host : m_antiadblock_fixed) {
		if (m_policy->setting_for(host, policy::feature::ads) ==
		        policy::setting::allow) {
			m_policy->set_setting(host, policy::feature::ads,
			                       policy::setting::unset);
			++allowances;
		}
	}
	m_antiadblock_fixed.clear();

	if (answers > 0 || allowances > 0 || records > 0)
		qInfo("forget: dropped %d session permission answer(s), %d "
		       "automatic ad allowance(s) and %d per-site observation "
		       "record(s)", answers, allowances, records);
}

void main_window::on_tree_activated(const QModelIndex &proxy_index) {
	// Picking a tab is what the drawer was opened for, so it gets out of the
	// way. Leaving it up would cover the page the user just asked for.
	if (m_drawer_mode)
		set_drawer_open(false);
	if (!proxy_index.isValid())
		return;
	node *n = m_model->node_for_index(m_proxy->mapToSource(proxy_index));
	open_node(n);
}

void main_window::on_flat_activated(const QModelIndex &index) {
	if (m_drawer_mode)
		set_drawer_open(false);
	if (!index.isValid() || !m_flat_sort || !m_flat_proxy)
		return;
	const QModelIndex source =
	  m_flat_proxy->mapToSource(m_flat_sort->mapToSource(index));
	open_node(m_model->node_for_index(source));
}

// Open tabs in tree order, depth-first. A suspended tab is an open tab whose
// view was freed, so it belongs in the strip and open_node restores it.
static void collect_open_tabs(node *p, QList<node *> &out) {
	for (node *k : p->children) {
		if (k->type == node_type::open_tab ||
		    k->type == node_type::suspended_tab)
			out << k;
		collect_open_tabs(k, out);
	}
}

node *main_window::activate_adjacent_tab(bool forward) {
	QList<node *> tabs;
	if (m_model && m_model->root())
		collect_open_tabs(m_model->root(), tabs);
	if (tabs.size() < 2)
		return nullptr;
	node *cur = nullptr;
	if (web_view_backend *v = current_view())
		cur = m_model->node_by_id(m_views_by_id.key(v));
	const int idx = tabs.indexOf(cur);
	const int next = idx < 0
	  ? (forward ? 0 : tabs.size() - 1)
	  : (idx + (forward ? 1 : -1) + tabs.size()) % tabs.size();
	open_node(tabs.at(next));
	return tabs.at(next);
}

// Where a new node goes: beside whatever is selected, or at the top level when
// nothing is. Dropping it at the root regardless would be simpler and wrong --
// a new tab made while working inside a folder belongs in that folder.
// Coalesced, because titles arrive in bursts. `titleChanged` fires several
// times during an ordinary page load -- the url, then the real title, sometimes
// a revision from script -- and writing the whole tree for each would be a lot
// of io for one settled answer.
//
// This is the debounce the shell already had for structural saves rather than a
// second one beside it. The first version of this function built its own timer
// and the compiler caught the duplicate member, which is the same "two records
// of one thing" the reorder flag and the live-view map both turned out to be.
// Hand an address to another application.
//
// **The one place where the two platforms mean genuinely different things**, so
// it says which rather than pretending they are the same. On Android this is an
// untyped `ACTION_VIEW`, and the apps that answer for a site are the ones that
// can do what a browser tab cannot: keep audio playing with the screen off.
// YouTube pauses itself when its page is hidden and Android suspends a process
// with no foreground service, so a tab is the wrong container for listening to
// something -- while VLC, NewPipe and YouTube itself run a media notification
// and are built for exactly that.
//
// On desktop it goes to the system's default handler, which for an http address
// is usually another browser. That is a smaller feature and an honest one; it
// is not pretending to be the Android behaviour.
void main_window::open_url_externally(const QUrl &url) {
	if (!url.isValid() || url.scheme().isEmpty() || url.scheme() == "about") {
		m_status->showMessage("There is no address to hand over.", 6000);
		return;
	}
#ifdef Q_OS_ANDROID
	QString error;
	if (!android_intents::open_externally(url, &error))
		m_status->showMessage(error, 8000);
	else
		m_status->showMessage("Handed to another app.", 4000);
#else
	// Not `QDesktopServices` blindly: it answers true for a great many things,
	// and a silent nothing is the failure this project keeps writing down.
	if (!QDesktopServices::openUrl(url))
		m_status->showMessage("Nothing on this system offered to open that "
		                       "address.", 8000);
	else
		m_status->showMessage("Opened in this system's default application.", 4000);
#endif
}

// Everything under `n`, because deleting a folder takes what is inside it and
// each of those may have a view and a state blob of its own.
// The saved state goes too. A blob for a node that no longer exists is
// unreachable by anything except an id collision, which is the one way it
// could ever be read again -- into the wrong tab.
//
// **And the collision is the normal case rather than a remote one**, which is
// what the zoom entry missing from here cost. `tab_tree_model::unused_id`
// hands out the lowest free id, so a deleted tab's id is what the next tab
// gets: delete a tab left at 125% and the tab created after it opened at 125%,
// with nothing on screen saying why.
//
// `m_blobs_dirty` was harmless where it stood -- `flush_blobs` looks each id
// up in `m_views_by_id` and finds nothing -- but it is a note about a node
// that no longer exists, and the id is about to belong to another one.
// **Where a row actually is, rather than where it was filed.**
//
// A node's `url` is the address the tab was created at and does not follow a
// navigation -- the title does, which is the dual meaning `project.md`
// records as the copyright holder's, because the tab lock's pin lives in the
// same field. Anything reporting a row's address to a person wants the page
// in front of them; a row with no live view has only the stored answer, and
// there it is not stale but the only one there is.
//
// **One function because there are two callers and there was nearly a
// third.** Copy Address read the filed url, which handed somebody the page
// they came in at while the address bar beside it showed where they were.
// "Open in Another App" from the tree's context menu had the same bug, and
// the File menu's copy of that entry did not -- it asks `current_view()`. Two
// spellings of one question is how they drift.
QString main_window::address_of(const node *n) const {
	if (!n)
		return QString();
	if (web_view_backend *v = m_views_by_id.value(n->id, nullptr)) {
		const QString live = v->url().toString();
		if (!shown_address(live).isEmpty())
			return live;
	}
	return n->url;
}

// **Deferred and debounced, because this is far too slow to run inside a
// click.** Ticking a subscription's Trusted box emits
// `subscriptions_changed` from the settings dialog's `itemChanged` handler,
// and answering it synchronously meant the whole reload happened before the
// mouse release returned: every enabled list re-read from disk and re-parsed
// by `load_subscriptions`, then `inject_scriptlets` for every live view. The
// holder reported the dialog freezing on the toggle once the crash above it
// was fixed.
//
// 250ms rather than 0 because the report was about ticking AND unticking: a
// zero-interval timer takes the work out of the click but still does it once
// per click, where a debounce collapses a flurry into the one reload whose
// result is the state the person left the box in.
//
// **The freeze itself was not here.** It was `filter_list::replace`, which
// deduplicated with a linear scan per rule and took 55 seconds on the
// holder's EasyList and uBlock filters; see the note there. Measured with that
// fixed, against the same cached copies, the whole reload is about 350ms:
// 170 to parse both, 160 to install, 30 to build the scriptlet source. That
// still runs on the UI thread, and a worker parse installed through
// `replace` is the shape if it ever needs to go -- but at a third of a second
// once per debounced toggle, it is no longer the question it was.
void main_window::reload_subscriptions_soon() {
	if (m_subs_reload_timer)
		m_subs_reload_timer->start();
}

void main_window::reload_subscriptions_now() {
	load_subscriptions();
	for (web_view_backend *v : m_views_by_id)
		inject_scriptlets(v);
}

int main_window::load_subscriptions() {
	if (!m_sub_updater || !m_subscribed)
		return 0;
	// **Accumulated and then installed in one call.** `filter_list::replace`
	// takes the write lock once, so the interceptor thread never sees a
	// half-filled list -- adding rule by rule would leave a window in which
	// the page being loaded is matched against some of them.
	QList<filter_rule> all;
	QList<network_rule> option_rules;
	QSet<QString> cancelled;
	m_scriptlets.clear();
	m_scriptlet_source.clear();
	// Rebuilt in place: every view holds a pointer to it, and a stylesheet is
	// written at load, so a list update reaches each page on its next load.
	generic_cosmetics generic;
	QList<QPair<QString, QString>> lifted;
	QSet<QString> generic_seen;
	QSet<QString> procedural_seen;
	int taken = 0;
	for (const subscription &sub : m_sub_updater->subscriptions()) {
		if (!sub.enabled || sub.file.isEmpty())
			continue;
		QFile body(QDir(m_subs_dir).filePath(sub.file));
		if (!body.open(QIODevice::ReadOnly | QIODevice::Text)) {
			// The index says there is a cached body and there is not. Said out
			// loud rather than treated as an empty list, because those are
			// different facts: one is a subscription that has never fetched
			// and the other is one whose cache has gone.
			qWarning("subscriptions: %s names %s, which could not be read",
			          qPrintable(sub.name), qPrintable(sub.file));
			continue;
		}
		const subscription_read rep = filter_subscription::read(
		  QString::fromUtf8(body.readAll()), 0, sub.trusted);
		if (!rep.ok()) {
			qWarning("subscriptions: %s refused: %s", qPrintable(sub.name),
			          qPrintable(rep.refusal));
			continue;
		}
		for (filter_rule r : rep.rules) {
			// **Which subscription a rule came from, carried on the rule.**
			// `note` holds why a rule was proposed for the AI's own list; for
			// one of these it holds where it came from, which is the same
			// question a person asks of a rule they did not write. Nothing
			// else can answer it once the rules are in one list.
			r.note = sub.name;
			all.push_back(r);
		}
		// **Scriptlets are kept apart from the rules**, because they are not
		// matched against anything -- they are patches applied to a page's own
		// globals from a closed catalog, and conflating the two would put code
		// behind a number that says "rules".
		for (const scriptlet_call &c : rep.calls)
			m_scriptlets.push_back(c);
		option_rules += rep.option_rules;
		for (const QString &c : rep.cancelled)
			cancelled.insert(c);
		for (const QString &g : rep.generic)
			if (!generic_seen.contains(g)) {
				generic_seen.insert(g);
				generic.selectors << g;
			}
		for (const procedural_cosmetic::scoped_rule &r : rep.procedural)
			if (!procedural_seen.contains(r.scope + QLatin1Char('#') + r.selector)) {
				procedural_seen.insert(r.scope + QLatin1Char('#') + r.selector);
				generic.procedural << r;
			}
		lifted += rep.cosmetic_exceptions;
		for (const QString &h : rep.generichide)
			generic.generichide.insert(h);
		for (const QString &h : rep.elemhide)
			generic.elemhide.insert(h);
		taken += rep.accepted;
	}
	// Exceptions after every list is in: an exception in one list lifts a
	// selector another list brought.
	for (const auto &e : lifted)
		generic.add_exception(e.first, e.second);
	generic.seal();
	m_generic = generic;
	// **The person's own list carries scriptlets too, and did not before.**
	// `m_scriptlets` was filled from subscriptions alone, so somebody who
	// knew the rule their site needed could not add it: the only route was to
	// stand up a subscription to hold one line. A scriptlet is also the one
	// rule kind that reaches an ad served from the content's own host, which
	// is the case the network half cannot touch at all.
	//
	// The trusted class is refused on the way in rather than here --
	// `filter_list::evaluate` rejects it at accept time, and `requires_trust`
	// is asked again below so a line that reached the file by any other route
	// is refused as well. Same shape as the cosmetic rules, which are checked
	// at accept time and again where they are applied, so that neither check
	// has to be the only one.
	if (m_filters) {
		for (const filter_rule &r : m_filters->rules()) {
			if (!r.scriptlet || r.scope.isEmpty())
				continue;
			const int at = r.text.indexOf(QStringLiteral("##"));
			QString inside = r.text.mid(at + 2).trimmed();
			if (!inside.startsWith(QStringLiteral("+js(")) ||
			    !inside.endsWith(QLatin1Char(')')))
				continue;
			inside = inside.mid(4, inside.size() - 5);
			scriptlet_call call;
			if (!scriptlets::parse_call(inside, &call, nullptr))
				continue;
			if (scriptlets::requires_trust(call.name))
				continue;
			call.scope = r.scope;
			m_scriptlets.push_back(call);
		}
	}
	// **The counts stay the fetcher's.** Writing them back from here would
	// make the index say what this build read on this launch rather than what
	// the last fetch produced, and the difference between those two is exactly
	// what a reader needs when a build starts reading more of a list.
	// **`$badfilter` across every list**, since the rule one cancels is
	// usually in another: uBlock's own lists cancel EasyList's rules this way.
	if (!cancelled.isEmpty()) {
		for (int i = int(all.size()) - 1; i >= 0; --i)
			if (cancelled.contains(all.at(i).text))
				all.removeAt(i);
		apply_badfilters(cancelled, &option_rules, nullptr);
	}
	m_subscribed->replace(all);
	// **The tracking tags every link carries, taken off whether a list names
	// them or not.** uBlock's default lists remove `fbclid` and a few others
	// but leave `utm_source` and its family to separate URL-cleaning lists, so
	// a link pasted from Facebook kept half of its tracking (measured on the
	// emulator, 2026-10-30; the holder asked for the fat to be cut). These are
	// tags only advertising and analytics read; a list's `@@...$removeparam`
	// lifts any of them on a site that needs one.
	static const char *const k_tracking[] = {
		"$removeparam=/^utm_/", "$removeparam=fbclid", "$removeparam=gclid",
		"$removeparam=dclid", "$removeparam=gbraid", "$removeparam=wbraid",
		"$removeparam=msclkid", "$removeparam=igshid", "$removeparam=mc_cid",
		"$removeparam=mc_eid", "$removeparam=_hsenc", "$removeparam=_hsmi",
		"$removeparam=yclid", "$removeparam=twclid", "$removeparam=ttclid",
		"$removeparam=li_fat_id", "$removeparam=mkt_tok", "$removeparam=oly_anon_id",
		"$removeparam=oly_enc_id", "$removeparam=vero_id", "$removeparam=wickedid",
	};
	for (const char *line : k_tracking) {
		network_rule r;
		if (parse_network_rule(QString::fromLatin1(line), &r, nullptr) == parsed::option)
			option_rules << r;
	}
	if (m_filter)
		m_filter->set_network_rules(option_rules);
	return taken;
}

// Every live view re-reads the policy, and its scriptlets are re-filtered
// against it. Both halves belong together: they are the two per-view things a
// site rule decides, and splitting them is how one of them got forgotten.
void main_window::reapply_policy_to_views() {
	for (auto it = m_views_by_id.cbegin(); it != m_views_by_id.cend(); ++it) {
		if (!it.value())
			continue;
		apply_policy(it.value(), it.value()->url().host());
		inject_scriptlets(it.value());
	}
}

void main_window::inject_scriptlets(web_view_backend *view) {
	if (!view)
		return;
	static const QString name = QStringLiteral("hydra-scriptlets");
	QList<int> dropped;
	for (int i = 0; i < m_scriptlets.size(); ++i) {
		const scriptlet_call &c = m_scriptlets[i];
		// **The shield's escape hatch, applied per scope.** `request_filter`
		// skips the whole imported list for a site whose `ads` setting is
		// allow, on the stated grounds that a half-working escape leaves the
		// page failing for a reason the person was told they had turned off.
		// A scriptlet names the site it patches, so the same question has an
		// exact answer here rather than needing the page to ask it.
		if (m_policy && m_policy->is_allowed(policy::feature::ads, c.scope))
			dropped << i;
	}
	const QString src = m_scriptlet_source.get(m_scriptlets, dropped);
	// Removed rather than replaced with a script that does nothing: an
	// injector that leaves an empty patch behind is one more thing running in
	// every page for no reason, and `remove_script` is what the collection
	// needs to forget the previous one.
	if (src.isEmpty()) {
		view->remove_script(name);
		return;
	}
	view->inject_main_world_script(name, src);
}

void main_window::forget_node_state(const QString &id) {
	m_views_by_id.remove(id);
	m_lru.removeAll(id);
	m_zoom.remove(id);
	m_blobs_dirty.remove(id);
	// Whether a tab was loading is state about that tab like the rest of this
	// list, and it goes with it. This is also what replaced a
	// `QObject::destroyed` handler that removed the entry by view pointer --
	// see the member's own note.
	m_loading_views.remove(id);
	if (m_state)
		m_state->remove(id);
}

// The same set, moved rather than dropped.
//
// **Mirror ids are reused within seconds**, which is what makes the two
// entries this used to miss more than untidiness: they are scoped to their
// source -- `firefox-0`, `firefox-1` -- and `replace_mirror` mints those same
// names again on the next refresh, about every two and a half seconds. So a
// zoom left behind under `firefox-0` is not a leak waiting for a collision; it
// is a zoom waiting to be applied to whichever Firefox tab takes that name
// next.
//
// A mirrored tab has no state of its own -- a mirror is never saved -- but it
// can have been opened and suspended while it was on screen, and that blob is
// real. Moved rather than dropped: the tab the user is keeping is the one they
// were just looking at.
void main_window::rekey_node_state(const QString &was, const QString &now) {
	if (web_view_backend *v = m_views_by_id.take(was))
		m_views_by_id.insert(now, v);
	const int at = m_lru.indexOf(was);
	if (at >= 0)
		m_lru[at] = now;
	if (m_zoom.contains(was))
		m_zoom.insert(now, m_zoom.take(was));
	if (m_blobs_dirty.remove(was))
		m_blobs_dirty.insert(now);
	if (m_loading_views.contains(was))
		m_loading_views.insert(now, m_loading_views.take(was));
	if (m_state && m_state->has_state(was)) {
		// **Removed only if the copy landed.** This wrote the blob under the
		// new id and dropped the old one whichever way the write went, so a
		// full disk turned a rename into a deletion: the tab's back and
		// forward history gone from both ids, silently, on a path nobody
		// associates with saving anything. Keeping the old one costs an entry
		// nothing reads until the id is reused, and losing it costs the
		// history.
		if (m_state->save(now, m_state->load(was)))
			m_state->remove(was);
	}
}

// The view half of forgetting an id, so that the two callers cannot drift:
// one has a node and one has only an id. Does nothing for an id with no live
// view, which is the ordinary case.
void main_window::forget_view(const QString &id) {
	web_view_backend *view = m_views_by_id.value(id, nullptr);
	if (!view)
		return;
	if (view == current_view())
		m_stack->setCurrentIndex(0);   // back to the placeholder
	QWidget *w = view->widget();
	m_stack->removeWidget(w);
	w->deleteLater();
}

void main_window::forget_subtree(node *n) {
	if (!n)
		return;
	for (node *c : n->children)
		forget_subtree(c);

	forget_view(n->id);
	forget_node_state(n->id);
	update_status();
	page_changed();
}

// The key's resting state: on the toolbar, greyed, saying why.
//
// One function so that creation and every navigation cannot drift apart. They
// did not have to agree while the button was hidden -- absent is absent -- and
// the moment it became permanent, two places had to describe the same state in
// the same words.
void main_window::reset_key_action() {
	if (!m_key_action)
		return;
	m_key_action->setText("Key");
	// The platform's answer outranks the page's: where KeePassXC cannot be
	// reached at all, saying "no login form on this page" would send somebody
	// looking at the wrong thing.
	if (!keepass_bridge::supported()) {
		m_key_action->setEnabled(false);
		m_key_action->setToolTip(keepass_bridge::unavailable_reason());
		return;
	}
	m_key_action->setEnabled(false);
	m_key_action->setToolTip("No login form on this page. This fills saved "
	                          "logins from KeePassXC when there is one.");
}

void main_window::save_tree_soon() {
	if (!m_tree_path.isEmpty() && m_save_timer)
		m_save_timer->start();
	// **Outside the guard, deliberately.** The guard is the whole problem
	// this reports: with no tree path every writer here does nothing, and
	// until now it did it in silence.
	refresh_save_hint();
}

// **What the status bar says about the disk.**
//
// Three states, and the middle one is why this exists. Nothing pending: no
// button. Something pending: a moment of "Saving..." while the debounce runs
// out, which is honest rather than alarming. **Nothing possible**: it stays,
// says so, and pressing it is the only way to find out where the file would
// have gone -- a session once kept tabs for hours with every save a no-op and
// one line on stderr as the only sign.
void main_window::track_node_url(web_view_backend *view, const QUrl &u) {
	if (!view || !m_model)
		return;
	// **`about:blank` is not an address anybody typed**, and it is the first
	// thing a warm view reports -- `open_node` loads it before the real one.
	// Recording it would put the transient blank into the node in place of the
	// page that is about to load; skipping it leaves the node at its previous
	// address, which is what the properties dialog and the tree should show.
	// And not Android's name for the same page, `chrome://blank`, which this
	// let through to be saved as the tab's address (`shown_address`).
	if (!u.isValid() || u.scheme() == QLatin1String("about"))
		return;
	const QString text = u.toString();
	if (shown_address(text).isEmpty())
		return;

	const QString id = m_views_by_id.key(view);
	if (id.isEmpty())
		return;
	node *const n = m_model->node_by_id(id);
	// **A non-locked node's url follows the page; a locked node's does not.**
	// `node::url` carries two meanings -- a tab's address and, when the tab is
	// locked, the pin the lock keeps it on. For a locked node the url is the
	// pin, set when the lock was applied, and must not move with the page;
	// that is the whole of what "locked" protects, and a locked tab's own view
	// stays on the pin anyway (browsing it opens a sub-tab). For a non-locked
	// node the url is just its address, and the properties dialog, the tree
	// and session-restore all read it -- so freezing it at the first
	// navigation left every one of them showing where a tab began rather than
	// where it is, which is the mismatch reported from use. Folders have no
	// page.
	if (!n || n->is_folder() || n->locked)
		return;
	if (n->url == text)
		return;   // the page has not moved; no write, no save
	n->url = text;
	m_model->refresh_node(n);
	save_tree_soon();
}

void main_window::refresh_save_hint() {
	if (!m_save_hint)
		return;
	const bool cannot = m_tree_path.isEmpty();
	const bool pending = (m_save_timer && m_save_timer->isActive()) ||
	                      (m_view_timer && m_view_timer->isActive()) ||
	                      (m_blob_timer && m_blob_timer->isActive());
	m_save_hint->setVisible(cannot || pending);
	m_save_hint->setText(cannot ? "Not saving" : "Saving…");
	m_save_hint->setAccessibleName(cannot ? "Not saving" : "Saving");
	m_save_hint->setToolTip(
	  cannot ? "No tree file is open, so nothing is being written to disk. "
	            "Press to try saving now."
	         : "Writing the tab tree shortly. Press to write it now.");
}

// The same shape as `save_tree_soon`, for the file beside the tree. Every
// caller is a place the *view* changed and the tree did not -- a folder
// opened, the current row moved, the sort changed, the window resized -- none
// of which the structural signal can see, because none of them touches the
// model.
void main_window::save_view_soon() {
	if (!m_view_path.isEmpty() && m_view_timer)
		m_view_timer->start();
	refresh_save_hint();
}

void main_window::save_blobs_soon(const QString &id) {
	if (id.isEmpty() || !m_state || !m_blob_timer)
		return;
	m_blobs_dirty.insert(id);
	m_blob_timer->start();
}

// Write the history of every tab that has navigated since this last ran.
//
// **Only those, which is the difference between this and `save_everything`.**
// That one serialises every live view because it is about to destroy them all;
// this runs while the browser is in use, and rewriting twenty unchanged blobs
// because one tab followed a link is work with nothing to show for it. The
// dirty set is what makes the cost proportional to what actually happened.
//
// And it does not suspend anything. `suspend_node` writes a blob too, but as
// the first step of tearing the view down; this is the same write with none of
// the rest of it, which is what a checkpoint has to be.
void main_window::flush_blobs() {
	if (!m_state)
		return;
	const QSet<QString> ids = m_blobs_dirty;
	m_blobs_dirty.clear();
	int lost = 0;
	for (const QString &id : ids) {
		// A tab suspended between the navigation and this firing has already
		// had its blob written by `suspend_node`, and has no live view to ask.
		// Not an error, and the commonest way an id here goes stale.
		web_view_backend *view = m_views_by_id.value(id, nullptr);
		if (!view)
			continue;
		// **A write that did not land leaves the tab dirty.** The set was
		// cleared before the loop, so a failure here used to mean the
		// checkpoint was simply skipped until that tab navigated again --
		// which on a tab somebody is reading is never. Put it back and the
		// next tick retries; the view is still live, so there is still
		// something to ask.
		if (!m_state->save(id, view->save_state())) {
			m_blobs_dirty.insert(id);
			++lost;
		}
	}
	// Same latch and the same reason as the tree and the imported histories:
	// this is debounced off navigation, so a disk that has filled would
	// otherwise repaint the warning every few seconds, and a message that is
	// always there is one nobody reads.
	if (lost > 0 && !m_blob_save_failed)
		saved_or_said(false, QString("%1 tab%2 worth of history")
		                          .arg(lost).arg(lost == 1 ? "" : "s"));
	m_blob_save_failed = lost > 0;
}

// The row itself, where `selected_parent` answers "where would a new child go".
// Both exist because the menu needs the first and creation needs the second, and
// one standing in for the other is how "New Folder" started making siblings of
// the thing that was clicked.
// **Greyed with nothing selected**, as the toolbar's buttons are: on a first
// start nothing is, and Copy Address, Duplicate, Rename and Delete sat enabled
// and did nothing when chosen (2026-12-11, the walk as a new user).
void main_window::update_selection_actions() {
	const bool any = m_tree && selected_node() != nullptr;
	for (const QPointer<QAction> &a : m_selection_actions)
		if (a)
			a->setEnabled(any);
}

node *main_window::selected_node() const {
	const QModelIndexList sel = m_tree->selectionModel()
	  ? m_tree->selectionModel()->selectedIndexes() : QModelIndexList();
	for (const QModelIndex &i : sel) {
		if (i.column() != 0)
			continue;
		if (node *n = m_model->node_for_index(m_proxy->mapToSource(i)))
			return n;
	}
	return nullptr;
}

node *main_window::selected_parent() const {
	const QModelIndexList sel = m_tree->selectionModel()
	  ? m_tree->selectionModel()->selectedIndexes() : QModelIndexList();
	for (const QModelIndex &i : sel) {
		if (i.column() != 0)
			continue;
		if (node *n = m_model->node_for_index(m_proxy->mapToSource(i)))
			return n->is_folder() ? n : n->parent;
	}
	return nullptr;
}

node *main_window::open_argument(const QUrl &url) {
	if (!url.isValid() || url.isEmpty())
		return nullptr;
	if (renders_as_page(url))
		return open_url(url);
	// `open_external_url` already answers for the rest: it refuses a page,
	// says so when nothing can take the scheme, and otherwise starts the
	// download -- which is the path an in-page magnet link takes.
	open_external_url(url);
	return nullptr;
}

void main_window::show_node(node *n) {
	if (n)
		open_node(n);
}

node *main_window::open_url(const QUrl &url) {
	if (!url.isValid() || url.isEmpty())
		return nullptr;
	// Under the root rather than the selection: nothing is selected when this
	// arrives from another application, and a link from outside is not a child
	// of whatever happened to be highlighted.
	node *t = m_model->add_tab(nullptr, QString(), url.toString());
	if (!t)
		return nullptr;
	// **No `expandAll` here, and there never needed to be one.** `open_node`
	// ends in `show_node`, which expands the new row's ancestors and nothing
	// else -- so the sweep was collateral damage with no purpose, and what it
	// destroyed was every fold the person had made.
	open_node(t);
	update_address(url.toString(), /*force=*/true);
	return t;
}

void main_window::new_tab() {
	node *t = m_model->add_tab(selected_parent(), QString(), QString());
	if (!t)
		return;
	// As in `open_url`: `open_node` reveals the row through `show_node`, so
	// expanding the whole tree only unfolded what somebody had folded.
	open_node(t);
	// The address bar, because an empty tab is a question about where to go.
	if (m_address) {
		m_address->setFocus();
		m_address->selectAll();
	}
}

void main_window::new_folder() {
	if (node *f = m_model->add_folder(selected_parent(), QString())) {
		// **`show_node` rather than `expandAll` and then a hand-rolled
		// reveal.** It expands the new folder's ancestors, makes it current
		// and scrolls to it -- the three things this did in four lines, minus
		// the part that unfolded the rest of the tree.
		//
		// A folder gets no `open_node`, having no page, which is why this one
		// has to reveal itself where the two above do not.
		m_tree->show_node(f);
		// Named on the spot: a folder called "New folder" is one somebody has
		// to come back and rename, and they will not.
		bool ok = false;
		const QString name = QInputDialog::getText(
		    this, "New folder", "Name:", QLineEdit::Normal, f->title, &ok);
		if (ok && !name.trimmed().isEmpty())
			m_model->update_node(f, name.trimmed(), f->url, f->tags);
	}
}

#ifndef HYDRA_WITHOUT_MIRROR
void main_window::import_firefox_tabs() {
	const QString profile = session_import::firefox_profile();
	const QString path    = session_import::firefox_session_path(profile);
	if (path.isEmpty()) {
		m_status->showMessage(
		    profile.isEmpty()
		        ? "No Firefox profile found."
		        : "That Firefox profile has no session file to read.", 8000);
		return;
	}

	QString error;
	const QList<session_import::imported_tab> tabs =
	  session_import::firefox_tabs(path, &error);
	if (tabs.isEmpty()) {
		m_status->showMessage(error.isEmpty() ? "No open tabs found." : error, 8000);
		return;
	}

	show_mirror_tabs("firefox", "Firefox", tabs, /*from_poll=*/false);
	m_status->showMessage(
	    QString("Read %1 tabs from Firefox, as of %2. Drag one into your tree to "
	             "keep it.")
	        .arg(tabs.size())
	        .arg(QFileInfo(path).lastModified().toString("HH:mm")), 12000);
}

// The mirror folder, from either route. Shared so a poll and a menu click
// cannot drift into building the tree two different ways.
void main_window::import_chromium_tabs() {
	const QString profile = session_import::chromium_profile();
	const QString path    = session_import::chromium_session_path(profile);
	if (path.isEmpty()) {
		m_status->showMessage(profile.isEmpty()
		                          ? "No Chromium profile found."
		                          : "That Chromium profile has no session file.",
		                      8000);
		return;
	}
	QString error;
	const QList<session_import::imported_tab> tabs =
	  session_import::chromium_tabs(path, &error);
	if (tabs.isEmpty()) {
		m_status->showMessage(error.isEmpty() ? "No open tabs found." : error, 8000);
		return;
	}
	show_mirror_tabs("chromium", "Chromium", tabs, /*from_poll=*/false);
	m_status->showMessage(
	    QString("Replayed %1 tabs from Chromium, as of %2. Drag one into your "
	             "tree to keep it.")
	        .arg(tabs.size())
	        .arg(QFileInfo(path).lastModified().toString("HH:mm")), 12000);
}

void main_window::show_mirror_tabs(const QString &source, const QString &label,
                                    const QList<session_import::imported_tab> &tabs,
                                    bool from_poll) {
	QList<node *> nodes;
	for (const session_import::imported_tab &t : tabs) {
		node *n = new node;
		// Ids scoped to the mirror. A mirrored tab is never written to the tree
		// file and never gets a state blob, but it *is* in `m_id_index` while
		// it is on screen -- so an id that collided with a real tab's would make
		// `node_by_id` answer with somebody else's session, and that lookup is
		// what the lifecycle and the AI payload both use.
		n->id        = QString("%1-%2").arg(source).arg(nodes.size());
		n->type      = node_type::unopened_tab;
		n->title     = t.title;
		n->url       = t.url;
		n->created   = QDateTime::currentDateTime();
		n->last_seen = n->created;
		// The reason the mirror is worth more than a list of addresses: the
		// other browser's session file records where each tab had *been*, and
		// this is the only moment that record is available. It is dropped when
		// the mirror is replaced, and kept for good the moment somebody drags
		// the row into their own tree.
		n->history   = t.history;
		nodes << n;
	}
	node *mirror = m_model->replace_mirror(
	  source, QString("%1 (%2 tabs)").arg(label).arg(nodes.size()), nodes);
	// **This already had half the answer and it is worth saying which half.**
	// The comment here read: expanding the whole tree "is right for a menu
	// click and wrong for a background refresh: it would fold the user's
	// folders open again every time Firefox opened a tab." The second half was
	// right and the first was not -- a menu click asking to see an imported
	// session is not asking to unfold everything else either. It was the same
	// objection, applied to one of the two callers.
	//
	// So the menu click reveals the mirror folder and its contents, which is
	// what somebody clicked for, and the poll still touches nothing.
	if (!from_poll && mirror) {
		// **`reveal_ids` and not `show_node`, and a test is what told the
		// difference apart.** `show_node` opens a row's ANCESTORS and makes it
		// current, which is right for revealing a tab -- the tab itself has
		// nothing to open. A mirror folder is the opposite case: it sits at the
		// root, so it has no ancestors, and what somebody clicked for is the
		// tabs INSIDE it. `show_node` alone left it closed and showed nothing.
		m_tree->reveal_ids({ mirror->id });
		m_tree->show_node(mirror);
	}
	else
		m_status->showMessage(
		    QString("%1 now has %2 tabs open.").arg(label).arg(nodes.size()), 4000);
}
#endif  // HYDRA_WITHOUT_MIRROR


void main_window::on_sort_mode_changed(int combo_index) {
	using SM = tree_sort_proxy::sort_mode;
	static const SM modes[] = { SM::tree_order, SM::title_asc,
		                          SM::newest_created, SM::recently_seen };
	if (combo_index >= 0 && combo_index < 4)
		m_proxy->set_sort_mode(modes[combo_index]);
	// The fifth is the flat list, shown in the tree's place. The tree keeps
	// whatever sort it had, so going back finds it as it was left.
	const bool flat = combo_index == 4;
	if (m_keep_order)
		m_keep_order->setVisible(combo_index >= 1 && combo_index <= 3);
	if (m_flat && m_tree) {
		m_tree->setVisible(!flat);
		m_flat->setVisible(flat);
		if (flat)
			m_flat->scrollToTop();
	}
	// **Nothing is expanded here, and nothing needs to be.** `set_sort_mode`
	// only changes the sort role and re-sorts: it filters nothing, resets
	// nothing, and `QTreeView` carries expansion across a sort on its own
	// persistent indexes. So this swept the folds away in exchange for
	// nothing at all -- checked in `tree_sort_proxy` rather than assumed,
	// because "the view probably needs it" is how the line got here.
}

// The proxy's order, parent by parent, handed to the model to keep. Read
// from the proxy rather than sorted again here, so what is kept is exactly
// what was on screen, with no second comparator to drift from `lessThan`.
static void collect_orders(const tree_sort_proxy *proxy, const tab_tree_model *model,
                           const QModelIndex &at, node *parent,
                           QHash<node *, QList<node *>> &out) {
	QList<node *> kids;
	const int rows = proxy->rowCount(at);
	for (int r = 0; r < rows; ++r) {
		const QModelIndex child = proxy->index(r, 0, at);
		node *n = model->node_for_index(proxy->mapToSource(child));
		if (!n)
			continue;
		kids << n;
		if (!n->children.isEmpty())
			collect_orders(proxy, model, child, n, out);
	}
	out.insert(parent, kids);
}

void main_window::keep_sorted_order() {
	if (!m_model || !m_proxy || m_proxy->in_tree_order())
		return;
	// A search hides rows, and a hidden row has no place in the order on
	// screen; keeping it would mean guessing where it goes.
	if ((m_search && !m_search->text().trimmed().isEmpty()) ||
	    m_proxy->shown_kind() != tree_sort_proxy::shown::all) {
		m_status->showMessage("Show every tab, with no search, first: the rows "
		                      "a filter hides have no place in this order.", 6000);
		return;
	}
	QHash<node *, QList<node *>> orders;
	collect_orders(m_proxy, m_model, QModelIndex(), m_model->root(), orders);
	tree_snapshot before = m_model->take_snapshot();
	const int changed = m_model->adopt_order(orders);
	if (changed == 0) {
		m_status->showMessage("The tree is already in this order.", 4000);
		return;
	}
	m_undo = before;
	if (m_undo_action)
		m_undo_action->setEnabled(true);
	mark_dirty();
	// The tree's order now is the one on screen, so tree order shows the
	// same rows and lets them be dragged again.
	if (m_sort_box)
		m_sort_box->setCurrentIndex(0);
	m_status->showMessage("Kept this order. Edit > Undo Reorganize puts the "
	                      "old one back.", 6000);
}

void main_window::update_flat_empty_text() {
	if (!m_flat_empty || !m_proxy || !m_model)
		return;
	const bool has_tabs = m_model->root() && !m_model->root()->children.isEmpty();
	m_flat_empty->set_text(tab_tree_view::empty_text(
	  has_tabs, m_proxy->shown_kind() != tree_sort_proxy::shown::all,
	  !m_proxy->search_text().isEmpty()));
}

void main_window::on_search_changed(const QString &text) {
	// **Held BEFORE the proxy is told**, because the hold reads which rows are
	// expanded and a filter that has already hidden them answers for a
	// different tree.
	// The Show choice narrows the tree too, and shares this hold: the folds
	// come back only once neither is filtering.
	const bool filtered = !text.trimmed().isEmpty() ||
	                      m_proxy->shown_kind() != tree_sort_proxy::shown::all;
	if (filtered)
		m_tree->hold_folds_for_search();
	m_proxy->set_search_text(text);
	if (m_flat_proxy)
		m_flat_proxy->set_search_text(text);
	update_flat_empty_text();
	// Expanding to show matches is right; never putting it back was not. The
	// hold above is taken once per search, so every later keystroke keeps the
	// state the first one saved rather than recording the expanded tree the
	// previous keystroke produced.
	if (filtered)
		m_tree->expandAll();
	else
		m_tree->release_folds_after_search();
	// The page area's hint names the tree, so it has to be told when the tree
	// stops showing one.
	refresh_placeholder_text();
}

// The clipboard's text as the first rows of the suggestion list: "Paste and
// go" and "Paste". Android only, where the list exists and the system's own
// paste bubble cannot be tapped. Nothing when the clipboard holds no text or
// more than one line of it, which is not something to put in an address bar.
void main_window::offer_clipboard() {
	if (!m_suggest_list)
		return;
	const QString text = QGuiApplication::clipboard()->text().trimmed();
	if (text.isEmpty() || text.size() > 4096 || text.contains(QLatin1Char('\n'))) {
		show_suggest_list(false);
		return;
	}
	m_suggest_list->clear();
	// Cleaned before it is shown: what the row says is what will be used.
	const QString link = cleaned_link(text);
	const QString shown = link.size() > 80 ? link.left(77) + QStringLiteral("...") : link;
	auto *go = new QListWidgetItem(QStringLiteral("Paste and go: ") + shown);
	go->setData(Qt::UserRole, link);
	go->setData(Qt::UserRole + 1, QStringLiteral("paste-go"));
	m_suggest_list->addItem(go);
	auto *in = new QListWidgetItem(QStringLiteral("Paste"));
	in->setData(Qt::UserRole, link);
	in->setData(Qt::UserRole + 1, QStringLiteral("paste"));
	m_suggest_list->addItem(in);
	show_suggest_list(true);
}

// A link with the lists' tracking parameters taken off and a tracking
// redirect skipped, as `request_filter::clean_navigation` does to a
// navigation -- applied to what is pasted, so it is seen cleaned. Anything that
// is not an http or https link is left as it is.
QString main_window::cleaned_link(const QString &text) const {
	const QString t = text.trimmed();
	const QUrl u(t, QUrl::StrictMode);
	if (!m_filter || !u.isValid() ||
	    (u.scheme() != QLatin1String("http") && u.scheme() != QLatin1String("https")))
		return t;
	const QUrl c = m_filter->clean_navigation(u);
	return c.isValid() ? c.toString(QUrl::FullyEncoded) : t;
}

void main_window::place_address_editor() {
	if (!m_editor_panel || !m_address_editor)
		return;
	const int top = m_address->mapTo(this, QPoint(0, 0)).y() - 4;
	const qreal lines = m_address_editor->document()->documentLayout()->documentSize().height();
	const int shown = qBound(2, int(lines + 0.5), 5);
	const int h = shown * m_address_editor->fontMetrics().lineSpacing() +
	              2 * int(m_address_editor->document()->documentMargin()) +
	              2 * m_address_editor->frameWidth() + 8;
	m_editor_panel->setGeometry(0, qMax(0, top), width(), qMax(h, 96));
	m_editor_panel->raise();
	if (m_suggest_list && m_suggest_list->isVisible())
		show_suggest_list(true);
}

void main_window::open_address_editor() {
	if (!m_address_editor)
		return;
	const bool edited = m_address->isModified();
	{
		// Filled quietly: the page's own address is not something typed, and
		// as a change it started the suggestion timer, which put suggestions
		// for that address over the paste rows 150 ms later (emulator,
		// 2026-10-30).
		const QSignalBlocker quiet(m_address_editor);
		m_address_editor->set_text(m_address->text());
		// A kept edit is still an edit: a paste goes into it at the cursor.
		m_address_editor->document()->setModified(edited);
	}
	if (m_suggest_timer)
		m_suggest_timer->stop();
	m_typed = m_address->text();
	m_editor_panel->show();
	place_address_editor();
	if (web_view_backend *v = current_view())
		v->set_obscured(true);
	m_address_editor->setFocus(Qt::OtherFocusReason);
	m_address_editor->selectAll();
	if (!edited)
		offer_clipboard();
}

void main_window::close_address_editor() {
	if (!m_editor_panel || !m_editor_panel->isVisible())
		return;
	// **An edit is kept when the editor closes**, as the desktop bar keeps
	// one until the person goes somewhere or changes tab. Dropped, the bar
	// went back to the page's address and the part somebody had just
	// removed reappeared -- reported as the prefix "being reinserted".
	if (m_address_editor && m_address_editor->edited()) {
		m_address->setText(m_address_editor->text());
		m_address->setModified(true);
	}
	if (m_suggest_timer)
		m_suggest_timer->stop();
	m_editor_panel->hide();
	show_suggest_list(false);
	web_view_backend *v = current_view();
	if (v && !(m_drawer_mode && m_drawer_open))
		v->set_obscured(false);
	if (v && v->widget())
		v->widget()->setFocus(Qt::OtherFocusReason);
}

void main_window::submit_address_editor() {
	if (!m_address_editor)
		return;
	QGuiApplication::inputMethod()->commit();
	const QString typed = m_address_editor->text();
	close_address_editor();
	m_address->setText(typed);
	m_address->setModified(true);
	navigate_to_address();
}

void main_window::refresh_suggestions(const QString &typed) {
	if (!m_suggestions || !m_completer || !m_model)
		return;
	QList<address_suggest::page> pages;
	std::function<void(const node *)> walk = [&](const node *n) {
		if (!n)
			return;
		if (!n->is_folder() && !n->url.isEmpty())
			pages << address_suggest::page{ n->title, n->url, n->last_seen };
		for (const node *c : n->children)
			walk(c);
	};
	walk(m_model->root());
	const QList<address_suggest::suggestion> found = address_suggest::suggest(typed, pages);
	m_suggestions->clear();
	for (const address_suggest::suggestion &s : found) {
		const QString where = address_suggest::bare(s.url);
		auto *item = new QStandardItem(s.title.isEmpty() || s.title == where
		                                 ? where
		                                 : s.title + QStringLiteral(" \u2014 ") + where);
		item->setData(s.url, Qt::EditRole);
		item->setToolTip(s.url);
		m_suggestions->appendRow(item);
	}
	if (m_suggest_list && typed.trimmed().isEmpty()) {
		offer_clipboard();
		return;
	}
	if (m_suggest_list) {
		m_suggest_list->clear();
		for (const address_suggest::suggestion &s : found) {
			const QString where = address_suggest::bare(s.url);
			auto *it = new QListWidgetItem(s.title.isEmpty() || s.title == where
			                                 ? where
			                                 : s.title + QStringLiteral(" \u2014 ") + where);
			it->setData(Qt::UserRole, s.url);
			m_suggest_list->addItem(it);
		}
		show_suggest_list(!found.isEmpty());
		return;
	}
	if (found.isEmpty()) {
		m_completer->popup()->hide();
		return;
	}
	m_completer->setCompletionPrefix(typed);
	m_completer->complete();
	// **Nothing is chosen until somebody chooses it.** In this mode
	// `complete()` makes current the first row that starts with what was
	// typed, and Return takes the current row: `http://host/link` typed in
	// full, with `http://host/linkst.html` in the tree, went to the second
	// (measured on Xvfb, 2026-12-12; reported from use as the bar
	// "autocompleting to history"). Down or a click still picks a row.
	//
	// **Queued, because `QLineEdit` completes again after this.** Its own
	// handler for an edit runs `complete()` once more after emitting
	// `textEdited`, so clearing the row here was undone straight away and the
	// first fix measured as no fix at all.
	QMetaObject::invokeMethod(m_completer->popup(), [view = m_completer->popup()] {
		view->setCurrentIndex(QModelIndex());
	}, Qt::QueuedConnection);
}

// Under the toolbar, the window's width, as tall as its rows. The page is
// moved aside while it shows, since on Android the page is drawn over
// everything Qt paints; it comes back unless the drawer still covers it.
void main_window::show_suggest_list(bool on) {
	if (!m_suggest_list)
		return;
	web_view_backend *v = current_view();
	if (!on) {
		if (!m_suggest_list->isVisible())
			return;
		m_suggest_list->hide();
		if (v && !(m_drawer_mode && m_drawer_open) &&
		    !(m_editor_panel && m_editor_panel->isVisible()))
			v->set_obscured(false);
		return;
	}
	const QPoint below = (m_editor_panel && m_editor_panel->isVisible())
	  ? QPoint(0, m_editor_panel->geometry().bottom())
	  : m_address->mapTo(this, QPoint(0, m_address->height()));
	const int rows = qMin(m_suggest_list->count(), 8);
	// Each row as tall as the list was sized for, so a finger has it: sized
	// alone, the rows drew at their text's height stacked at the top, and a
	// tap on the lower half of "Paste" landed in the empty space below it
	// (emulator, 2026-10-30).
	const int row = qMax(m_suggest_list->sizeHintForRow(0), fontMetrics().height() * 2);
	for (int i = 0; i < m_suggest_list->count(); ++i)
		m_suggest_list->item(i)->setSizeHint(QSize(0, row));
	m_suggest_list->setGeometry(0, below.y() + 2, width(),
	                            qMin(rows * row + 2 * m_suggest_list->frameWidth(),
	                                 height() - below.y() - 2));
	m_suggest_list->raise();
	m_suggest_list->show();
	if (v)
		v->set_obscured(true);
}

void main_window::navigate_to_address() {
	// **The word still being composed is part of what was typed.** Gboard
	// holds it outside `text()` until a space or punctuation; pressed then,
	// the Go button searched for nothing -- `duckduckgo.com/?q=` for a field
	// that read "wikipedia" (emulator, 2026-10-30). Committing first hands it
	// to the field.
	QGuiApplication::inputMethod()->commit();
	if (m_suggest_timer)
		m_suggest_timer->stop();
	const QString text = m_address->text().trimmed();
	// The edit is finished, so `update_address` may have the field back: what
	// comes next is this navigation's own url, canonicalised, and it should
	// land. Cleared before anything can fail below, since every path out of
	// here is the end of the typing either way.
	m_address->setModified(false);

	// A magnet link is not a page. Handing it to the engine would produce an
	// error page, so route it to the download manager instead -- which is what
	// "first class" means in practice: the same box, the same result as any
	// other download link (sec 11.4).
	const QUrl direct(text);
	if (m_downloads->source_for(direct) &&
	    direct.scheme().compare("magnet", Qt::CaseInsensitive) == 0) {
		start_download(direct);
		return;
	}

	// **Not everything typed here is an address**, and until this it was
	// treated as one: `QUrl::fromUserInput` turned terms into either an
	// invalid url, which loaded nothing and said nothing, or a guess like
	// `http://weather tomorrow`. `looks_like_address` decides, and it is a
	// separate unit because the interesting half is a privacy question rather
	// than a parsing one -- see its header for why a bare hostname must never
	// end up in a search box.
	const bool searching = !looks_like_address(text);
	bool upgraded = false;
	const QUrl target = searching
	                      ? search_url(text, settings_store::search_engine())
	                      : typed_url(text, &upgraded);
	if (searching && !target.isValid()) {
		m_status->showMessage("The search engine setting has no %1 in it, so "
		                       "there is nowhere to put the search terms.",
		                       8000);
		return;
	}

	// **`nas/share` or `AC/DC`: the network decides, before anything is
	// searched** (`host_to_ask`). A host the resolver knows is a machine
	// here, and goes to the address; one it does not know is searched for,
	// as before. Bounded, so a resolver that never answers costs three
	// seconds and not the navigation -- and then it is searched, since what
	// does not resolve could not have loaded either.
	const QString host = host_to_ask(text);
	if (!host.isEmpty()) {
		m_status->showMessage(QString("Looking for a machine called %1…").arg(host), 3000);
		auto *pending = new QObject(this);
		auto go = [this, pending, text, target](bool found) {
			if (pending->property("done").toBool())
				return;
			pending->setProperty("done", true);
			pending->deleteLater();
			m_status->clearMessage();
			open_typed(text, found ? QUrl::fromUserInput(text) : target);
		};
		QHostInfo::lookupHost(host, pending, [go](const QHostInfo &info) {
			go(info.error() == QHostInfo::NoError && !info.addresses().isEmpty());
		});
		QTimer::singleShot(3000, pending, [go] { go(false); });
		return;
	}
	open_typed(text, target, upgraded);
}

void main_window::open_typed(const QString &text, const QUrl &target, bool upgraded) {
	if (web_view_backend *v = current_view()) {
		// Remembered so a site with no https is tried once over http
		// (`typed_url`, and the fallback in the load-finished handler).
		if (upgraded)
			m_https_tries.insert(v, target);
		else
			m_https_tries.remove(v);
		v->load(target);
		// **The page has the keyboard next, as in every browser.** Left in
		// the bar, the next tap on it only moved the cursor -- no select-all,
		// no paste row -- because a field that already has focus gets no
		// focus-in (emulator, 2026-10-30). On Android this also puts the
		// on-screen keyboard away.
		show_suggest_list(false);
		if (QWidget *w = v->widget())
			w->setFocus(Qt::OtherFocusReason);
		else
			m_address->clearFocus();
		return;
	}

	// **With no tab open this used to do nothing at all.** The address bar is
	// enabled and inviting on an empty window -- the empty state next to it says
	// "Select a tab from the tree" -- so typing an address and pressing return is
	// an obvious thing to try, and it silently discarded what was typed. That is
	// the same defect as a navigation button that looks available and refuses,
	// which this window spent a pass removing; it survived because nothing had
	// looked at the window with no tab in it.
	//
	// Opening a tab is what every other browser does with a typed address, and
	// the tree is where this one keeps tabs, so it goes in at the root -- there
	// is no "current" folder to prefer when nothing is selected.
	if (text.isEmpty() || !target.isValid())
		return;
	if (open_child_tab(m_model->root(), target))
		m_status->showMessage(QString("Opened %1 in a new tab.")
		                          .arg(target.host().isEmpty() ? target.toString()
		                                                        : target.host()), 6000);
}

void main_window::start_download(const QUrl &url,
                                  const QMap<QString, QString> &headers,
                                  const QString &file_name, bool vouched) {
	QString error;
	// A download belongs to the node it came from (sec 11.2), so a torrent lands
	// in the tree beside every other download rather than in a separate world.
	QString node_id;
	if (web_view_backend *v = current_view()) {
		for (auto it = m_views_by_id.cbegin(); it != m_views_by_id.cend(); ++it)
			if (it.value() == v) { node_id = it.key(); break; }
	}

	// Counted either side of the call, because `enqueue` returns an id and
	// not whether it made one: a count that did not grow means it recognised
	// the url as a job already running and handed back the existing id, which
	// is a second call arriving for one click.
	const int before_jobs = int(m_downloads->jobs().size());
	download_hints hints;
	hints.known_media = vouched;
	const int id = m_downloads->enqueue(url, node_id, &error, headers, file_name, hints);
	if (!id) {
		m_status->showMessage(error, 8000);
		return;
	}
	if (int(m_downloads->jobs().size()) == before_jobs &&
	     qEnvironmentVariableIsSet("HYDRA_DOWNLOAD_DEBUG"))
		qWarning("download: duplicate suppressed, job %d already holds %s",
		          id, qPrintable(url.toString()));
	m_address->clear();
	// Show the list rather than announce it in the status bar: a download the
	// user cannot watch is not a first-class download (sec 11.2).
	open_downloads();
}

ai_provider *main_window::own_ai(ai_provider *chosen, QObject *owner) {
	if (!chosen)
		return nullptr;
	ai_provider *copy = nullptr;
	if (chosen == m_local_ai) {
		auto *local = new ollama_provider(owner);
		settings_store::load_into(nullptr, nullptr, nullptr, local, nullptr);
		// Probed itself, since readiness is per instance; chosen was just
		// found answering, so this is the same quick question again.
		local->probe_now();
		copy = local;
	} else if (chosen == m_external_ai) {
		auto *external = new claude_provider(owner);
		settings_store::load_into(nullptr, nullptr, nullptr, nullptr, external);
		copy = external;
	} else {
		return chosen;   // a backend this does not know how to copy
	}
	copy->set_load(settings_store::ai_load());
	return copy;
}

ai_provider *main_window::choose_ai(QString *why) {
	return choose_ai_for(settings_store::ai_mode(), why);
}

ai_provider *main_window::routine_ai(QObject *owner, QString *why) {
	ai_provider *ai = own_ai(choose_ai_for(settings_store::routine_ai_mode(), why), owner);
	// The routine model, where one is named, on the copy alone: the main
	// local model stays what the larger jobs asked for.
	if (auto *local = qobject_cast<ollama_provider *>(ai)) {
		const QString model = settings_store::routine_ollama_model();
		if (!model.isEmpty()) {
			local->set_model(model);
			local->set_model_chosen(true);
		}
	}
	return ai;
}

ai_provider *main_window::choose_ai_for(ai_choice mode, QString *why) {
	if (!m_local_ai) {
		m_local_ai    = new ollama_provider(this);
		m_external_ai = new claude_provider(this);
		settings_store::load_into(nullptr, nullptr, nullptr, m_local_ai,
		                           m_external_ai);
	}

	// Re-probe every time rather than trusting a cached answer. Ollama is
	// started and stopped like any other local service, so a result from
	// earlier in the session says nothing about now -- and the old code probed
	// asynchronously then read the answer immediately, which meant the first
	// use of the day *never* saw a running local model and quietly used the
	// external one instead.
	// The load knob reaches every AI tool, not only the investigation that
	// carries the slider: it is a statement about this machine.
	m_local_ai->set_load(settings_store::ai_load());
	m_external_ai->set_load(settings_store::ai_load());

	QApplication::setOverrideCursor(Qt::WaitCursor);
	const bool local_ok = m_local_ai->probe_now();
	QApplication::restoreOverrideCursor();
	const bool ext_ok   = m_external_ai->available();

	switch (mode) {
		case ai_choice::local_only:
			// Deliberately does *not* fall back. The whole value of this
			// setting is that "nothing leaves this machine" keeps meaning that
			// on the day the local model is not running (sec 1, sec 9.1).
			if (local_ok)
				return m_local_ai;
			if (why)
				*why = "No local model is answering, and the AI backend is set "
				       "to local only. Start Ollama, or change it in Settings.";
			return nullptr;

		case ai_choice::external:
			if (ext_ok)
				return m_external_ai;
			if (why)
				*why = "Claude is selected but has no API key. Set one in "
				       "Settings, or ANTHROPIC_API_KEY.";
			return nullptr;

		case ai_choice::automatic:
			break;
	}

	// Local-first: a reachable local model handles everything and nothing
	// leaves the machine; the external one is the fallback, still gated behind
	// review-before-send by the dialogs.
	if (local_ok)
		return m_local_ai;
	if (ext_ok)
		return m_external_ai;
	if (why)
		*why = "No AI provider: start Ollama locally, or set ANTHROPIC_API_KEY.";
	return nullptr;
}

int main_window::apply_extractor(const QString &host, const QUrl &page) {
	if (host.isEmpty() || !m_extractors.has(host))
		return 0;
	const QList<evidence_request> ev = m_ex_signals->evidence_for(host);
	if (ev.isEmpty())
		return 0;

	// Judged again on every run, not merely when it was accepted. A stored
	// script is re-run against fresh evidence each time, and the same rule
	// applies: it may only return an address this visit actually requested.
	// A site that changes shape therefore stops producing results rather than
	// producing wrong ones.
	const extractor_verdict v =
	    site_extractor::check(m_extractors.source_for(host), page, ev);
	if (!v.usable) {
		m_status->showMessage(
		    QString("The saved extractor for %1 no longer matches this page (%2)")
		        .arg(host, v.message.left(90)), 9000);
		return 0;
	}

	media_item item;
	item.kind = v.result.kind == "hls"    ? media_kind::hls
	          : v.result.kind == "dash"   ? media_kind::dash
	                                      : media_kind::direct;
	item.url       = v.result.url;
	item.site_host = host;
	item.headers   = v.result.headers;   // the whole point of asking for them
	item.label     = QString("Learned · %1").arg(v.result.kind);
	item.origin    = QStringLiteral("from this site's extractor");
	m_media->add_item(host, item);
	return 1;
}

void main_window::learn_this_site() {
	web_view_backend *v = current_view();
	if (!v) {
		m_status->showMessage("Open a page first.", 5000);
		return;
	}
	QString why;
	ai_provider *chosen = choose_ai(&why);
	if (!chosen) {
		m_status->showMessage(why, 8000);
		return;
	}

	const QString host = v->url().host();
	extractor_dialog dlg(m_ex_signals, &m_extractors, chosen, host, v->url(), this);

	// The sec 11.5.1 helper tier, and only where this site has been trusted with
	// it. `extractor_fetch` defaults to block, so on an ordinary site the
	// script gets no `hydra` at all and cannot tell the surface exists.
	//
	// **Owned by the judgement as well as by this call.** They used to live on
	// the stack beside the modal dialog, on the reasoning that the run could
	// not outlive an exec() that had not returned -- but the run is on its own
	// thread, and closing the dialog mid-judgement returned exec() while a
	// script sat inside a fetch, so the three were freed under it. Shared, the
	// last reference goes when the last judgement ends (`use_helpers`).
	struct helper_tier {
		std::unique_ptr<network_fetcher> fetcher;
		helper_allowlist allow;
		std::unique_ptr<helper_host> helpers;
	};
	if (m_policy && m_policy->is_allowed(policy::feature::extractor_fetch, host)) {
		auto tier = std::make_shared<helper_tier>();
		// A helper fetch is the browser asking on the page's behalf, so it
		// says what the browser says.
		tier->fetcher = std::make_unique<network_fetcher>(page_context(v));
		// **The page's own host, which decides whether a local address is
		// followable.** A page on `localhost` or a LAN box legitimately has its
		// content there; a public page reaching loopback through this tier
		// would be probing the machine. See `helper_allowlist::allows`.
		tier->allow.set_page_host(host);
		tier->allow.observe(m_ex_signals->evidence_for(host));
		tier->helpers = std::make_unique<helper_host>(
		  &tier->allow, tier->fetcher->as_function(), helper_budget{});
		// The same ranking the content-type probe uses, handed to the script so
		// its budget is spent where the answer usually is rather than on
		// whatever the page happened to request first.
		QStringList ranked;
		for (const evidence_request &r : extractor_dialog::candidates(
		         m_ex_signals->evidence_for(host), v->url(), helper_budget{}.max_calls))
			ranked << r.url.toString();
		tier->helpers->set_candidates(ranked);
		dlg.use_helpers(tier->helpers.get(), tier);
	} else {
		// **Said explicitly, because the dialog cannot tell this apart from not
		// having been told.** `extractor_fetch` defaults to block, so this is
		// the ordinary path: the script gets no fetch surface, and a person
		// teaching a site needs to know that before they read "no stream
		// found" and blame the page.
		dlg.use_helpers(nullptr);
	}

	if (dlg.exec() != QDialog::Accepted)
		return;

	// The message below says the extractor was saved, so it has to be true:
	// claiming a save that did not happen is worse than the failed save,
	// because it is the sentence that stops anybody looking.
	//
	// An empty path means the file was there at startup and would not parse,
	// so nothing is written over it -- and the message says the extractor is
	// this session's only, which is exactly what it is.
	bool wrote = false;
	if (!m_extractors_path.isEmpty()) {
		QDir().mkpath(QFileInfo(m_extractors_path).absolutePath());
		wrote = m_extractors.save(m_extractors_path);
	}
	const int found = apply_extractor(host, v->url());
	m_status->showMessage(
	    !wrote ? QString("Extractor set for %1 for this session — it could not "
	                      "be saved.").arg(host)
	    : found ? QString("Extractor saved for %1, and it found a stream — see "
	                       "the media list.").arg(host)
	            : QString("Extractor saved for %1.").arg(host), 9000);
	refresh_media_affordance(host);
}

// A finished file renamed to the suffix its first bytes call for -- ".webm"
// for EBML, ".mp4" for an ISO box -- beside the name it had; the name it
// ends with is returned, the old one where nothing needed changing or the
// rename failed.
static QString named_for_content(const QString &path) {
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly))
		return path;
	const QByteArray head = f.read(12);
	f.close();
	QString suffix;
	if (head.startsWith(QByteArray("\x1a\x45\xdf\xa3", 4)))
		suffix = QStringLiteral("webm");
	else if (head.mid(4, 4) == "ftyp")
		suffix = QStringLiteral("mp4");
	const QFileInfo info(path);
	if (suffix.isEmpty() || info.suffix() == suffix)
		return path;
	QString to = info.dir().filePath(info.completeBaseName() + QLatin1Char('.') + suffix);
	for (int n = 2; QFileInfo::exists(to) && n < 1000; ++n)
		to = info.dir().filePath(QStringLiteral("%1-%2.%3").arg(info.completeBaseName()).arg(n).arg(suffix));
	return QFile::rename(path, to) ? to : path;
}

// The one name the capture hook is injected and removed under. Written twice
// before, which is two chances for a removal to miss what an injection made.
static const char k_capture_script[] = "hydra-mse-capture";

void main_window::toggle_capture() {
	web_view_backend *v = current_view();
	if (!v) {
		m_capture_action->setChecked(false);
		m_status->showMessage("Open a page first.", 5000);
		return;
	}

	// --- stop --------------------------------------------------------------
	if (!m_capture_url.isEmpty()) {
		if (m_capture_timer)
			m_capture_timer->stop();
		m_capture_action->setText("&Capture Playing Video");
		const qint64 got = m_local_proxy->captured_bytes(m_capture_url);
		m_local_proxy->close_capture(m_capture_url);
		m_capture_url.clear();
		// **And take the hook out.** Closing the endpoint stopped the writing;
		// the script stayed, wrapping `MediaSource` and posting to a closed
		// address on every page this view loaded afterwards, for the life of
		// the view. Removed from the view that was *armed* rather than the one
		// showing now: capture is the window's and the hook is a view's, so
		// stopping from another tab used to leave it where it was.
		if (m_capture_view)
			m_capture_view->remove_script(k_capture_script);
		m_capture_view = nullptr;
		m_capture_action->setChecked(false);
		// **Named for what it holds** (2026-12-14, #android-features): every
		// capture was called .mp4, and a page that plays WebM -- VP8 or VP9
		// through Media Source -- left WebM bytes under that name. The first
		// bytes say which: EBML's mark for WebM, `ftyp` for MP4.
		if (got > 0)
			m_capture_path = named_for_content(m_capture_path);

		if (m_capture_src && m_capture_job) {
			m_capture_src->ended(m_capture_job, got > 0,
			                      got > 0 ? QString()
			                              : QString("Nothing was captured."),
			                      m_capture_path);
			m_capture_job = 0;
		}
		if (got <= 0) {
			QFile::remove(m_capture_path);
			m_status->showMessage("Nothing was captured — the page may not use "
			                       "Media Source, or never started playing.", 9000);
			return;
		}
		// Offer it the same way anything else found on this page is offered, so
		// Watch and the download list need to know nothing about capture.
		media_item item;
		item.kind      = media_kind::direct;
		item.url       = QUrl::fromLocalFile(m_capture_path);
		item.site_host = v->url().host();
		item.label     = QString("Captured · %1")
		                     .arg(QLocale().formattedDataSize(got));
		item.origin    = QStringLiteral("recorded by Capture");
		item.variant   = QLocale().formattedDataSize(got);
		m_media->add_item(item.site_host, item);
		m_status->showMessage(QString("Captured %1 to %2")
		                          .arg(QLocale().formattedDataSize(got),
		                               m_capture_path), 12000);
		return;
	}

	// --- start -------------------------------------------------------------
	// A recording is saving too, where saving is not allowed.
	{
		QString refused;
		if (!media_saving_allowed(v->url().host(), QUrl(), &refused)) {
			m_capture_action->setChecked(false);
			m_status->showMessage(refused, 10000);
			return;
		}
	}
	if (!m_local_proxy || !m_local_proxy->listening()) {
		m_capture_action->setChecked(false);
		m_status->showMessage("Cannot capture: the local proxy is not listening.",
		                       8000);
		return;
	}
	const QString host = v->url().host();
	m_capture_path = QDir(m_downloads->directory())
	                     .filePath(QString("%1-%2.mp4")
	                                   .arg(host.isEmpty() ? "capture" : host,
	                                        QDateTime::currentDateTime()
	                                            .toString("yyyyMMdd-hhmmss")));
	m_capture_url = m_local_proxy->open_capture(m_capture_path);
	if (m_capture_url.isEmpty()) {
		m_capture_action->setChecked(false);
		m_status->showMessage("Cannot capture: could not open " + m_capture_path,
		                       8000);
		return;
	}

	// The hook has to be in place before the player builds its MediaSource, so
	// arming means injecting and reloading. Catching a stream mid-playback
	// would miss the init segment and produce a file nothing can decode.
	v->inject_main_world_script(k_capture_script,
	                             mse_tap::capture_source(m_capture_url));
	m_capture_view = v;
	m_capture_action->setChecked(true);
	m_status->showMessage("Capturing — reloading so the recorder is in place "
	                       "before playback starts. Press play, then turn this "
	                       "off when done.", 12000);

	// Without this the whole recording is silent: arm it, walk away, and
	// nothing says whether anything is being written until it is stopped. The
	// commonest way to get an empty file is forgetting to press play, and that
	// deserves to be said out loud rather than discovered at the end.
	// From here it is an ordinary job: the downloads window shows it with the
	// same progress and the same Cancel as anything else (sec 11.6).
	QString node_id;
	for (auto it = m_views_by_id.cbegin(); it != m_views_by_id.cend(); ++it)
		if (it.value() == v) { node_id = it.key(); break; }
	m_capture_job = m_downloads->adopt(m_capture_src, v->url(), node_id);
	m_capture_src->began(m_capture_job, m_capture_path);

	m_capture_last   = 0;
	m_capture_warned = false;
	m_capture_clock.start();
	if (!m_capture_timer) {
		m_capture_timer = new QTimer(this);
		m_capture_timer->setInterval(500);
		connect(m_capture_timer, &QTimer::timeout, this, &main_window::poll_capture);
	}
	m_capture_timer->start();

	v->reload();
}

void main_window::poll_capture() {
	if (m_capture_url.isEmpty() || !m_local_proxy)
		return;
	const qint64 got  = m_local_proxy->captured_bytes(m_capture_url);
	const qint64 ms   = qMax<qint64>(1, m_capture_clock.elapsed());
	const QString size = QLocale().formattedDataSize(got);

	// On the action itself, so the count is visible wherever the menu is, not
	// only while a transient status message happens to be showing.
	m_capture_action->setText(QString("&Capture Playing Video — %1").arg(size));

	if (got > m_capture_last) {
		m_capture_last   = got;
		m_capture_warned = false;
		const QString rate = QLocale().formattedDataSize(got * 1000 / ms) + "/s";
		if (m_capture_src)
			m_capture_src->progressed_to(m_capture_job, got, rate);
		m_status->showMessage(QString("Capturing %1 (%2)").arg(size, rate));
		return;
	}

	// Nothing arriving. Say why, once, rather than letting it look like work.
	if (!m_capture_warned && m_capture_clock.elapsed() > 12000) {
		m_capture_warned = true;
		m_status->showMessage(
		  got == 0
		      ? QString("Capturing, but nothing has arrived — press play. If "
		                 "the page is already playing, it may not use Media "
		                 "Source, and nothing here can record it.")
		      : QString("Capture paused at %1 — the page has stopped feeding "
		                 "its player.").arg(size),
		  15000);
	}
}

void main_window::look_up_media(bool forced) {
	web_view_backend *v = current_view();
	if (!v)
		return;
	const QUrl page = v->url();
	const QString host = page.host();
	// Where the answer goes: the open dialog when there is one, which is
	// where somebody is looking, and the status line otherwise.
	auto say = [this](const QString &text) {
		if (m_media_ui)
			m_media_ui->set_lookup_note(text);
		else
			m_status->showMessage(text, 10000);
	};
	// yt-dlp exists to save what it finds; not asked where saving is not
	// allowed. Said only when asked for: an automatic lookup that did not
	// happen is not news.
	{
		QString refused;
		if (!media_saving_allowed(host, QUrl(), &refused)) {
			if (forced)
				say(refused);
			return;
		}
	}
	if (!m_ytdlp)
		m_ytdlp = new ytdlp_resolver(this);
#ifndef Q_OS_ANDROID
	// **Kept current, by the holder's choice of 2026-10-22**: at most once a
	// day, and only now, as a lookup is about to run, so there is no traffic
	// of its own. The copy it fetches is used from the next lookup on; this
	// one goes ahead with what is here rather than waiting on a download.
	if (settings_store::ytdlp_auto_update()) {
		if (!m_ytdlp_updater) {
			m_ytdlp_updater = new ytdlp_updater(this);
			connect(m_ytdlp_updater, &ytdlp_updater::finished, this,
			        [this](bool, bool updated, const QString &text) {
				qInfo("yt-dlp: %s", qPrintable(text));
				if (updated)
					m_ytdlp_refresh_due = true;
			});
		}
		m_ytdlp_updater->check(false);
	}
	if (m_ytdlp_refresh_due && !m_ytdlp->busy()) {
		m_ytdlp->refresh();
		m_ytdlp_refresh_due = false;
	}
#endif
	if (!m_ytdlp->available()) {
		if (forced)
			say(m_ytdlp->description());
		return;
	}

	const QDateTime now = QDateTime::currentDateTimeUtc();
	if (forced)
		m_lookups.forget(page);
	if (const media_lookup *e = m_lookups.find(page, now)) {
		// Still good, or still running: nothing to start.
		say(e->st == media_lookup::state::running
		      ? QStringLiteral("Looking this page up with yt-dlp…")
		      : e->note);
		return;
	}
	if (m_ytdlp->busy()) {
		// A lookup for a page somebody has since left is not worth waiting
		// for: one resolver, so it gives way, and its page is forgotten so
		// the next visit asks again rather than finding it "running".
		m_ytdlp->cancel();
		if (m_lookup_page.isValid())
			m_lookups.forget(m_lookup_page);
	}

	m_lookups.start(page);
	m_lookup_page = page;
	say(QString("Looking %1 up with yt-dlp…").arg(host));

	// One-shot: these are reconnected per request so a later answer cannot
	// arrive against a page the user has since left.
	m_ytdlp->disconnect(this);
	connect(m_ytdlp, &ytdlp_resolver::resolved, this,
	         [this, host, page](const resolved_media &m) {
		// **What it is, read before anything is listed**: the evidence from
		// yt-dlp's whole answer, a model's reading of it checked against
		// that evidence, the rules where there is no model or a part fails.
		QString no_ai;
		// A provider of its own, beside any investigation running, and the
		// routine one: this runs every time Find Media looks a page up.
		ai_provider *ai = routine_ai(this, &no_ai);
		auto *step = new media_interpretation(ai, media_evidence::from_json(m.json),
		                                      this);
		if (ai && ai != m_local_ai && ai != m_external_ai)
			connect(step, &QObject::destroyed, ai, &QObject::deleteLater);
		if (m_media_ui)
			m_media_ui->set_lookup_note(ai ? QString("Reading what it is with %1…")
			                                   .arg(ai->name())
			                               : QStringLiteral("Reading what it is…"));
		connect(step, &media_interpretation::finished, this,
		         [this, host, page, m, step, ai](const media_reading &r) {
			step->deleteLater();
			// **The person's own rule for this channel**, over the model's
			// and the rules' reading, where a correction taught one.
			media_reading read = r;
			QString ruled;
			const QString channel = m.channel.isEmpty() ? m.uploader : m.channel;
			if (const channel_rule *rule =
			        m_channel_rules ? m_channel_rules->find(channel) : nullptr) {
				QString kind = media_reading::name_of(read.what), why;
				const bool whole = channel_rules::apply(*rule, m.title, m.uploader,
				                                        &read.artist, &read.title,
				                                        &kind, &why);
				media_reading::kind_from(kind, &read.what);
				ruled = QString("your rule for %1 (%2)").arg(channel, rule->describe());
				if (!whole)
					ruled += ", but " + why;
			}
			list_resolved_media(host, page, m, read, ai, ruled);
		});
		step->start();
	}, Qt::SingleShotConnection);
	connect(m_ytdlp, &ytdlp_resolver::failed, this, [this, page](const QString &e) {
		// yt-dlp's own words: "Unsupported URL" is the answer that matters,
		// and it is exactly the case sec 11.6's tap exists for.
		//
		// **Said with which copy ran.** On 2026-10-10 a ten-second status
		// message was all the holder saw of a feature that never ran: the
		// yt-dlp on PATH was 17 months old and YouTube refused it. Which copy
		// and how old is the first thing to know, so it is said, and an old
		// one is named as the likely cause. In the dialog now rather than a
		// box of its own, since the lookup starts by itself and a box
		// interrupting every page yt-dlp does not know would be noise.
		const QString text = ytdlp_resolver::failure_note(
		  e, m_ytdlp->description(), ytdlp_resolver::age_days(m_ytdlp->version()));
		m_lookups.fail(page, text, QDateTime::currentDateTimeUtc());
		save_lookups();
		if (m_lookup_page == page)
			m_lookup_page = QUrl();
		if (m_media_ui && media_lookups::key(page) == media_lookups::key(current_page()))
			m_media_ui->set_lookup_note(text);
	}, Qt::SingleShotConnection);

	m_ytdlp->resolve(page);
}

void main_window::show_cached_lookup(web_view_backend *v) {
	// **As soon as the page is in front, not when Find Media opens.** The
	// holder found the cache "gone" after a restart, 2026-10-22, while the
	// saved answer was there and good for another hour: the badge counted
	// only what the page had been seen requesting, because the cached rows
	// went into the list only when the dialog opened. So the page's answer
	// goes in -- or another page's comes out -- whenever the page in front
	// changes, and the badge and Save follow it. Once per page, since this
	// runs on every navigation update.
	const QUrl page = v ? v->url() : QUrl();
	const QString key = media_lookups::key(page);
	if (!v || page.host().isEmpty() || key == m_shown_lookup) {
		m_shown_lookup = key;
		return;
	}
	m_shown_lookup = key;
	const media_lookup *e = m_lookups.find(page, QDateTime::currentDateTimeUtc());
	m_media->replace_vouched(page.host(), e && e->st == media_lookup::state::done
	                                        ? e->rows : QList<media_item>());
}

void main_window::save_lookups() {
	if (!m_lookups_path.isEmpty())
		saved_or_said(m_lookups.save(m_lookups_path, QDateTime::currentDateTimeUtc()),
		              "the media lookups");
}

QUrl main_window::current_page() const {
	web_view_backend *v = current_view();
	return v ? v->url() : QUrl();
}

// The tally's name for a model: what was asked, not how its state is shown.
static QString model_id(ai_provider *ai) {
	if (auto *o = qobject_cast<ollama_provider *>(ai))
		return "Ollama " + o->model();
	return ai ? ai->name() : QString();
}

void main_window::list_resolved_media(const QString &host, const QUrl &page,
                                      const resolved_media &m,
                                      const media_reading &r, ai_provider *ai,
                                      const QString &ruled) {
	// Counted against the model, task by task, so the browser can say which
	// tasks it is too weak for rather than leaving the person to notice.
	QStringList warnings;
	if (ai && r.model_answered) {
		model_tally tally;
		settings_store::load_tally(&tally);
		const QString id = model_id(ai);
		// Kept and not flagged: a title the check could not reject but saw
		// something wrong with counts against the model too.
		for (const char *task : { "kind", "artist", "title", "tracklist" })
			tally.record(id, task, r.clean(task));
		settings_store::save_tally(tally);
		warnings = tally.warnings(id);
	} else if (ai) {
		model_tally tally;
		settings_store::load_tally(&tally);
		tally.record(model_id(ai), "answer", false);
		settings_store::save_tally(tally);
		warnings = tally.warnings(model_id(ai));
	}
	const QString kind = media_reading::name_of(r.what);
	// **Kept**, so what was decided outlives the status line: the person can
	// look it up, and corrections per channel will be checked against it.
	if (m_readings) {
		reading_record rec;
		rec.when       = QDateTime::currentDateTimeUtc();
		rec.page       = m.webpage_url.toString();
		rec.id         = m.id;
		rec.extractor  = m.extractor;
		rec.uploader   = m.uploader;
		rec.channel    = m.channel;
		rec.model      = (ai && r.model_answered) ? model_id(ai)
		                                           : QStringLiteral("rules");
		rec.kind       = kind;
		rec.artist     = r.artist;
		rec.title      = r.title;
		rec.is_set     = r.is_set;
		rec.tracklist  = r.tracklist;
		rec.confidence = r.confidence;
		rec.file_name  = ytdlp_resolver::file_name_for(m, QString(), r.artist,
		                                               r.title);
		rec.from_model = r.from_model;
		rec.rejected   = r.rejected;
		rec.flagged    = r.flagged;
		rec.video_title = m.title;
		rec.rule        = ruled;
		m_readings->add(rec);
		if (!m_readings_path.isEmpty())
			saved_or_said(m_readings->save(m_readings_path), "the reading");
	}
	{
		// **The sound to play beside a picture-only stream**: the last
		// sound-only stream yt-dlp lists, since it lists worst first, and a
		// direct file over a manifest, since every player seeks one. Kept per
		// container family too, so a download pairs MP4 with M4A and WebM
		// with WebM, and the two combine without converting either.
		struct sound { const media_format *f = nullptr; bool direct = false; };
		sound any, m4a, webm;
		auto consider = [](sound *s, const media_format &f, bool direct) {
			if (direct || !s->direct)
				*s = sound{ &f, direct };
		};
		for (const media_format &f : m.formats) {
			if (f.has_video || !f.has_audio)
				continue;
			const bool direct = !f.protocol.startsWith("m3u8") &&
			                    !f.protocol.startsWith("http_dash");
			consider(&any, f, direct);
			if (f.ext == "m4a")
				consider(&m4a, f, direct);
			else if (f.ext == "webm")
				consider(&webm, f, direct);
		}
		auto sound_for = [&](const media_format &f) {
			const sound &s = (f.ext == "mp4" && m4a.f) ? m4a
			               : (f.ext == "webm" && webm.f) ? webm : any;
			return s.f;
		};
		// **Best first.** Picture with sound by height, a direct file before
		// a manifest at the same height; sound alone after them -- or before
		// them, for something read as music, where the sound is the point.
		const bool music = r.what == media_reading::kind::music;
		// **The tracklist, saved with the file**, as chapters: the one the
		// reading chose, from the evidence that holds its entries.
		//
		// **And what it is, inside the file** (the holder, 2026-11-11): the
		// reading's artist and title, the day it went up, where it came from
		// and its whole description, so a file whose name and sidecars are
		// lost, or that is later split into its streams, still says so.
		const media_evidence ev = media_evidence::from_json(m.json);
		QList<chapter_mark> marks;
		if (!r.tracklist.isEmpty())
			for (const media_evidence::tracklist &t : ev.tracklists)
				if (t.source == r.tracklist)
					for (const media_evidence::entry &e : t.entries)
						marks << chapter_mark{ e.start, e.text };
		const QString day = m.upload_date.size() == 8
		  ? m.upload_date.left(4) + '-' + m.upload_date.mid(4, 2) + '-' + m.upload_date.right(2)
		  : m.upload_date;
		const QString source = m.webpage_url.toString();
		const QString description =
		  QJsonDocument::fromJson(m.json).object().value("description").toString();
		const QString chapters = media_remux::ffmetadata(marks, ev.duration, {
			{ QStringLiteral("title"),       r.title.isEmpty() ? m.title : r.title },
			{ QStringLiteral("artist"),      r.artist },
			{ QStringLiteral("date"),        day },
			{ QStringLiteral("comment"),     source },
			{ QStringLiteral("url"),         source },
			{ QStringLiteral("description"), description },
		});
		// **A mix leaves its tracklist beside the file too**, and says so when it
		// has none: whether there is one is worth knowing either way.
		media_sheet sheet;
		const bool mix = r.is_set || !r.tracklist.isEmpty();
		if (mix) {
			const QJsonObject whole = QJsonDocument::fromJson(m.json).object();
			sheet = media_sheet::from_evidence(media_evidence::from_json(m.json),
			                                   r.tracklist, r.artist, r.title,
			                                   m.webpage_url,
			                                   whole.value("description").toString());
		}
		const QString sheet_json = mix && settings_store::save_mix_files()
		                             ? sheet.to_json() : QString();
		int added = 0;
		int order = 0;
		QList<media_item> rows;
		const int best_sound = ytdlp_resolver::best_sound_format(m.formats);
		const QSet<int> leads = ytdlp_resolver::picture_leads(m.formats);
		for (int at = 0; at < m.formats.size(); ++at) {
			const media_format &f = m.formats.at(at);
			if (!f.has_video && !f.has_audio)
				continue;
			// One row of sound alone, the best; the pairing above still
			// chooses from all of them.
			if (!f.has_video && at != best_sound)
				continue;
			++order;
			const bool direct = !f.protocol.startsWith("m3u8") &&
			                    !f.protocol.startsWith("http_dash");
			media_item item;
			item.known_media = true;
			item.height      = f.height;
			item.chapters    = chapters;
			item.sheet       = sheet_json;
			item.format_id   = f.format_id;
			item.chunk_size  = f.chunk_size;
			item.has_video = f.has_video;
			item.has_audio = f.has_audio;
			if (f.has_video && !f.has_audio)
				if (const media_format *s = sound_for(f)) {
					item.audio            = s->url;
					item.audio_chunk_size = s->chunk_size;
					item.audio_file_name  = ytdlp_resolver::file_name_for(
					    m, s->ext, r.artist, r.title);
				}
			const int heard = (f.has_audio || !item.audio.isEmpty()) ? 1 : 0;
			item.rank = !f.has_video
			  ? (music ? 300000 : 100000) + order
			  : 200000 + heard * 50000 + f.height * 4 + (direct ? 2 : 0);
			// Trust yt-dlp's protocol rather than re-guessing from the URL --
			// knowing this authoritatively is the entire point of asking it.
			item.kind = (f.protocol.startsWith("m3u8")) ? media_kind::hls
			          : (f.protocol.startsWith("http_dash")) ? media_kind::dash
			                                                 : media_kind::direct;
			item.url       = f.url;
			item.site_host = host;
			// **The headers yt-dlp said the CDN checks.** Parsed into
			// `media_format::headers` from `http_headers` and then dropped
			// here, while the extractor path does `item.headers =
			// v.result.headers` with the comment "the whole point of asking
			// for them". A download of a yt-dlp stream went out naked and
			// collected the 403 this field exists to prevent.
			item.headers   = f.headers;
			item.file_name = ytdlp_resolver::file_name_for(m, f.ext, r.artist,
			                                               r.title);
			// What it carries, said in the row: a picture with nothing to
			// pair is silent whether watched or saved, and the label is the
			// only place that is visible before it is fetched.
			const QString carries = !f.has_video ? QStringLiteral(" · sound only")
			  : f.has_audio ? QString()
			  : item.audio.isEmpty() ? QStringLiteral(" · picture only")
			  : QStringLiteral(" · picture only, the sound is added");
			// **Named for what it is**: the size, the codec and how large,
			// since one size comes in several formats that differ in all
			// but the picture. A stream is said to be one.
			const bool stream = f.protocol.startsWith("m3u8") ||
			                    f.protocol.startsWith("http_dash");
			QStringList what;
			if (f.has_video) {
				what << ytdlp_resolver::picture_group(f);
				what << ytdlp_resolver::codec_name(f.vcodec) +
				          (stream ? QStringLiteral(" stream") : QString());
			} else {
				// The sound by its codec, as the picture is: "Opus 160
				// kbit/s" rather than the file extension it happens to
				// travel in.
				const QString codec = ytdlp_resolver::audio_codec_name(f.acodec);
				what << (codec.isEmpty() ? f.ext : codec) +
				          (f.abr > 0 ? QString(" %1 kbit/s").arg(qRound(f.abr)) : QString()) +
				          (stream ? QStringLiteral(" stream") : QString());
			}
			if (f.filesize > 0)
				what << QLocale().formattedDataSize(f.filesize);
			what.removeAll(QString());
			item.variant    = what.join(" · ");
			item.group      = ytdlp_resolver::picture_group(f);
			item.group_lead = leads.contains(at);
			item.label      = QString("[%1] %2 · %3%4")
			                      .arg(kind, m.title.isEmpty() ? host : m.title,
			                           item.variant, carries);
			// The parts the row's name is made of (`media_row_name`); what
			// the reading thinks it is, and what the row carries, go to the
			// tooltip.
			item.title = m.title.isEmpty() ? host : m.title;
			item.about = QString("Read as %1%2.").arg(kind, carries);
			rows << item;
			++added;
		}
		// What was read and by whom, what fell back and why, and what the
		// tally says about this model -- said, not left to be noticed.
		QString said = added
		  ? QString("yt-dlp (%1): %2 stream(s). It looks like %3%4, by %5: "
		            "\"%6\".")
		        .arg(m.extractor).arg(added)
		        .arg(kind, r.is_set ? QStringLiteral(" (a set)") : QString(),
		             r.artist, r.title)
		  : QStringLiteral("yt-dlp found nothing playable.");
		if (added && mix) {
			said += QString(" Tracklist: %1.").arg(sheet.summary());
		} else if (added) {
			// **Whether there is one, said either way** (the holder, 2026-11-06):
			// not read as a mix is not the same as nothing found, and a person
			// looking for a tracklist should not have to guess which.
			const media_evidence ev = media_evidence::from_json(m.json);
			const int lists = int(ev.tracklists.size() + ev.untimed.size());
			said += lists ? QString(" Not read as a mix; %1 list(s) of times or "
			                        "tracks seen, none saved.").arg(lists)
			              : QStringLiteral(" No tracklist seen.");
		}
		if (added && ai && r.model_answered)
			said += QString(" Read by %1%2.").arg(model_id(ai),
			    r.from_model.size() < 4
			      ? QString(", the rules for the rest") : QString());
		else if (added)
			said += QStringLiteral(" Read by the rules alone.");
		if (!r.rejected.isEmpty())
			said += " Not kept: " + r.rejected.join("; ") + ".";
		if (!r.flagged.isEmpty())
			said += " Looks wrong: " + r.flagged.join("; ") + ".";
		if (!ruled.isEmpty())
			said += " Artist and title by " + ruled + ".";
		for (const QString &w : warnings)
			said += " " + w;
		// Kept for this page, and listed only if it is still the page in
		// front: an answer arriving after somebody moved on waits in the
		// cache for the next time they open Find Media there.
		media_detector::name_apart(&rows, media_dialog::k_save_max_height);
		m_lookups.finish(page, rows, said, QDateTime::currentDateTimeUtc());
		save_lookups();
		if (media_lookups::key(m_lookup_page) == media_lookups::key(page))
			m_lookup_page = QUrl();
		if (media_lookups::key(current_page()) == media_lookups::key(page)) {
			m_media->replace_vouched(host, rows);
			if (m_media_ui)
				m_media_ui->set_lookup_note(said);
			else
				m_status->showMessage(said, 20000);
		}
	}
}

void main_window::open_settings() {
	QString ignored;
	choose_ai(&ignored);          // make sure the providers exist to configure
	settings_dialog dlg(m_players, m_downloads, m_torrents, m_local_ai,
	                     m_external_ai, m_policy, m_filters, m_filters_path,
	                     m_consent, m_site_rules_path, this, m_factory,
	                     m_annoyances);
	connect(&dlg, &settings_dialog::browsing_data_cleared, this,
	         &main_window::forget_shell_caches);
	// **The dialog edits the subscription list; the live rules are this
	// window's.** Adding, removing or disabling one changes what should be in
	// force immediately, and re-reading the cached bodies is the only thing
	// that can do it -- the dialog has no filter list and no interceptor.
	dlg.set_subscription_updater(m_sub_updater);
	connect(&dlg, &settings_dialog::subscriptions_changed, this,
	         &main_window::reload_subscriptions_soon);
	// Cleared and written here rather than in the dialog: the dialog holds the
	// log only to decide whether to offer the control, and this is where the
	// file's path lives. Doing the two halves in two places is how a store
	// ends up emptied in memory and intact on disk.
	// The same shape as `saved_or_said`, and for the same reason: a setting the
	// dialog could not honour is a change the person made that did not happen,
	// and the status bar is where this window says that.
	connect(&dlg, &settings_dialog::could_not_apply, this,
	         [this](const QString &text) {
		if (m_status)
			m_status->showMessage(text, 12000);
		m_page_note = false;
	});
	connect(&dlg, &settings_dialog::annoyance_reports_cleared, this, [this] {
		if (!m_annoyances)
			return;
		m_annoyances->clear_all();
		if (!m_annoyances_path.isEmpty())
			saved_or_said(m_annoyances->save(m_annoyances_path),
			               "the cleared reports");
	});
	dlg.exec();
	// An Update now pressed in the dialog fetched into the profile: read
	// again which yt-dlp to run, at the next lookup.
	m_ytdlp_refresh_due = true;
	// The kiosk lockdown setting may have moved, and the menu entry describes
	// it. Refreshed here for the same reason the views are re-configured
	// below: the dialog is the one place that can change it.
	refresh_kiosk_tip();
	// The same shape: a live controller configured from the old value, and the
	// dialog is the one place that can change it. Without this the setting
	// would take effect on the next launch, which for a control about where a
	// password may be typed is the wrong kind of surprise in both directions.
	// The current view's controller now; the others re-read on their next
	// navigation, which is the same refresh the per-site defaults below get.
	if (autofill_controller *af = current_autofill())
		af->set_https_only(settings_store::autofill_https_only());

	// Global defaults may have moved, and every live view was configured from
	// the old ones. Re-apply rather than wait for the next navigation, or the
	// setting appears not to have taken until the page is reloaded.
	reapply_policy_to_views();

	// **And the number of pages held live, which is the same rule again and
	// was the one setting here that did not follow it.** `enforce_live_cap`
	// ran when a tab was opened and after a renderer crash, and nowhere else
	// -- so somebody who lowered the cap because the machine was struggling
	// got no relief until they opened another tab, which is the opposite of
	// what they were trying to do. Idempotent, so running it after a Cancel
	// that changed nothing costs a comparison.
	QString showing;
	if (web_view_backend *v = current_view())
		showing = m_views_by_id.key(v);
	enforce_live_cap(showing);
	update_status();
	// And whether a delete asks first, which the tree holds.
	m_tree->set_ask_before_delete(settings_store::ask_before_delete());
	// And whether Messenger's page may go in the background.
	if (m_messenger_window)
		m_messenger_window->set_let_wait(settings_store::messenger_let_wait());
	if (m_messenger_window)
		m_messenger_window->set_sending(settings_store::messenger_sending());
	// And whether it is watched with its window closed, and announced
	// (which also sets whether an unsent message keeps its earlier text).
	apply_messenger_background();
	if (m_factory)
		m_factory->set_push_enabled(settings_store::push_messages());
	if (m_feed_window)
		m_feed_window->set_acting(settings_store::feed_acting());
}

void main_window::apply_ai_load(int percent) {
	settings_store::set_ai_load(percent);
	if (m_local_ai)
		m_local_ai->set_load(percent);
	if (m_external_ai)
		m_external_ai->set_load(percent);
	if (m_investigation)
		m_investigation->set_load(percent);
	if (m_ai_jobs_ui)
		m_ai_jobs_ui->set_load(percent);
	if (m_investigation_window)
		m_investigation_window->set_load(percent);
}

void main_window::refresh_ai_jobs_button() {
	const QString s = ai_jobs_dialog::summary(m_ai_jobs);
	m_ai_jobs_button->setText(s);
	m_ai_jobs_button->setVisible(!s.isEmpty());
}

void main_window::open_ai_jobs() {
	if (!m_ai_jobs_ui) {
		m_ai_jobs_ui = new ai_jobs_dialog(m_ai_jobs, this);
		connect(m_ai_jobs_ui, &ai_jobs_dialog::load_changed, this, &main_window::apply_ai_load);
	}
	m_ai_jobs_ui->set_load(settings_store::ai_load());
	m_ai_jobs_ui->show();
	m_ai_jobs_ui->raise();
	m_ai_jobs_ui->activateWindow();
}

void main_window::open_notifications() {
	// Read again at each opening: a dump kept from the command line since
	// is then in the list.
	if (!m_notification_store)
		m_notification_store = std::make_unique<notification_store>();
	// Under the lock another process writes these under, and read only
	// when something changed: refresh loads a store never read yet.
	QString why;
	const std::unique_ptr<QLockFile> held = m_notification_store->lock(&why);
	if (!held || !m_notification_store->refresh(&why)) {
		m_status->showMessage(QStringLiteral("Notifications: ") + why, 8000);
		return;
	}
	if (!m_notifications_ui)
		m_notifications_ui = new notification_window(m_notification_store.get(), this);
	else
		m_notifications_ui->refresh();
	m_notifications_ui->show();
	m_notifications_ui->raise();
	m_notifications_ui->activateWindow();
}

void main_window::open_downloads() {
	if (!m_downloads_ui) {
		m_downloads_ui = new downloads_dialog(m_downloads, m_players,
		                                      m_local_proxy, this);
		// The window is handed an answer rather than the tree: it asks what
		// a node id is called, and the model is the only thing that knows.
		// Empty for an id that is not there, which the history is full of --
		// it outlives the tabs in it.
		//
		// Braced, and the brace is the point: this sat under an unbraced
		// `if` for one build, where it ran on every open rather than once
		// per window. `-Wmisleading-indentation` said so and the style gate
		// said so eight times.
		m_downloads_ui->set_tab_namer([this](const QString &id) -> QString {
			node *n = m_model ? m_model->node_by_id(id) : nullptr;
			return n ? n->title : QString();
		});
	}
	m_downloads_ui->show();
	m_downloads_ui->raise();
	m_downloads_ui->activateWindow();
}

void main_window::confirm_public_download(const QString &source_id,
                                           const QString &note, int job_id) {
	download_source *src = m_downloads->source_by_id(source_id);
	const QString name = src ? src->display_name() : source_id;

	QMessageBox box(this);
	box.setIcon(QMessageBox::Warning);
	box.setWindowTitle(name + " is not a private download");
	box.setText(note);
	box.setInformativeText(
	  "Continue only if that is acceptable for what you are downloading. "
	  "This choice is remembered for the rest of this session.");
	box.setStandardButtons(QMessageBox::Yes | QMessageBox::No);
	box.setDefaultButton(QMessageBox::No);

	if (box.exec() == QMessageBox::Yes) {
		m_downloads->set_consent(source_id, true);
	} else {
		m_downloads->cancel(job_id);
		m_status->showMessage("Download cancelled.", 5000);
	}
}

void main_window::go_back() {
	if (web_view_backend *v = current_view())
		v->back();
}

void main_window::go_forward() {
	if (web_view_backend *v = current_view())
		v->forward();
}

void main_window::reload_page() {
	// The same action, so the same slot: which of the two it means is a
	// property of the moment rather than of the button.
	if (m_loading) {
		if (web_view_backend *v = current_view())
			v->stop();
		set_loading(false);
		m_progress->hide();
		m_status->showMessage("Stopped.", 3000);
		return;
	}
	web_view_backend *v = current_view();
	if (!v)
		return;
	// **A document this program put in the tab reloads as itself**: both
	// backends show it from data with the page's address as its base, and
	// reloading data shows the data again. So a reload of a crawler's copy
	// or a reader document asks for the page, which is what the person
	// means and what the status line promised.
	if (auto it = m_crawler_copy.find(v); it != m_crawler_copy.end() && it->page == v->url()) {
		v->load(it->page);
		return;
	}
	if (auto it = m_reader.find(v); it != m_reader.end()) {
		const QUrl page = it->page;
		m_reader.erase(it);
		v->load(page);
		refresh_reader_action();
		return;
	}
	v->reload();
}

void main_window::mark_dirty() {
	m_save_timer->start();  // debounced flush_tree()
}

void main_window::flush_tree() {
	if (!m_tree_path.isEmpty()) {
		// A copy of what is on disk *before* this write replaces it, so the
		// set of backups is a set of states that were once live rather than
		// of states about to be. Rate limited because this is debounced off
		// every structural change: without the gap a busy hour would be
		// hundreds of copies of a tree that barely moved.
		//
		// The stamp advances even when the copy failed, so an unwritable
		// backup directory costs one warning every few minutes rather than
		// one per save.
		const qint64 now_ms = QDateTime::currentMSecsSinceEpoch();
		if (now_ms - m_last_backup_ms >= k_backup_gap_ms) {
			backup_tree(m_tree_path);
			m_last_backup_ms = now_ms;
		}
		const bool ok = m_model->save(m_tree_path);
		// **Said once per failure, not once per write.** This is debounced off
		// every structural change, so a disk that has filled would otherwise
		// repaint the same warning every few seconds -- and a message that is
		// always there is one nobody reads. The latch clears on the next write
		// that works, so a second failure later is announced again.
		if (!ok && !m_tree_save_failed)
			saved_or_said(false, "the tab tree");
		m_tree_save_failed = !ok;
	}
	// Same latch, same reason: this is reached from the same debounced flush,
	// and a disk that has filled would repaint the warning every few seconds.
	const int lost = persist_histories();
	if (lost > 0 && !m_history_save_failed)
		saved_or_said(false, QString("%1 imported histor%2")
		                          .arg(lost).arg(lost == 1 ? "y" : "ies"));
	m_history_save_failed = lost > 0;
}

// Write the imported back/forward records that are not on disk yet.
//
// **Written once, not on every flush.** A history is a record of where a tab
// had been before it arrived, so it does not change afterwards -- which makes
// "the file exists" a sufficient test and keeps a debounced save from
// rewriting a few hundred small files every time a row is renamed. It also
// leaves a file somebody has edited by hand alone, which the format is
// human-readable in order to allow.
// Returns the number of histories that could not be written, so that a full
// disk is said out loud once rather than losing a permanent record in silence.
int main_window::persist_histories(node *from) {
	if (!m_state)
		return 0;
	node *n = from ? from : (m_model ? m_model->root() : nullptr);
	if (!n)
		return 0;
	// A mirror is somebody else's session and is never written to the tree, so
	// writing its histories would leave state/ full of blobs keyed to ids that
	// no saved tree mentions.
	if (!n->mirror.isEmpty())
		return 0;
	int failed = 0;
	if (!n->history.is_empty() && !n->id.isEmpty() && !m_state->has_history(n->id))
		if (!m_state->save_history(n->id, tab_history_codec::encode(n->history)))
			++failed;
	for (node *c : n->children)
		failed += persist_histories(c);
	return failed;
}

// And the other direction, once the tree is in memory.
void main_window::restore_histories(node *from) {
	if (!m_state)
		return;
	node *n = from ? from : (m_model ? m_model->root() : nullptr);
	if (!n)
		return;
	if (!n->id.isEmpty() && m_state->has_history(n->id))
		n->history = tab_history_codec::decode(m_state->load_history(n->id));
	for (node *c : n->children)
		restore_histories(c);
}

// **The address bar shows the address; the status bar does not repeat it.**
// This echoed the url into the status bar on every navigation, which put the
// same string on screen twice a few pixels apart -- and, worse, made every
// navigation wipe whatever the status bar was saying. A load failure, a
// refused certificate, a blocked popup and a dead renderer all say their piece
// there, and all of them could be erased by the next url_changed. The status
// bar is for what is *happening*; the address bar is for where you are.
// Only http among page schemes: see the header. Kept tiny and pure so the
// address bar's indicator and a test read the same answer.
bool scheme_is_insecure(const QUrl &url) {
	return url.scheme().compare(QLatin1String("http"), Qt::CaseInsensitive) == 0;
}

void main_window::update_address(const QString &page_url, bool force) {
	// A blank page shows an empty bar (`shown_address` says why).
	const QString url = shown_address(page_url);
	// **And not over somebody's typing.** A page that moves on its own -- a
	// meta refresh, a script redirect, a slow load that commits late -- emits
	// `url_changed` whenever it gets there, which is not a moment anybody
	// chose. Written straight into the field, that erases a half-typed address
	// mid-keystroke: measured, `try_navigate` types `example.or` into a page
	// carrying a two-second refresh and reads back the redirect target.
	//
	// `isModified` alone, and the focus of the field is deliberately not part
	// of it. `isModified` is set by an edit and cleared by `setText`, so it
	// says exactly "somebody has changed this since the browser last filled it
	// in" -- which stays true when a notification steals focus mid-address,
	// where a focus test would hand the field back to the next redirect.
	//
	// What ends the edit is therefore an event rather than a loss of focus:
	// pressing return (`navigate_to_address` clears the flag), or moving to
	// another tab, which is a different page and a different address. Those
	// call this with `force`, because the bar is not reporting a navigation
	// then -- it is answering a question the person just asked.
	if (!force && m_address->isModified())
		return;
	m_address->setModified(false);

	// **And not over somebody's cursor either.** `isModified` engages once a
	// key has been pressed, and the moment before that is exactly where a
	// person is: they have tapped the bar, which selects it all, or tapped
	// again to place the cursor, and have not typed yet. A page emitting
	// `url_changed` in that moment -- and a single-page app does so
	// constantly -- reached `setText`, which moves the cursor to the end and
	// drops the selection **even when the text is identical**. So the first
	// keystroke inserted at the end instead of replacing, and a cursor placed
	// to edit jumped away. Reported from use as "difficulty entering and
	// editing the URL"; measured, the cursor went from 5 to 24 on an
	// unchanged address.
	//
	// The bar still follows the page. What it stops doing is throwing away
	// what the person was doing with the field in order to. Identical text
	// is not written at all, and when the text does change under a focused
	// field, a whole-field selection stays whole and a placed cursor stays
	// placed, clamped to the new length.
	if (m_address->text() == url)
		return;
	const bool focused      = m_address->hasFocus();
	const bool all_selected = focused && m_address->hasSelectedText() &&
	                          m_address->selectedText() == m_address->text();
	const int  cursor       = m_address->cursorPosition();
	m_address->setText(url);
	if (!focused)
		return;
	if (all_selected)
		m_address->selectAll();
	else
		m_address->setCursorPosition(qMin(cursor, int(url.size())));
}

void main_window::apply_policy(web_view_backend *view, const QString &host) {
	if (!view)
		return;
	using F = policy::feature;
	view_settings s;
	s.javascript = m_policy->is_allowed(F::javascript, host);
	s.images     = m_policy->is_allowed(F::images, host);
	s.autoplay   = m_policy->is_allowed(F::autoplay, host);
	s.popups     = m_policy->is_allowed(F::popups, host);
	s.webrtc_local = m_policy->is_allowed(F::webrtc_local, host);
	s.fingerprint_noise = !m_policy->is_allowed(F::fingerprinting, host);
	// A rule under this name, since a file has no host for the shield to offer.
	s.local_scripts = m_policy->setting_for("local-files", F::javascript) ==
	                  policy::setting::allow;
	// **Scrollbars are the kiosk's, not the policy's, and this used to hand
	// them back.** `view_settings` is built fresh here and `scrollbars`
	// defaults to true, so every re-apply -- and one runs on each navigation
	// -- restored the bars kiosk mode had turned off. An unattended screen
	// grew scrollbars the moment it followed a link, which is precisely the
	// thing kiosk mode exists to prevent and precisely when nobody is watching
	// it happen.
	//
	// Asked rather than remembered: the controller owns the state and can
	// answer, and a second copy of it here would be a second thing to keep
	// right.
	s.scrollbars = !(m_kiosk && m_kiosk->active());
	view->apply_settings(s);

	// **"Always ask as a desktop for this site", applied on arrival.**
	//
	// Not part of `view_settings`, because it is not a setting the engine
	// carries: it changes the user agent, which is read when a page is fetched,
	// so it can only take effect on a load. Setting it here means the first
	// visit to such a site loads as a phone, the backend notices the mismatch
	// and reloads -- costing one extra round trip and then landing on the page
	// that was wanted. That is the honest cost of a switch that has to be
	// decided before the request it affects.
	//
	// It is a no-op unless the value actually changes, which is what stops the
	// reload from looping: after the second load the view already agrees with
	// the policy and nothing further happens. The per-tab toggle in the View
	// menu writes the same state, so a site rule and a one-off use the same
	// path and cannot disagree about what the view is currently doing.
	const bool want_desktop = m_policy->is_allowed(F::desktop_site, host);
	if (view->desktop_site() != want_desktop)
		view->set_desktop_site(want_desktop);
}

void main_window::open_site_controls() {
	if (!m_policy_dialog) {
		m_policy_dialog = new site_policy_dialog(m_policy, this);
		connect(m_policy_dialog, &site_policy_dialog::policy_changed,
		         this, &main_window::on_policy_changed);
	}
	QString host;
	if (web_view_backend *v = current_view())
		host = v->url().host();
	m_policy_dialog->set_host(host);
	// **Dropped from the button that opens it**, its right edge under the
	// shield's, as a toolbar button's menu drops. It used to open from the
	// address bar's left end, the far side of the window from the shield, over
	// the tree (2026-12-11, walked as a new user): a click on the right and a
	// panel on the left read as something else having happened. Kept on the
	// screen, and under the address bar's row either way.
	// Its own size, which set_host has just fitted to what the rows say.
	const QSize size = m_policy_dialog->size();
	QPoint at = m_address->mapToGlobal(QPoint(0, m_address->height() + 2));
	if (m_shield_button && m_shield_button->isVisible())
		at.setX(m_shield_button->mapToGlobal(QPoint(m_shield_button->width(), 0)).x()
		        - size.width());
	if (const QScreen *s = screen()) {
		const QRect avail = s->availableGeometry();
		at.setX(qBound(avail.left(), at.x(), qMax(avail.left(), avail.right() + 1 - size.width())));
		at.setY(qBound(avail.top(), at.y(), qMax(avail.top(), avail.bottom() + 1 - size.height())));
	}
	m_policy_dialog->move(at);
	m_policy_dialog->show();
	m_policy_dialog->raise();
}

void main_window::on_policy_changed() {
	if (!m_policy_path.isEmpty())
		saved_or_said(m_policy->save(m_policy_path), "the site settings");

	// **Not the place to drop the detector's records**, though it was in a
	// first attempt. This slot is connected to the shield's dialog only, so a
	// media_detect change made in the settings dialog -- which is where the
	// global default for it lives -- would not have reached it. The detector
	// connects itself to `policy_engine::changed` instead, which every mutation
	// emits from wherever it was made.

	if (web_view_backend *v = current_view()) {
		apply_policy(v, v->url().host());
		v->reload();
	}
}

void main_window::save_view_state() const {
	if (m_view_path.isEmpty() || !m_model || !m_tree || !m_proxy)
		return;
	QSettings v(m_view_path, QSettings::IniFormat);
	// The open folders, by node id. **Ids, not row numbers**: a row number
	// is a position in a tree that reorders itself, so a saved row would
	// restore the wrong folder as soon as the shape moved. And while a
	// search or the Show choice has everything expanded, the folds held for
	// afterwards are the ones worth keeping, not the filter's.
	const QStringList open = m_tree->folds_to_keep();
	v.setValue("open_folders", open.join(QLatin1Char(',')));
	if (node *n = selected_node())
		v.setValue("current", n->id);
	else
		v.remove("current");
	// Base64 because saveGeometry is binary and this file is meant to be
	// readable and hand-editable like the policy beside it; a raw blob in an
	// ini is neither.
	v.setValue("geometry", QString::fromLatin1(saveGeometry().toBase64()));
	if (m_sort_box)
		v.setValue("sort", m_sort_box->currentIndex());
	if (m_show_box)
		v.setValue("show", m_show_box->currentIndex());
	// Only meaningful for a window wide enough to have a pane; a drawer always
	// starts closed. Written unconditionally so a window that was narrow at
	// the end does not lose what it had when it was wide.
	v.setValue("tree_visible", m_tree_visible);
	v.setValue("tree_width", m_tree_width);
	// Written even when zero, which is the "never dragged" value: a profile
	// that says nothing and one that says "follow the formula" should read
	// back the same.
	v.setValue("drawer_width", m_drawer_width);
}

void main_window::restore_view_state() {
	// **No file means first run, and first run keeps the old behaviour.**
	// Everything expanded is the right thing to show somebody who has never
	// arranged anything; it is only wrong as an answer to somebody who has.
	if (m_view_path.isEmpty() || !QFileInfo::exists(m_view_path)) {
		m_tree->expandAll();
		return;
	}
	QSettings v(m_view_path, QSettings::IniFormat);

	const QByteArray geom =
	  QByteArray::fromBase64(v.value("geometry").toString().toLatin1());
	if (!geom.isEmpty())
		restoreGeometry(geom);
	if (m_sort_box) {
		const int sort = v.value("sort", -1).toInt();
		if (sort >= 0 && sort < m_sort_box->count())
			m_sort_box->setCurrentIndex(sort);
	}

	// **Through `set_tree_visible`, not by assigning the members.** The
	// button, the pane and the flag have to agree, and the one function that
	// makes them agree is the one the button uses -- writing the fields here
	// as well would be a second place that has to be kept in step with it.
	m_tree_width = qMax(120, v.value("tree_width", m_tree_width).toInt());
	// Not clamped here, because the window it has to fit inside is not built
	// yet -- `layout_drawer` bounds it against the width it actually has, which
	// is what makes a width carried from a tablet safe on a phone.
	m_drawer_width = qMax(0, v.value("drawer_width", m_drawer_width).toInt());
	set_tree_visible(v.value("tree_visible", true).toBool());

	// Collapse first, then open what was open. Without the collapse this would
	// only ever add folders: a run that starts from an expanded tree and is
	// told to open three would leave every other folder open too, and the
	// setting would look like it did nothing.
	m_tree->collapseAll();
	const QStringList open =
	  v.value("open_folders").toString().split(QLatin1Char(','), Qt::SkipEmptyParts);
	for (const QString &id : open) {
		node *n = m_model->node_by_id(id);
		if (!n)
			continue;   // a folder deleted since; not an error
		const QModelIndex idx = m_proxy->mapFromSource(m_model->index_for_node(n));
		if (idx.isValid())
			m_tree->setExpanded(idx, true);
	}
	// **After the folds**, because choosing a kind holds the folds and
	// expands everything: before, it would hold the tree the restore was
	// about to replace.
	if (m_show_box) {
		const int show = v.value("show", 0).toInt();
		if (show >= 0 && show < m_show_box->count())
			m_show_box->setCurrentIndex(show);
	}

	// And the tab that was in front. Activated rather than merely selected: a
	// selection highlights a row, and what was asked for is the page back.
	const QString current = v.value("current").toString();
	if (node *n = current.isEmpty() ? nullptr : m_model->node_by_id(current)) {
		const QModelIndex idx = m_proxy->mapFromSource(m_model->index_for_node(n));
		if (idx.isValid()) {
			m_tree->setCurrentIndex(idx);
			m_tree->scrollTo(idx);
			if (!n->is_folder())
				on_tree_activated(idx);
		}
	}

	// **Apply what was just read, rather than waiting for something to resize
	// the window.** `restoreGeometry` above runs fifteen lines before
	// `drawer_width` is read, so a window restored into drawer mode is laid
	// out from the formula and the saved width arrives too late. At startup
	// the `show()` that follows resizes and hides it -- which is why the
	// obvious test passed -- but a tree loaded into a window that is already
	// on screen gets no such second chance, and the drawer came back 295 wide
	// with 250 sitting in the member. That is a path a person takes: the tree
	// is loadable from the menu at any time.
	//
	// Moving the reads above `restoreGeometry` would not fix it. A window
	// already the saved size gets no resize event from restoring that size, so
	// there is nothing for an earlier read to be in time FOR. What the case
	// needs is the layout itself, which is what this asks for; it returns at
	// once when the window is wide.
	layout_drawer();
}

// Everything that has to be on disk before this process stops existing.
//
// Split out of `closeEvent` because closing the window is no longer the only
// way the browser ends. A signalled exit -- a logout, a shutdown, a Ctrl-C --
// never delivers a close event, so for as long as this was the body of one it
// was also the list of things a signalled exit threw away: not just the tree,
// which the debounce timer had usually just written, but the view state and
// every live tab's suspended blob, neither of which anything else writes.
//
// It suspends the live views, so it is the *end*, not a checkpoint. Nothing
// that means to carry on running may call it.
bool main_window::save_everything() {
	// Leave kiosk first, so the presented view is back in the stack and can be
	// suspended with the rest.
	if (m_kiosk && m_kiosk->active())
		m_kiosk->exit();

	// Persist live tabs as suspended blobs so they restore next launch,
	// then write the tree structure.
	const QList<QString> live_ids = m_views_by_id.keys();
	for (const QString &id : live_ids)
		if (node *n = m_model->node_by_id(id))
			suspend_node(n);
	bool tree_written = true;
	if (!m_tree_path.isEmpty())
		tree_written = m_model->save(m_tree_path);
	if (!m_policy_path.isEmpty())
		saved_or_said(m_policy->save(m_policy_path), "the site settings");
	save_view_state();
	return tree_written;
}

void main_window::closeEvent(QCloseEvent *event) {
	// **The one moment the answer is still worth something.** Everywhere else
	// a failed tree write is a status-bar line, because the browser carries on
	// and the next debounced save may well succeed. Here there is no next one:
	// the window is going and the tree in memory goes with it, so a silent
	// failure is the difference between a session restored and a session gone.
	//
	// Asked rather than announced for the same reason -- a message shown as
	// the window disappears is a message nobody reads. And asked *only* here:
	// the other caller is the signal handler, which runs during a logout with
	// a session manager counting seconds, and a modal there would hang the
	// shutdown to no purpose.
	if (!save_everything()) {
		const QMessageBox::StandardButton pick = QMessageBox::warning(
		    this, "Hydra",
		    QString("The tab tree could not be written to\n%1\n\n"
		             "Closing now loses every tab opened, moved or closed since "
		             "the last save that worked.").arg(m_tree_path),
		    QMessageBox::Retry | QMessageBox::Close, QMessageBox::Retry);
		if (pick == QMessageBox::Retry && !save_everything()) {
			// Still failing, so stay open and let them free some space. They
			// can close anyway from the same dialog next time.
			event->ignore();
			return;
		}
	}
	QWidget::closeEvent(event);
}

void main_window::open_readings() {
	readings_dialog dlg(m_readings, m_channel_rules, this);
	connect(&dlg, &readings_dialog::cleared, this, [this] {
		if (m_readings && !m_readings_path.isEmpty())
			saved_or_said(m_readings->save(m_readings_path),
			               "the cleared readings");
	});
	// A correction changes the reading and, where kept, the channel's rule.
	connect(&dlg, &readings_dialog::corrected, this,
	         [this](const QString &model, const QStringList &overruled) {
		// The correction is evidence the checks could not see: a kept answer
		// that was wrong. Counted where the reading was the model's.
		if (!overruled.isEmpty() && model != QLatin1String("rules")) {
			model_tally tally;
			settings_store::load_tally(&tally);
			for (const QString &task : overruled)
				tally.overrule(model, task);
			settings_store::save_tally(tally);
		}
		if (m_readings && !m_readings_path.isEmpty())
			saved_or_said(m_readings->save(m_readings_path), "the correction");
		if (m_channel_rules && !m_channel_rules_path.isEmpty())
			saved_or_said(m_channel_rules->save(m_channel_rules_path),
			               "the channel rule");
	});
	dlg.exec();
}


// **Messenger, natively** (project.md, *Site apps*). The hidden page is
// started when the window opens and, unless the person chose to have it read
// with the window closed (#site-app-background), stopped when it closes: a
// page Facebook's size held for a window nobody has open is the memory the
// holder asked to be rid of. What was read stays in the store until a clear.
void main_window::make_messenger() {
	if (m_messenger_host)
		return;
	keep_site_store(QStringLiteral("Messenger"));
	m_messenger_host = new site_app_host(m_factory, m_messenger, this);
	m_messenger_watch = new messenger_watch(m_messenger_host, m_messenger, m_messages, this);
	m_messenger_watch->set_notify(settings_store::messenger_notify());
	m_messenger_watch->set_looking([this] {
		return m_messenger_window && m_messenger_window->isActiveWindow();
	});
	// One reading at a time, whoever asks: another program (`--read`) or
	// the background download (#messenger-download).
	m_messenger_fetch = new messenger_fetch(m_messenger_host, m_messenger, m_messages, this);
	connect(m_messenger_fetch, &messenger_fetch::finished, this, [this] {
		QString why;
		m_messages->save_to_disk(&why);
		// The page as the settings leave it: on the list and away when
		// read in the background, stopped otherwise.
		apply_messenger_background();
	});
	m_messenger_download = new messenger_download(m_messenger_host, m_messenger, m_messages,
	                                              m_messenger_fetch, this);
	// Not let go while it reads: a look's plan would throw the page away.
	connect(m_messenger_download, &messenger_download::busy_changed, this, [this](bool busy) {
		if (busy)
			m_messenger_host->set_away({});
		else if (!m_messenger_window && settings_store::messenger_background())
			m_messenger_host->set_away(settings_store::push_messages() ? messenger_app::k_watch_pushed
			                                                           : messenger_app::k_watch);
	});
	// The notifier outlives the window, so a notification still up after
	// the window closed opens it again when clicked.
	m_messenger_notifier = new qtkit_desktop_notifier(QStringLiteral("Hydra"),
	                                                  QStringLiteral("se.vibes.hydra"), this);
	connect(m_messenger_notifier, &qtkit_desktop_notifier::acted, this,
	        [this](const QString &thread, const QString &action) {
		if (action != QLatin1String("default"))
			return;
		open_messenger();
		if (m_messenger_window)
			m_messenger_window->show_thread(thread);
	});
	connect(m_messenger_watch, &messenger_watch::arrived, m_messenger_notifier,
	        [this](const QString &thread, const QString &name, const QString &line) {
		// As Facebook's own notification does: who, and what they wrote, as
		// the list shows it (#site-app-notify).
		qtkit_notification n;
		n.summary = name.left(100);
		n.body = line.isEmpty() ? QStringLiteral("New message on Messenger") : line.left(300);
		n.actions = QStringList{ QStringLiteral("default"), QStringLiteral("Open") };
		n.category = QStringLiteral("im.received");
		m_messenger_notifier->show(thread, n);
	});
	// Read with no window open, the list is kept as it is read, as the
	// window's own autosave keeps its lines.
	auto *autosave = new QTimer(this);
	autosave->setSingleShot(true);
	autosave->setInterval(60000);
	connect(autosave, &QTimer::timeout, this, [this] {
		if (m_messages && !m_messenger_window)
			m_messages->save_to_disk();
	});
	connect(m_messages, &message_store::threads_changed, autosave, [this, autosave] {
		if (!m_messenger_window && !autosave->isActive())
			autosave->start();
	});
}

void main_window::apply_messenger_background() {
	// Whether an unsent or edited message keeps its earlier text. Set here
	// so it holds whether the reading is the window's or the background
	// watch's, and from the first start, not only after the dialog.
	if (m_messages)
		m_messages->set_keep_replaced(QStringLiteral("messenger"),
		                              settings_store::messenger_keep_unsent());
	if (m_messenger_watch)
		m_messenger_watch->set_notify(settings_store::messenger_notify());
	// The download only while nobody else has the page.
	if (m_messenger_download)
		m_messenger_download->set_on(!m_messenger_window && settings_store::messenger_background());
	if (m_messenger_window)
		return;   // the window has the page; its closing asks again
	if (!settings_store::messenger_background()) {
		if (m_messenger_host)
			m_messenger_host->stop();
		return;
	}
	make_messenger();
	m_messenger_host->start();
	// On the list, never in a conversation: opening one marks it seen for
	// the sender (#site-app-unread), and nobody is reading.
	m_messenger_host->command(QStringLiteral("list"));
	m_messenger_host->set_away(settings_store::push_messages() ? messenger_app::k_watch_pushed
	                                                           : messenger_app::k_watch);
}

void main_window::site_notified(const QUrl &origin) {
	const QString host = origin.host().toLower();
	const auto under = [&host](const char *domain) {
		const QString d = QString::fromLatin1(domain);
		return host == d || host.endsWith(QLatin1Char('.') + d);
	};
	if (!under("facebook.com") && !under("messenger.com"))
		return;
	// The window has the live page, which reads what arrives as it comes.
	if (m_messenger_window || !settings_store::messenger_background() || !m_messenger_host)
		return;
	if (m_messenger_fetch && m_messenger_fetch->status().startsWith(QLatin1String("reading")))
		return;
	qInfo("messenger: Facebook's notification arrived; looking now");
	if (m_messenger_download)
		m_messenger_download->new_look();
	m_messenger_host->start();
	m_messenger_host->retry();
}

void main_window::notification_clicked(const QUrl &origin) {
	if (isMinimized())
		showNormal();
	raise();
	activateWindow();
	const QString host = origin.host().toLower();
	const auto under = [&host](const char *domain) {
		const QString d = QString::fromLatin1(domain);
		return host == d || host.endsWith(QLatin1Char('.') + d);
	};
	if (under("facebook.com") || under("messenger.com")) {
		open_messenger();
		return;
	}
	if (host.isEmpty() || !m_model)
		return;
	node *best = nullptr;
	std::function<void(node *)> walk = [&](node *n) {
		if (!n)
			return;
		if (!n->is_folder() && n->mirror.isEmpty() &&
		    QUrl::fromUserInput(n->url).host().toLower() == host &&
		    (!best || n->last_seen > best->last_seen))
			best = n;
		for (node *c : n->children)
			walk(c);
	};
	walk(m_model->root());
	if (best)
		open_node(best);
	else
		open_url(origin);
}

void main_window::open_messenger() {
	if (m_messenger_window) {
		m_messenger_window->show();
		m_messenger_window->raise();
		m_messenger_window->activateWindow();
		return;
	}
	make_messenger();
	// The window takes the page: a background reading ends here, so the
	// conversation is not switched under the person.
	m_messenger_download->set_on(false);
	m_messenger_fetch->cancel(QStringLiteral("the Messenger window opened"));
	m_messenger_host->start();
	m_messenger_host->retry();
	auto *w = new messenger_window(m_messenger_host, m_messenger, m_messages, this);
	w->setAttribute(Qt::WA_DeleteOnClose);
	connect(w, &messenger_window::open_in_tab, this, [this](const QUrl &url) { open_url(url); });
	connect(w, &messenger_window::open_link, this, [this](const QUrl &url) {
		open_url(url);
		// A Facebook video: Find Media opens over its tab and looks it up
		// with yt-dlp, which is where it is watched (#messenger-links).
		if (messenger_cards::facebook_video(url))
			open_media();
	});
	keep_site_store_with(w, QStringLiteral("Messenger"));
	m_messenger_window = w;
	// Queued, so the window is gone -- `m_messenger_window` null -- by the
	// time the background is asked about.
	connect(w, &QObject::destroyed, this, &main_window::apply_messenger_background,
	        Qt::QueuedConnection);
	w->set_let_wait(settings_store::messenger_let_wait());
	w->set_sending(settings_store::messenger_sending());
	if (m_structure_next) {
		m_structure_next = false;
		w->record_structure_next();
	}
	connect(w, &messenger_window::seen, m_messenger_notifier, &qtkit_desktop_notifier::withdraw_all);
	w->show();
}

// **The feed, natively** (project.md, *Site apps*, #site-app-feed-live): the
// same hidden-page mechanism as Messenger, on Facebook's newest-first feed
// addresses, with every story the page's data marks as paid for left out.
// Started with its window and stopped with it, for the same reason.
void main_window::open_feed() {
	if (m_feed_window) {
		m_feed_window->show();
		m_feed_window->raise();
		m_feed_window->activateWindow();
		return;
	}
	if (!m_feed_host)
		m_feed_host = new site_app_host(m_factory, m_feed, this);
	keep_site_store(QStringLiteral("Feed"));
	m_feed_host->start();
	auto *w = new feed_window(m_feed_host, m_feed, m_messages, this);
	// Judging waits its turn with the other background AI work (#ai-jobs).
	w->judge()->set_queue(m_ai_jobs);
	w->setAttribute(Qt::WA_DeleteOnClose);
	connect(w, &feed_window::open_in_tab, this, [this](const QUrl &url) {
		open_url(url);
		// A post's link to a Facebook video: watched through Find Media.
		if (messenger_cards::facebook_video(url))
			open_media();
	});
	// A story's video by the person's own player, as Watch hands one over.
	connect(w, &feed_window::play_video, this, [this](const QUrl &file, const QUrl &page) {
		media_item item;
		item.kind = media_kind::direct;
		item.url = file;
		item.page = page;
		item.site_host = page.host();
		item.label = QStringLiteral("Facebook video");
		QString error;
		if (!m_players || !m_players->play(item, &error))
			m_status->showMessage(QStringLiteral("Could not play the video: %1").arg(error), 8000);
	});
	connect(w, &QObject::destroyed, this, [this] {
		if (m_feed_host)
			m_feed_host->stop();
	});
	w->images()->set_user_agent(m_factory->user_agent());
	w->set_acting(settings_store::feed_acting());
	// **A local model of its own, or none** (#feed-judge): the routine model,
	// asked in the background; one that is not on this machine is refused
	// by the judge itself, whatever the AI setting says for other jobs.
	{
		auto *local = new ollama_provider(w);
		settings_store::load_into(nullptr, nullptr, nullptr, local, nullptr);
		const QString model = settings_store::routine_ollama_model();
		if (!model.isEmpty()) {
			local->set_model(model);
			local->set_model_chosen(true);
		}
		local->set_load(settings_store::ai_load());
		connect(local, &ollama_provider::probe_finished, w, [w, local](bool) { w->set_ai(local); });
		local->probe();
	}
	keep_site_store_with(w, QStringLiteral("Feed"));
	m_feed_window = w;
	w->show();
}

// What earlier sessions kept, before a page starts adding to it. The store is
// plaintext now (#site-app-plaintext); only a one-time migration of a sealing
// build's file needs the keyring, and if it cannot answer the status says so.
bool main_window::save_site_store(QString *why) {
	if (!m_messages || !m_messages_loaded)
		return true;
	return m_messages->save_to_disk(why);
}

QString main_window::read_conversation(const QString &thread, int older, bool structure) {
	if (m_messenger_window)
		return QStringLiteral("refused: the Messenger window is open; read the conversation there");
	make_messenger();
	// Not away while reading: a look's plan would throw the page away.
	m_messenger_host->set_away({});
	QString why;
	if (!m_messenger_fetch->start(thread, older, &why, structure))
		return QStringLiteral("refused: ") + why;
	return QStringLiteral("reading");
}

QString main_window::record_structure_next() {
	if (m_messenger_window)
		m_messenger_window->record_structure_next();
	else
		m_structure_next = true;
	return QStringLiteral("armed");
}

QString main_window::read_status(const QString &thread) const {
	if (!m_messenger_fetch || m_messenger_fetch->thread() != thread)
		return QStringLiteral("failed: not being read");
	return m_messenger_fetch->status();
}

void main_window::keep_site_store(const QString &what) {
	m_messages_loaded = true;
	QString why;
	if (!m_messages->load_from_disk(&why))
		m_status->showMessage(what + QStringLiteral(": what was read before is not loaded. ") + why,
		                      8000);
}

// **Kept as it is read, not only on close**: a crash otherwise loses a whole
// session of reading, and reading a site back is the slow part. At most once
// a minute, and only while a site app's window is open; and once more when
// it closes.
void main_window::keep_site_store_with(QWidget *w, const QString &what) {
	connect(w, &QObject::destroyed, this, [this, what] {
		QString why;
		if (m_messages && !m_messages->save_to_disk(&why))
			m_status->showMessage(what + QStringLiteral(": what was read is not kept. ") + why,
			                      8000);
	});
	auto *autosave = new QTimer(w);
	autosave->setSingleShot(true);
	autosave->setInterval(60000);
	connect(autosave, &QTimer::timeout, this, [this] {
		if (m_messages)
			m_messages->save_to_disk();
	});
	connect(m_messages, &message_store::lines_changed, autosave, [autosave] {
		if (!autosave->isActive())
			autosave->start();
	});
}
