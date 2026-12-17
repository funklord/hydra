#include "media_dialog.h"
#include "data_dirs.h"
#include "download_route.h"
#include "media_sheet.h"
#include "list_columns.h"

#include "empty_state.h"
#include "download_manager.h"
#include "download_source.h"
#include "mse_tap.h"
#include "player_launcher.h"
#include "local_proxy.h"
#include "stream_assembly.h"

#include <algorithm>

#include <QDialogButtonBox>
#include <QHeaderView>
#include <QLocale>
#include <QEvent>
#include <QFileInfo>
#include <QStandardPaths>
#include <QFile>
#include <QPointer>
#include <QDir>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPushButton>
#include <QResizeEvent>

namespace {

// **A control that cannot work looks unavailable**, which is this project's
// own rule -- see `gate_send` in ai_provider.h, written for the Send button
// after it sat enabled beside an explanation of why pressing it would fail.
// The media rows were the place the rule was not applied: Watch and Download
// were offered on every row and refused after the click, with the reason
// arriving as a message about something the user had already decided to do.
//
// The reason goes on the button, because "why is this greyed out" is a
// question asked of the button.
void gate(QAbstractButton *b, bool ok, const QString &why) {
	if (!b)
		return;
	b->setEnabled(ok);
	if (!ok)
		b->setToolTip(why);
}

// Whether anything here can fetch this item, and why not when it cannot.
//
// **HLS is fetchable even when no download source will take it**: `save()`
// routes it to the segment assembler instead, so asking the sources alone
// would grey a row that works. That is the trap in gating on `accepts()` by
// itself.
// Manifest kinds the segment assembler can turn into one local file. Named
// once because three decisions ask it -- whether Save is offered, whether Watch
// assembles, and whether a row is greyed -- and a fourth answer would be a
// fourth thing to keep in step.
bool is_assemblable(const media_item &item) {
	return item.kind == media_kind::hls || item.kind == media_kind::dash;
}

bool can_fetch(const media_item &item, download_manager *dm, QString *why) {
	if (is_assemblable(item))
		return true;
	if (!dm) {
		*why = "Downloads are not available in this window.";
		return false;
	}
	for (download_source *s : dm->sources()) {
		QString w;
		if (item.known_media ? s->accepts_known_media(item.url, &w)
		                     : s->accepts(item.url, &w))
			return true;
		if (why->isEmpty() && !w.isEmpty())
			*why = w;
	}
	if (why->isEmpty())
		*why = "Nothing here knows how to fetch that address.";
	return false;
}

// Whether a player can be handed this, and why not when it cannot.
//
// A player that does not take manifests is not a refusal: `watch()` assembles
// an HLS stream into a progressive file first. What stops Watch entirely is
// having no player at all.
bool can_watch(const media_item &item, player_launcher *pl, QString *why) {
	if (!pl) {
		*why = "No player is configured in this window.";
		return false;
	}
	if (is_assemblable(item) && !pl->selected_handles_streams())
		return true;
	if (pl->installed().isEmpty() && pl->custom_command().trimmed().isEmpty()) {
		*why = "No media player was found. Install one, or set a command in Settings.";
		return false;
	}
	return true;
}

}  // namespace

#include <QTreeWidget>
#include <QVBoxLayout>

namespace {

QString kind_label(media_kind k) {
	switch (k) {
		case media_kind::hls:     return "HLS stream";
		case media_kind::dash:    return "DASH stream";
		case media_kind::direct:  return "File";
		case media_kind::segment: return "Segment";
		// Named rather than left to the fallthrough, so that a kind added
		// later is a warning here instead of quietly becoming "Unknown". It
		// should not arrive: nothing builds an item for a request classify
		// could not place.
		case media_kind::unknown:  return "Unknown";
	}
	return "Unknown";
}

// **The kind as a small mark in front of the name**, not a column of its
// own -- the holder, 2026-10-22, on a phone where the column took width the
// names needed and said what the name mostly said already. Drawn here in
// the palette's text colour rather than taken from an icon theme, so it
// reads on a light or a dark scheme and on a phone with no theme at all.
// What it means is in the row's tooltip.
enum class row_mark { file, stream, segment, playing };

QIcon mark_icon(row_mark m, const QPalette &pal) {
	const int s = 32;   // drawn large and scaled down by the view
	QPixmap px(s, s);
	px.fill(Qt::transparent);
	QPainter p(&px);
	p.setRenderHint(QPainter::Antialiasing);
	const QColor ink = pal.color(QPalette::Text);
	p.setPen(QPen(ink, 2.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
	p.setBrush(Qt::NoBrush);
	switch (m) {
	case row_mark::file: {
		// A page with its corner folded.
		QPainterPath page;
		page.moveTo(8, 4);
		page.lineTo(19, 4);
		page.lineTo(25, 10);
		page.lineTo(25, 28);
		page.lineTo(8, 28);
		page.closeSubpath();
		p.drawPath(page);
		p.drawLine(QPointF(19, 4), QPointF(19, 10));
		p.drawLine(QPointF(19, 10), QPointF(25, 10));
		break;
	}
	case row_mark::stream:
		// Pieces in a row, which is what a stream is.
		for (int i = 0; i < 3; ++i)
			p.drawRoundedRect(QRectF(5, 6 + i * 8, 22, 5), 1.5, 1.5);
		break;
	case row_mark::segment:
		p.drawRoundedRect(QRectF(5, 14, 22, 5), 1.5, 1.5);
		break;
	case row_mark::playing:
		p.setPen(Qt::NoPen);
		p.setBrush(QColor(0xd9, 0x48, 0x3b));
		p.drawEllipse(QRectF(8, 8, 16, 16));
		break;
	}
	return QIcon(px);
}

row_mark mark_for(media_kind k) {
	switch (k) {
	case media_kind::hls:
	case media_kind::dash:    return row_mark::stream;
	case media_kind::segment: return row_mark::segment;
	default:                  return row_mark::file;
	}
}

}  // namespace

media_dialog::media_dialog(media_detector *detector, player_launcher *players,
                            download_manager *downloads, local_proxy *proxy,
                            mse_tap *tap, stream_assembly *assembly,
                            QWidget *parent)
  : QDialog(parent), m_detector(detector), m_players(players),
    m_downloads(downloads), m_proxy(proxy), m_tap(tap), m_assembly(assembly) {
	setWindowTitle("Media on this page");
	resize(720, 340);

	auto *outer = new QVBoxLayout(this);

	m_list = new QTreeWidget(this);
	m_list->setColumnCount(3);
	m_list->setHeaderLabels({"Name", "Host", ""});
	m_list->setRootIsDecorated(false);
	list_columns::resizable(m_list, 0);   // the name
	outer->addWidget(m_list, 1);

	// **The empty state goes over the rows area, not under it.** It used to be
	// one of `m_status`'s texts, which left a dialog-sized black table with the
	// explanation stranded beneath it -- the tab tree and the downloads dialog
	// both centre theirs in the space that is empty, and this was the odd one
	// out. Nobody had seen it because the media dialog needs a loaded page to
	// photograph, so the capture pass had always skipped it -- `try_look` runs
	// against a local fixture now, so it does not.
	//
	// The placement is `empty_state`'s business; see its header for why the
	// overlay is in the viewport and why both its pointers are guarded.
	m_empty = new empty_state(m_list, this);

	m_status = new QLabel(this);
	m_status->setWordWrap(true);
	outer->addWidget(m_status);
	m_lookup = new QLabel(this);
	m_lookup->setObjectName("media_lookup_note");
	m_lookup->setWordWrap(true);
	m_lookup->setTextFormat(Qt::PlainText);
	outer->addWidget(m_lookup);
	m_login = new QPushButton(tr("Try with my &YouTube login"), this);
	m_login->setObjectName("media_try_login");
	m_login->setToolTip(tr("Looks this page up once more with the YouTube account signed in to Hydra. yt-dlp "
	                       "warns that YouTube may ban an account used this way, for a time or for good; a spare "
	                       "account is safer."));
	m_login->hide();
	connect(m_login, &QPushButton::clicked, this, [this] {
		m_login->hide();
		emit login_requested();
	});
	{
		auto *row = new QHBoxLayout;
		row->addWidget(m_login);
		row->addStretch(1);
		outer->addLayout(row);
	}

	// Rows found while this is open -- a lookup finishing, detection seeing
	// the player start -- are listed as they come rather than at the next
	// opening.
	connect(m_detector, &media_detector::site_updated, this,
	        [this](const QString &site, int) {
		if (site == m_site)
			repopulate();
	});

	// While this is open its own line is where somebody is looking, so the
	// assembly reports here too. It goes on reporting to the window after the
	// dialog closes -- the connection is bound to `this` and dies with it,
	// which is the whole reason the assembly is not.
	if (m_assembly)
		connect(m_assembly, &stream_assembly::status, this,
		         [this](const QString &text) { m_status->setText(text); });

	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
	// Offered in every state, not only the empty one. A list that detection
	// filled can still be missing the stream somebody wants -- a page that
	// requested one manifest for a trailer and plays the feature through its
	// own scripts is the ordinary case -- so this is not an error path.
	QPushButton *refresh = buttons->addButton("&Refresh", QDialogButtonBox::ActionRole);
	refresh->setObjectName("media_refresh");
	refresh->setToolTip("Look this page up again, rather than using what was "
	                    "found earlier.");
	connect(refresh, &QPushButton::clicked, this, &media_dialog::refresh_requested);
	// **One Save for what yt-dlp found**, so a person does not have to read
	// 45 rows to get the sound of a set. It asks every time which of the
	// three, by the holder's choice, and picks the row; the rows below stay
	// for anything else.
	m_save = buttons->addButton("⬇ &Save…", QDialogButtonBox::ActionRole);
	m_save->setObjectName("media_save");
	auto *menu = new QMenu(m_save);
	QAction *sound   = menu->addAction("&Sound only");
	QAction *picture = menu->addAction(QString("&Picture and sound (up to %1p)")
	                                       .arg(k_save_max_height));
	QAction *both    = menu->addAction("&Both, as two files");
	sound->setObjectName("media_save_sound");
	picture->setObjectName("media_save_picture");
	both->setObjectName("media_save_both");
	connect(menu, &QMenu::aboutToShow, this, [this, sound, picture, both] {
		const QList<media_item> items = m_detector->items_for(m_site, QUrl(m_ctx.referer));
		const bool s = media_detector::best_sound(items) >= 0;
		const bool p = media_detector::best_picture(items, k_save_max_height) >= 0;
		sound->setEnabled(s);
		picture->setEnabled(p);
		both->setEnabled(s && p);
	});
	connect(sound, &QAction::triggered, this, [this] { save_as(save_choice::sound); });
	connect(picture, &QAction::triggered, this,
	         [this] { save_as(save_choice::picture); });
	connect(both, &QAction::triggered, this, [this] { save_as(save_choice::both); });
	m_save->setMenu(menu);
	m_save->setVisible(false);
	connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
	outer->addWidget(buttons);
}

void media_dialog::save_as(save_choice choice) {
	const QList<media_item> items = m_detector->items_for(m_site, QUrl(m_ctx.referer));
	const int s = media_detector::best_sound(items);
	const int p = media_detector::best_picture(items, k_save_max_height);
	QStringList said;
	if (choice != save_choice::sound && p >= 0) {
		save(items[p]);
		said << "the picture and sound, " + QString::number(items[p].height) + "p";
	}
	// The sound alone, fetched again when its picture is fetching it too:
	// the pair's copy goes into the combined file.
	if (choice != save_choice::picture && s >= 0) {
		save(items[s], choice == save_choice::both);
		said << "the sound";
	}
	if (said.isEmpty())
		m_status->setText("<b>Nothing here to save that way.</b>");
	else if (!m_status->text().startsWith("<b>"))
		m_status->setText(QString("Saving %1 to %2.")
		                      .arg(said.join(" and "), m_downloads->directory()));
}

void media_dialog::fit_host_column() {
	// **Not on a narrow screen**, where it took the width the names needed
	// and left them cut to "[video] Harbour at d..." -- the holder,
	// 2026-10-22, from the store screenshots taken on a phone. The host is
	// still in each row's tooltip. The same width the window turns its tree
	// into a drawer at, so "narrow" means one thing in this program.
	m_list->setColumnHidden(1, width() < k_narrow_width);
}

void media_dialog::resizeEvent(QResizeEvent *e) {
	QDialog::resizeEvent(e);
	fit_host_column();
	// The buttons' words depend on the width too, and they are built with
	// the rows.
	if ((width() < k_narrow_width) != m_narrow)
		repopulate();
}

void media_dialog::set_page_title(const QString &title) {
	m_page_title = title;
}

void media_dialog::set_lookup_note(const QString &text) {
	m_lookup->setText(text);
}

void media_dialog::set_login_offer(bool on) {
	m_login->setVisible(on);
}

void media_dialog::set_site(const QString &site_host, const QString &node_id,
                            const stream_context &ctx) {
	m_site    = site_host;
	m_node_id = node_id;
	m_ctx     = ctx;
	repopulate();
}

void media_dialog::repopulate() {
	m_list->clear();
	const QList<media_item> items = m_detector->items_for(m_site, QUrl(m_ctx.referer));
	if (m_save)
		m_save->setVisible(media_saving_allowed(m_site, QUrl(), nullptr) &&
		                   std::any_of(items.cbegin(), items.cend(),
		                               [](const media_item &m) { return m.known_media; }));

	// Every row's name is made in one place, `media_row_name`, from its
	// parts; what nothing better names is named for the page.
	auto name_of = [this](const media_item &m, bool folded) {
		return media_row_name(m, m_page_title, folded);
	};

	// **Icons alone on a narrow screen**, where the words took two fifths of
	// the width -- the holder, 2026-10-22. The words stay in the tooltip.
	const bool narrow = width() < k_narrow_width;
	m_narrow = narrow;

	// One row with its two buttons. `text` is what the Name column says,
	// which inside a group is the short name.
	auto add_row = [this, narrow](QTreeWidgetItem *parent, const media_item &item,
	                              const QString &text) {
		auto *row = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(m_list);
		row->setIcon(0, mark_icon(mark_for(item.kind), m_list->palette()));
		row->setText(0, text);
		row->setText(1, item.url.host());
		// Which rows were looked up, for anything that needs to tell them
		// from detection's now that the name no longer carries the title.
		row->setData(0, Qt::UserRole, item.known_media);
		// What the mark means, and where it comes from -- the second also
		// being the Host column's, which a narrow screen does not show.
		row->setToolTip(0, QString("%1 from %2%3").arg(kind_label(item.kind), item.url.host(),
		                                               item.about.isEmpty()
		                                                 ? QString()
		                                                 : QStringLiteral(". ") + item.about));

		// Both actions on every row; the list is already primary-first (sec 11.3).
		auto *cell    = new QWidget(m_list);
		auto *layout  = new QHBoxLayout(cell);
		layout->setContentsMargins(0, 0, 0, 0);
		auto *watch   = new QPushButton(narrow ? "▶" : "▶ Watch", cell);
		auto *save    = new QPushButton(narrow ? "⬇" : "⬇ Download", cell);
		watch->setObjectName("media_watch");
		save->setObjectName("media_download");
		watch->setToolTip("Watch");
		save->setToolTip("Download");
		layout->addWidget(watch);
		layout->addWidget(save);
		QString why_watch, why_save;
		gate(watch, can_watch(item, m_players, &why_watch), why_watch);
		gate(save,  can_fetch(item, m_downloads, &why_save), why_save);
		// **Hidden, not greyed, where saving is against a service's terms**
		// -- YouTube on Android. The holder's ruling, 2026-10-22: deactivate
		// only what is against policy, so the row and its Watch stay, and a
		// button that could never be pressed is not shown at all.
		if (!media_saving_allowed(m_site, item.url, nullptr))
			save->hide();
		// A player that will take it but warn about it stays enabled: a warning
		// is advice, not a refusal, and greying on one would hide a stream that
		// plays perfectly well.
		if (watch->isEnabled() && m_players) {
			const QString warn = m_players->warning_for(item);
			if (!warn.isEmpty())
				watch->setToolTip(warn);
		}
		connect(watch, &QPushButton::clicked, this, [this, item] { this->watch(item); });
		connect(save,  &QPushButton::clicked, this, [this, item] { this->save(item); });
		m_list->setItemWidget(row, 2, cell);
		return row;
	};

	// **A video's sizes, and each size's formats, fold under one row** --
	// the holder, 2026-10-22: YouTube offers every size in five formats,
	// and a flat list of thirty-odd rows read as copies of one thing. The
	// row shown is what Save would fetch for the picture; open it for every
	// size, and open a size for its other formats.
	const int top = media_detector::best_picture(items, k_save_max_height);
	const bool grouped = top >= 0 && !items[top].group.isEmpty();
	QTreeWidgetItem *video = nullptr;
	// **What is not the video folds away once a lookup found the video** --
	// the holder, 2026-10-23, after page sounds and player recordings stood
	// beside it named as if they were it. Under one closed row, "Also on
	// this page"; with no lookup there is nothing to set them apart from,
	// and they stay where they are.
	const bool looked_up = std::any_of(items.cbegin(), items.cend(),
	                                   [](const media_item &m) { return m.known_media; });
	QTreeWidgetItem *also = nullptr;
	auto also_row = [this, &also] {
		if (!also) {
			also = new QTreeWidgetItem(m_list);
			also->setToolTip(0, "Found on the page itself rather than by the lookup: "
			                    "sounds, other files, and what its player is playing.");
		}
		return also;
	};
	QList<int> elsewhere;
	for (int i = 0; i < items.size(); ++i) {
		const media_item &item = items[i];
		if (looked_up && !item.known_media && !item.hint.isEmpty()) {
			elsewhere << i;   // after the video's rows, under one row
			continue;
		}
		if (!grouped || item.group.isEmpty() || !item.has_video) {
			add_row(nullptr, item, name_of(item, false));
			continue;
		}
		if (video)
			continue;   // the whole group is built once, where it first appears
		// **The video's row is named for the video**: its title, then the
		// version it plays. The sizes under it, and their formats, drop the
		// title, which this row says.
		video = add_row(nullptr, items[top], name_of(items[top], false));
		// The sizes, largest first, each led by its chosen format.
		QList<int> lead_rows;
		for (int j = 0; j < items.size(); ++j)
			if (items[j].group_lead && !items[j].group.isEmpty())
				lead_rows << j;
		std::stable_sort(lead_rows.begin(), lead_rows.end(), [&](int x, int y) {
			return items[x].height > items[y].height;
		});
		for (int j : lead_rows) {
			QTreeWidgetItem *size = add_row(video, items[j], name_of(items[j], true));
			for (int k = 0; k < items.size(); ++k)
				if (k != j && items[k].group == items[j].group && !items[k].group_lead)
					add_row(size, items[k], name_of(items[k], true));
		}
	}
	for (int i : elsewhere)
		add_row(also_row(), items[i], name_of(items[i], false));
	// What the tap can see but no URL can name (sec 11.6). These rows are not
	// streams anyone can fetch -- the bytes exist only inside the player -- so
	// the one thing offered is to record them.
	const QList<mse_stream> playing = m_tap ? m_tap->streams_for(m_site)
	                                        : QList<mse_stream>{};
	for (const mse_stream &s : playing) {
		if (s.bytes <= 0)
			continue;
		// Capture is all a playing row offers, so where saving is against a
		// service's terms the row is left out rather than shown with nothing
		// that can be done with it.
		if (!media_saving_allowed(m_site, QUrl(), nullptr))
			continue;
		auto *row = looked_up ? new QTreeWidgetItem(also_row()) : new QTreeWidgetItem(m_list);
		row->setIcon(0, mark_icon(row_mark::playing, m_list->palette()));
		// Named for what it is -- the page's own player, and what it plays
		// -- since "playing in the page" under the video's title read as
		// two more copies of the video.
		media_item playing_row;
		playing_row.title   = QStringLiteral("the page's player");
		playing_row.variant = (s.mime.startsWith(QLatin1String("audio")) ? QStringLiteral("audio")
		                                                                 : QStringLiteral("video")) +
		                      QStringLiteral(" · ") + QLocale().formattedDataSize(s.bytes) +
		                      QStringLiteral(" so far");
		row->setText(0, media_row_name(playing_row, m_page_title, false));
		row->setText(1, m_site);
		row->setToolTip(0, QString("Playing in the page as %1, with no address to fetch: "
		                           "it can only be recorded.").arg(s.mime));

		auto *cell   = new QWidget(m_list);
		auto *layout = new QHBoxLayout(cell);
		layout->setContentsMargins(0, 0, 0, 0);
		auto *rec = new QPushButton(narrow ? "⏺" : "⏺ Record", cell);
		rec->setToolTip("Record what the player is fed. The page reloads first, "
		                 "so the recording starts from the beginning.");
		layout->addWidget(rec);
		connect(rec, &QPushButton::clicked, this, [this] {
			emit capture_requested();
			accept();
		});
		m_list->setItemWidget(row, 2, cell);
	}

	if (also)
		also->setText(0, QString("Also on this page (%1)").arg(also->childCount()));
	m_list->setRootIsDecorated(video != nullptr || also != nullptr);

	// Host and the button cell take the width they need; Name is the
	// filling column and absorbs whatever is left.
	//
	// **Host was the one column nobody sized**, so it kept a default width and
	// elided `hls.cdnvideo11...` while Name had several hundred pixels to
	// spare. Which host served a stream is exactly the thing somebody is
	// looking at this dialog to find out -- a media host is not the page's
	// host, and that difference is the whole point of the column.
	//
	// Sized to contents rather than stretched, because a host is bounded in a
	// way a name is not: it is a domain, and the longest one here is shorter
	// than most of the names beside it.
	m_list->resizeColumnToContents(1);
	m_list->resizeColumnToContents(2);
	fit_host_column();

	if (!items.isEmpty()) {
		// **Counts the rows, not `items`.** `playing` adds rows of its own
		// below these, so counting `items` announced "1 item" over a list of
		// three -- a number that disagrees with what is on screen is worse
		// than no number, because the reader has to work out which is lying.
		const int rows = m_list->topLevelItemCount();
		m_status->setText(QString("%1 item%2. The first row is the stream this "
		                          "page looks to be playing.")
		                      .arg(rows).arg(rows == 1 ? "" : "s"));
	} else if (!playing.isEmpty()) {
		// The badge said this page is playing; the list must not then look
		// empty, which is how it read before these rows existed.
		m_status->setText("This page is playing video, but no stream URL could "
		                  "be found — the address is hidden, or the bytes never "
		                  "travel as one. The lookup reads the page's scripts; "
		                  "Capture records it as it plays.");
	} else {
		// Said once, in the space it is about. The status line stays empty
		// here rather than repeating it two inches lower.
		m_empty->set_text("Nothing detected yet.\n\nMany sites only request "
		                   "the manifest when their player starts, so try "
		                   "pressing play first.");
		m_status->clear();
	}
}

void media_dialog::watch_best() {
	const QList<media_item> items = m_detector->items_for(m_site, QUrl(m_ctx.referer));
	QList<media_item> looked_up;
	for (const media_item &m : items)
		if (m.known_media)
			looked_up << m;
	const int at = media_detector::best_picture(looked_up, k_save_max_height);
	const media_item best = at >= 0 ? looked_up.at(at) : m_detector->primary_for(m_site, QUrl(m_ctx.referer));
	if (!best.url.isValid()) {
		m_status->setText(tr("Nothing to watch has been found on this page. A player that is not started yet has "
		                     "often asked for nothing: start it, then try again."));
		return;
	}
	QString why;
	if (!can_watch(best, m_players, &why)) {
		m_status->setText("<b>" + why.toHtmlEscaped() + "</b>");
		return;
	}
	watch(best);
}

void media_dialog::watch(const media_item &item) {
	// A player that cannot take a manifest gets an assembled progressive file
	// instead -- "the app compensates in the proxy for what the player lacks".
	//
	// **DASH comes here too now.** The assembler converts an MPD into the same
	// segment list it walks for HLS, so the routing question is the player's
	// capability rather than the manifest's grammar. Where an MPD carries its
	// audio separately the assembly refuses and says so, which reaches the
	// person through the same status line as any other assembly failure --
	// later than a warning would, and precise, where a warning at this point
	// could only guess because nothing has fetched the manifest yet.
	//
	// **And while downloads have a route, whatever the player can do.** The
	// proxy passes a manifest on verbatim, so a player reading one fetches the
	// segments for itself, outside the route; assembling is what keeps them in.
	if (is_assemblable(item) &&
	    (!m_players->selected_handles_streams() || download_route::shared().bound())) {
		if (m_assembly)
			m_assembly->watch(item, m_ctx);
		else
			m_status->setText("<b>Nothing can assemble this stream.</b>");
		return;
	}

	const QString warn = m_players->warning_for(item);
	// Hand the player a localhost URL when the proxy is up, so the CDN sees
	// the page's own context rather than a naked request (sec 11.3).
	//
	// **This said cookies were never filled, and they are.** `page_context`
	// observed the engine's store from the commit that added the jar, and the
	// sentence here went on describing the gap that change closed -- with its
	// own replacement stacked directly beneath it, which is how a reader ends up
	// believing the older of two adjacent comments.
	//
	// The page's own context, overlaid with anything this particular stream
	// asked for. A learned extractor names the headers its CDN checks, and they
	// are useless if they stop here -- so a `Cookie` it named wins over what the
	// jar would say about the stream's host.
	stream_context ctx = m_ctx;
	for (auto it = item.headers.cbegin(); it != item.headers.cend(); ++it) {
		const QString k = it.key().toLower();
		if (k == "referer" || k == "referrer") ctx.referer    = it.value();
		else if (k == "user-agent")            ctx.user_agent = it.value();
		else if (k == "cookie")                ctx.cookies    = it.value();
		else                                   ctx.extra.insert(it.key(), it.value());
	}
	// **Refused here, where a raw address would otherwise go to the player**,
	// which fetches for itself and knows nothing of the route. Through the
	// proxy is the only way a player's bytes can follow it.
	QString route_fault;
	if (!download_route::shared().ready(&route_fault)) {
		m_status->setText("<b>" + route_fault.toHtmlEscaped() + "</b>");
		return;
	}
	const QUrl via = m_proxy ? m_proxy->publish(item.url, ctx, item.chunk_size) : QUrl();
	if (!via.isValid() && download_route::shared().bound()) {
		m_status->setText(QStringLiteral("<b>The local proxy is not running, so a "
		                                 "player would fetch this outside the "
		                                 "connection downloads are set to use. "
		                                 "Nothing was opened.</b>"));
		return;
	}
	// The sound beside a picture-only stream, through the proxy the same way:
	// it comes from the same answer and the same CDN.
	const QUrl via_audio = (m_proxy && !item.audio.isEmpty())
	                         ? m_proxy->publish(item.audio, ctx, item.audio_chunk_size) : QUrl();
	// **A set's tracklist, as chapters in the player**, as a saved file has
	// them. One file, overwritten each time: the player reads it as it starts,
	// so it is needed for a moment, and one name cannot accumulate.
	QString chapters_file;
	if (!item.chapters.isEmpty() &&
	    player_launcher::takes_chapters(m_players->selected())) {
		const QString dir =
		  data_dirs::cache();
		QDir().mkpath(dir);
		QFile f(QDir(dir).filePath("watch-chapters.txt"));
		if (f.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
		    f.write(item.chapters.toUtf8()) >= 0 && f.flush())
			chapters_file = f.fileName();
	}
	QString error;
	if (!m_players->play(item, &error, via, via_audio, chapters_file)) {
		m_status->setText("<b>" + error.toHtmlEscaped() + "</b>");
		return;
	}
	m_status->setText(warn.isEmpty()
	                      ? QString("Opened in %1%2.").arg(m_players->selected(),
	                            via.isValid() ? " via the local proxy" : "")
	                      : "<b>Warning:</b> " + warn.toHtmlEscaped());
}

void media_dialog::save(const media_item &item, bool separate) {
	QString refused;
	if (!media_saving_allowed(m_site, item.url, &refused)) {
		m_status->setText("<b>" + refused.toHtmlEscaped() + "</b>");
		return;
	}
	// HLS and DASH are saveable: fetch the segments and concatenate them
	// (sec 11.2). Same engine, same refusal for an MPD whose audio is separate.
	if (is_assemblable(item)) {
		if (m_assembly) {
			// Named for what it is (`stream_save_name`): the page's title
			// where the playlist is only `index.m3u8`.
			media_item named = item;
			if (named.file_name.isEmpty())
				named.file_name = stream_save_name(item, m_page_title) + ".ts";
			m_assembly->save(named, m_ctx);
		}
		else
			m_status->setText("<b>Nothing can assemble this stream.</b>");
		return;
	}

	QString error;
	// A picture-only stream with a sound to pair: both fetched and combined,
	// because either alone is half of what the person asked to save.
	const bool pair = item.has_video && !item.has_audio && !item.audio.isEmpty();
	const download_manager::pair_names names = download_manager::names_for_pair(
	    item.file_name.isEmpty() ? QFileInfo(item.url.path()).fileName()
	                             : item.file_name,
	    item.audio_file_name.isEmpty() ? QFileInfo(item.audio.path()).fileName()
	                                   : item.audio_file_name);
	const download_hints hints{ item.known_media, item.chunk_size, item.chapters,
	                            separate, item.sheet, item.page };
	// The sound half of a pair carries no chapters and no sheet: the
	// picture's file holds them.
	const download_hints sound_hints{ item.known_media, item.audio_chunk_size, {},
	                                  separate, {}, item.page };
	// A learned stream carries the headers its CDN checks; without them the
	// download is refused where Watch would have succeeded.
	const int id = pair
	  ? m_downloads->enqueue_pair(item.url, item.audio, m_node_id, &error,
	                              item.headers, names.picture, names.sound,
	                              names.combined, hints, sound_hints)
	  : m_downloads->enqueue(item.url, m_node_id, &error, item.headers,
	                         item.file_name, hints);
	// **A mix saved before this was built**, or before its files were wanted:
	// the file is refused as already saved, and its tracklist need not be.
#ifndef Q_OS_ANDROID
	if (!id && !item.sheet.isEmpty()) {
		const QString saved = QDir(m_downloads->directory())
		                        .filePath(pair ? names.combined : item.file_name);
		QString wrote;
		if (QFile::exists(saved) &&
		    media_sheet::from_json(item.sheet).write_beside(saved, &wrote))
			error += QStringLiteral(" Its tracklist files are beside it.");
		// **And into it**: a mix saved before files carried their chapters
		// and tags gets them now, the way a new save would.
		if (QFile::exists(saved) && !item.chapters.isEmpty()) {
			error += QStringLiteral(" Writing its tracklist and title into it…");
			QPointer<QLabel> status = m_status;
			const QString before = error;
			m_downloads->describe_existing(saved, item.chapters,
			                               [status, before](bool, const QString &said) {
				if (status)
					status->setText("<b>" + (QString(before).replace(
					    QStringLiteral(" Writing its tracklist and title into it…"),
					    QStringLiteral(" ")) + said).toHtmlEscaped() + "</b>");
			});
		}
	}
#endif
	// Where it lands, as the user will actually find it.
	//
	// On Android naming the directory is worse than useless: Qt downloads into
	// app-private storage, whose path is long, unopenable by any file manager,
	// and not where the finished file ends up anyway -- it is copied into the
	// shared Downloads collection when it completes (sec 19).
#ifdef Q_OS_ANDROID
	const QString where = QStringLiteral("Queued. It will appear in Downloads "
	                                      "when it finishes.");
#else
	const QString where =
	  QString("Queued download to %1.").arg(m_downloads->directory());
#endif
	m_status->setText(id ? where : "<b>" + error.toHtmlEscaped() + "</b>");
}
