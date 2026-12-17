#include "downloads_dialog.h"
#include "download_route.h"

#include "download_manager.h"
#include "empty_state.h"
#include "flow_layout.h"
#include "local_proxy.h"
#include "media_detector.h"
#include "player_launcher.h"

#include <QApplication>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QMessageBox>
#include <QFont>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QEvent>
#include <QPainter>
#include <QPushButton>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QScopedValueRollback>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace {

enum column { col_name = 0, col_source, col_progress, col_size, col_status };

// Percent for the bar, and the text drawn over it.
constexpr int role_percent = Qt::UserRole + 1;
constexpr int role_job_id  = Qt::UserRole + 2;
constexpr int role_file    = Qt::UserRole + 3;   // on a file's row, its path in the job

QString human_bytes(qint64 n) {
	if (n < 0)
		return "—";
	static const char *unit[] = { "B", "KiB", "MiB", "GiB", "TiB" };
	double v = double(n);
	int u = 0;
	while (v >= 1024.0 && u < 4) {
		v /= 1024.0;
		++u;
	}
	return QString::number(v, 'f', u == 0 ? 0 : 1) + " " + unit[u];
}

QString state_label(download_state s) {
	switch (s) {
		case download_state::queued:    return "Queued";
		case download_state::resolving: return "Starting";
		case download_state::running:   return "Downloading";
		case download_state::paused:    return "Paused";
		case download_state::seeding:   return "Complete — seeding";
		case download_state::done:      return "Complete";
		case download_state::failed:    return "Failed";
		case download_state::cancelled: return "Cancelled";
	}
	return QString();
}

QString content_type_for(const QString &path) {
	static const QHash<QString, QString> by_ext = {
		{"mp4", "video/mp4"},   {"m4v", "video/mp4"},   {"mkv", "video/x-matroska"},
		{"webm", "video/webm"}, {"avi", "video/x-msvideo"}, {"mov", "video/quicktime"},
		{"ts", "video/mp2t"},   {"mpg", "video/mpeg"},  {"mpeg", "video/mpeg"},
		{"mp3", "audio/mpeg"},  {"m4a", "audio/mp4"},   {"flac", "audio/flac"},
		{"ogg", "audio/ogg"},   {"opus", "audio/opus"}, {"wav", "audio/wav"},
	};
	return by_ext.value(QFileInfo(path).suffix().toLower(),
	                     "application/octet-stream");
}

// Draws a real progress bar in the progress column. A downloads list without
// one is legible but wrong-feeling, and this is the cheapest way to get the
// platform's own bar rather than an approximation of it.
class progress_delegate : public QStyledItemDelegate {
public:
	using QStyledItemDelegate::QStyledItemDelegate;

	// Rows must be tall enough for the bar's centred text; at the default
	// height it is clipped top and bottom and reads as a rendering fault.
	QSize sizeHint(const QStyleOptionViewItem &option,
	                const QModelIndex &index) const override {
		QSize s = QStyledItemDelegate::sizeHint(option, index);
		s.setHeight(qMax(s.height(), 22));
		return s;
	}

	void paint(QPainter *painter, const QStyleOptionViewItem &option,
	            const QModelIndex &index) const override {
		const QVariant pct = index.data(role_percent);
		if (!pct.isValid()) {
			QStyledItemDelegate::paint(painter, option, index);
			return;
		}
		QStyleOptionProgressBar bar;
		// Inherit palette, layout direction and font metrics from the item
		// rather than leaving them defaulted, then take the state over.
		static_cast<QStyleOption &>(bar) = option;
		// State_Horizontal is not decoration: Qt styles read it to decide the
		// bar's *orientation*. Without it the bar is drawn vertical, and in a
		// row-shaped rect that shows up as a fill creeping bottom-to-top
		// across the full width instead of left-to-right.
		bar.state            = QStyle::State_Enabled | QStyle::State_Horizontal;
		bar.rect             = option.rect.adjusted(2, 1, -2, -1);
		bar.minimum          = 0;
		bar.maximum          = 100;
		bar.progress         = pct.toInt();
		// The label is drawn by hand rather than by the style. Several styles
		// lay their own text out inside the groove's contents rect, which at
		// row height clips the digits top and bottom and reads as a rendering
		// fault; drawing it over the finished bar is exact.
		bar.textVisible      = false;
		// An indeterminate job -- a magnet with no metadata yet -- has no
		// meaningful percentage. Qt draws min == max == 0 as a busy bar, which
		// is exactly the honest thing to show.
		if (pct.toInt() < 0) {
			bar.minimum = bar.maximum = 0;
			bar.progress = 0;
		}
		QApplication::style()->drawControl(QStyle::CE_ProgressBar, &bar, painter);

		const QString label = index.data(Qt::DisplayRole).toString();
		if (!label.isEmpty()) {
			painter->save();
			painter->setPen(option.palette.color(QPalette::Active, QPalette::Text));
			painter->drawText(option.rect, Qt::AlignCenter, label);
			painter->restore();
		}
	}
};

}  // namespace

downloads_dialog::downloads_dialog(download_manager *downloads,
                                    player_launcher *players, local_proxy *proxy,
                                    QWidget *parent)
  : QDialog(parent), m_downloads(downloads), m_players(players), m_proxy(proxy) {
	setWindowTitle("Downloads");
	// Sized in text rather than pixels, for the same reason: about a hundred
	// characters across and twenty-five rows deep, which is what 880x460 was
	// at this machine's font and is what it stays at anybody else's.
	{
		const QFontMetrics fm = fontMetrics();
		resize(fm.averageCharWidth() * 100, fm.height() * 25);
	}
	// A downloads window is something you leave open beside the browser.
	setModal(false);
	setWindowFlag(Qt::Window);

	auto *outer = new QVBoxLayout(this);

	m_list = new QTreeWidget(this);
	m_list->setColumnCount(5);
	m_list->setHeaderLabels({"Name", "Source", "Progress", "Size", "Status"});
	m_list->setRootIsDecorated(true);
	m_list->setUniformRowHeights(false);
	m_list->setAlternatingRowColors(true);
	m_list->setSelectionBehavior(QAbstractItemView::SelectRows);

	// A file's box, ticked or not by the person: `refresh` sets them with
	// this held off.
	connect(m_list, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem *item, int column) {
		if (m_refreshing || column != col_name || !item->parent())
			return;
		const QString file = item->data(col_name, role_file).toString();
		const int id = item->parent()->data(0, role_job_id).toInt();
		if (file.isEmpty())
			return;
		const bool on = item->checkState(col_name) == Qt::Checked;
		// Queued: it redraws the rows this is being told of.
		QMetaObject::invokeMethod(this, [this, id, file, on] {
			if (!m_downloads->want_file(id, file, on))
				refresh();   // the box goes back to what is so
		}, Qt::QueuedConnection);
	});
	m_empty = new empty_state(m_list, this);
	m_empty->set_text("No downloads yet.\n\nAnything you save, or hand to the "
	                   "player, appears here.");
	// **Every divider drags, and the widths start from the font.**
	//
	// Reported from use: the window "doesn't scale to text size and doesn't
	// allow the user to adjust the field width". Both were true and they are
	// separate faults. Measured before this: `any column draggable: no` --
	// not one section was `Interactive`, and Qt moves a divider only for
	// sections that are. Name was `Stretch`, three were `ResizeToContents`
	// and Progress was `Fixed` at 170 px, so the table decided its own
	// widths and refused every attempt to change them.
	//
	// `Interactive` for all of them, with the last section taking the slack
	// so the table still fills the window -- that keeps the fill that
	// `Stretch` was there for without freezing the column it was on.
	QHeaderView *const head = m_list->header();
	head->setSectionResizeMode(QHeaderView::Interactive);
	head->setStretchLastSection(true);
	// Source and Size must never be elided: a truncated "public" transfer
	// marker -- the arrow glyph and the word together --
	// defeats the entire point of showing it, and a truncated size is noise.
	// **Starting widths in the units the contents are measured in.** 170 px
	// of Progress is 170 px of a bar whose text grows with the font, and a
	// window sized in pixels shows less of itself the larger somebody's text
	// is -- the same fault the settings lists had, where five rows became two
	// at double size.
	//
	// Each is the width of what that column actually holds, so the
	// proportions at the default font are what they were and every one of
	// them grows together afterwards.
	const QFontMetrics fm = m_list->fontMetrics();
	// **Name is the column somebody reads**, and it had been getting the
	// leftover width through `Stretch`. A short representative string gave it
	// 176 px where it used to sit at 260, so it is measured against a name of
	// the length these actually run to -- the point is to keep the look this
	// dialog had while making every divider movable.
	head->resizeSection(
	  col_name,
	  fm.horizontalAdvance("A film with a reasonably long file name.mkv"));
	head->resizeSection(col_source, fm.horizontalAdvance("bittorrent  "));
	head->resizeSection(col_progress, fm.horizontalAdvance("100%") * 4);
	head->resizeSection(col_size, fm.horizontalAdvance("1023.4 MB  "));
	// Recorded while they are still what the font asked for. `sectionSize`
	// cannot be read back later: `setStretchLastSection` makes the last
	// column elastic, so the live sizes always add up to about the viewport
	// and say nothing about what the columns actually want.
	for (int c = 0; c < m_list->columnCount(); ++c) {
		m_natural[c]    = head->sectionSize(c);
		m_natural_total += m_natural[c];
	}
	m_list->setItemDelegateForColumn(col_progress, new progress_delegate(this));
	connect(m_list, &QTreeWidget::itemSelectionChanged,
	         this, &downloads_dialog::update_buttons);
	outer->addWidget(m_list, 1);

	m_note = new QLabel(this);
	m_note->setWordWrap(true);
	m_note->setVisible(false);
	outer->addWidget(m_note);

	// A separate label for what a button press just did. Sharing one with the
	// standing note above does not work: refresh() rewrites that every 200 ms,
	// so anything an action wrote there was erased before it could be read --
	// pressing Watch appeared to do nothing at all.
	m_action = new QLabel(this);
	m_action->setWordWrap(true);
	m_action->setVisible(false);
	outer->addWidget(m_action);

	// **Five actions that wrap, and Close on its own line.** They were one
	// `QHBoxLayout` with a stretch between the two groups, which has a single
	// strategy when the space runs short: squeeze every child equally. At 360
	// logical pixels that gave six buttons 51 pixels each against an 80-pixel
	// label, so "Open Folder" was on screen reading "pen Folde" -- inside the
	// dialog, which is why a check that asked only about position passed it,
	// and unusable.
	//
	// `flow_layout` has no notion of a stretch, so Close could not stay on the
	// same line and keep its right edge. Two rows is the honest arrangement
	// rather than a workaround: the five are things to do to the selected
	// download, Close is leaving, and separating them says so. On a desktop the
	// five still sit in one line exactly as before.
	auto *row = new flow_layout;
	m_pause  = new QPushButton("&Pause", this);
	m_resume = new QPushButton("&Resume", this);
	m_cancel = new QPushButton("&Cancel", this);
	m_folder = new QPushButton("Open &Folder", this);
	m_watch  = new QPushButton("&Watch", this);
	m_watch->setToolTip("Play this while it is still downloading");
	m_page   = new QPushButton(tr("Open &Page"), this);
	m_page->setToolTip(tr("Open the page this download was found on, where one "
	                      "whose address has expired can be fetched again"));
	m_remove = new QPushButton("Re&move", this);
	m_remove->setToolTip("Remove a finished, failed or cancelled download from "
	                      "this list");
	for (QPushButton *b : { m_watch, m_pause, m_resume, m_cancel, m_folder,
	                         m_page, m_remove }) {
		b->setEnabled(false);
		row->addWidget(b);
	}
	// Not in the group above: Remove acts on the selected row and so is
	// dead without one, but Clear Finished acts on the whole list, so its
	// state follows whether any finished download exists rather than the
	// selection. update_buttons() sets it.
	m_clear = new QPushButton("C&lear Finished", this);
	m_clear->setToolTip("Remove every finished, failed or cancelled download "
	                     "from this list at once");
	m_clear->setEnabled(false);
	row->addWidget(m_clear);
	outer->addLayout(row);

	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
	connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::hide);
	outer->addWidget(buttons);

	connect(m_pause,  &QPushButton::clicked, this, &downloads_dialog::act_pause);
	connect(m_resume, &QPushButton::clicked, this, &downloads_dialog::act_resume);
	connect(m_cancel, &QPushButton::clicked, this, &downloads_dialog::act_cancel);
	connect(m_folder, &QPushButton::clicked, this, &downloads_dialog::act_open_folder);
	connect(m_page,   &QPushButton::clicked, this, &downloads_dialog::act_open_page);
	connect(m_watch,  &QPushButton::clicked, this, &downloads_dialog::act_watch);
	connect(m_remove, &QPushButton::clicked, this, &downloads_dialog::act_remove);
	connect(m_clear,  &QPushButton::clicked, this,
	         &downloads_dialog::act_clear_finished);

	// changed() fires on every chunk of every transfer. Repainting the tree at
	// that rate is pure waste, so bursts are collapsed into one refresh.
	m_coalesce = new QTimer(this);
	m_coalesce->setSingleShot(true);
	m_coalesce->setInterval(200);
	connect(m_coalesce, &QTimer::timeout, this, &downloads_dialog::refresh);
	connect(m_downloads, &download_manager::changed,
	         this, &downloads_dialog::schedule_refresh);

	refresh();
}

void downloads_dialog::schedule_refresh() {
	if (!m_coalesce->isActive())
		m_coalesce->start();
}

// **Measured on the handset, and the arithmetic decided this rather than
// taste.** On the Fold's cover screen the viewport is 336 logical px and the
// five columns want 489: Name 140, Source 59, Progress 124, Size 66, Status
// 100. The four that are not Name come to 349 on their own, so no amount of
// narrowing Name fits five columns there -- two attempts at that failed, the
// second of them also silently shrinking Name on a desktop, because
// `setStretchLastSection` makes the live sizes useless for the sum.
//
// What was actually wrong on the device is that Size and Status sat past the
// right edge and nothing could reach them: a drag in the viewport is a
// rubber-band selection, not a pan, and dragging the horizontal scrollbar's
// thumb moved nothing. Both were tried and the header positions were
// identical afterwards.
//
// So Source and Size go, and Name, Progress and Status stay -- what the row
// is, how far along, and whether it failed. The copyright holder chose which
// two.
//
// The threshold is the font's own answer rather than a number: hide when all
// five cannot fit, which moves with the text size exactly as the widths do.
// Compared against the recorded naturals, never the live sizes, so the
// decision cannot oscillate as hiding changes what fits.
void downloads_dialog::fit_columns() {
	QHeaderView *const head = m_list->header();
	const int viewport = m_list->viewport()->width();
	if (viewport <= 0 || m_natural_total <= 0)
		return;

	// **Re-decided every time, not latched.** The first version returned
	// early when the verdict had not changed, and an early `resizeEvent` --
	// fired before the layout gives the viewport its real width -- latched
	// "cramped" on a desktop dialog that then never re-evaluated. Comparing
	// against a recorded constant makes repeating the whole decision free of
	// hysteresis, so there is nothing to gain by short-circuiting it.
	const bool cramped = m_natural_total > viewport;
	if (cramped != m_cramped) {
		m_cramped = cramped;
		m_list->setColumnHidden(col_source, cramped);
		m_list->setColumnHidden(col_size, cramped);
	}

	// A progress bar does not need four times the width of "100%" on a
	// phone; it is a bar, and the number inside it is the same either way.
	const QFontMetrics fm = m_list->fontMetrics();
	head->resizeSection(col_progress,
	                     cramped ? fm.horizontalAdvance("100%") * 2
	                             : m_natural[col_progress]);
	if (!cramped) {
		// Re-applied on the way back: a column that was hidden does not
		// necessarily remember the width it had.
		head->resizeSection(col_source, m_natural[col_source]);
		head->resizeSection(col_size, m_natural[col_size]);
	}

	// And the name column takes whatever is left, between a floor and what
	// the font asked for. Computed from the naturals rather than decremented
	// from the current width, so it gives the space back when the window
	// grows -- an earlier attempt only ever subtracted, and left Name at its
	// floor on a 1400 px desktop.
	int others = 0;
	for (int c = 0; c < m_list->columnCount(); ++c) {
		if (c == col_name || m_list->isColumnHidden(c))
			continue;
		others += (c == col_progress) ? head->sectionSize(c) : m_natural[c];
	}
	const int floor_px = fm.horizontalAdvance("a long enough name.mkv");
	head->resizeSection(
	  col_name, qBound(floor_px, viewport - others, m_natural[col_name]));
}

void downloads_dialog::showEvent(QShowEvent *event) {
	QDialog::showEvent(event);
	// The geometry a resize reports during construction is not the one the
	// dialog ends up with, so decide again once it is actually on screen.
	fit_columns();
}

void downloads_dialog::resizeEvent(QResizeEvent *event) {
	QDialog::resizeEvent(event);
	fit_columns();
}

void downloads_dialog::refresh() {
	const QScopedValueRollback<bool> held(m_refreshing, true);
	bool any_public = false;

	for (const download_job &j : m_downloads->jobs()) {
		QTreeWidgetItem *row = m_rows.value(j.id, nullptr);
		if (!row) {
			row = new QTreeWidgetItem(m_list);
			row->setData(0, role_job_id, j.id);
			m_rows.insert(j.id, row);
		}

		// Before a source knows a filename, the name the job was given --
		// the title a lookup worked out -- and only without one the address
		// itself, which must then be the *whole* address, since stripping the
		// query off a magnet link leaves the useless string "magnet:".
		// Elision is the view's job, not ours.
		//
		// **The given name used to be skipped**, so a download Find Media had
		// named from the video's title showed its CDN address until the file
		// was written, and for ever if it never was. The holder, 2026-10-23.
		const QString name = !j.path.isEmpty()      ? QFileInfo(j.path).fileName()
		                   : !j.file_name.isEmpty() ? j.file_name
		                                            : j.url.toString();
		row->setText(col_name, name);
		// The page it was found on first: the address of a stream is a CDN's
		// and expires, and the page is how it is found again.
		row->setToolTip(col_name, j.page.isEmpty()
		                              ? j.url.toString()
		                              : tr("From %1\n%2").arg(j.page.toString(), j.url.toString()));

		// Source label comes from the source itself, never from a test on the
		// URL -- the seam's rule (sec 11.4) applies to the UI as much as the model.
		download_source *src = m_downloads->source_by_id(j.source_id);
		QString source_text = src ? src->display_name() : j.source_id;
		if (j.public_participation) {
			any_public = true;
			// The visible difference the sec 11.4 decision requires. It is on the
			// row, not in a one-time dialog, because the transfer keeps
			// announcing for as long as it exists.
			source_text += "  ⇅ public";
			row->setForeground(col_source, QBrush(QColor(0xb0, 0x60, 0x00)));
			row->setToolTip(col_source,
			                 src ? src->capabilities().participation_note
			                     : QString("Your address is visible to others."));
		}
		row->setText(col_source, source_text);

		// A job with no known total draws a busy bar, which says "working".
		// That is right for a magnet resolving metadata and wrong for one that
		// has failed or been cancelled -- an animation on a dead transfer reads
		// as activity that is not happening.
		int pct;
		if (j.total > 0)
			pct = int((100 * j.received) / j.total);
		else if (j.complete())
			pct = 100;
		else if (j.terminal())
			pct = 0;      // stopped, and nothing is known about how far it got
		else
			pct = -1;     // genuinely indeterminate, and genuinely still going
		row->setData(col_progress, role_percent, pct);
		row->setText(col_progress,
		              pct < 0 ? QString("…")
		                      : (j.terminal() && !j.complete() && j.total <= 0)
		                            ? QString("—")
		                            : QString::number(pct) + "%");

		row->setText(col_size, j.total > 0
		                            ? human_bytes(j.received) + " / " + human_bytes(j.total)
		                            : human_bytes(j.received));

		QString status = state_label(j.status);
		if (j.status == download_state::failed && !j.error.isEmpty())
			status += " — " + j.error;
		else if (!j.detail.isEmpty())
			status += " — " + j.detail;
		row->setText(col_status, status);
		row->setToolTip(col_status,
		                 download_tab_tooltip(j.node_id,
		                                       m_tab_namer ? m_tab_namer(j.node_id)
		                                                   : QString()));

		// Multi-file jobs list their files as children, once the file list is
		// known -- for a magnet that is only after metadata arrives.
		if (!j.files.isEmpty() && row->childCount() != j.files.size()) {
			while (row->childCount())
				delete row->takeChild(0);
			QString chosen;
			const bool any = find_playable(j, &chosen);
			for (const download_file &f : j.files) {
				auto *kid = new QTreeWidgetItem(row);
				kid->setText(col_name, f.path);
				kid->setData(col_name, role_file, f.path);
				kid->setText(col_size, human_bytes(f.size));
				// Mark the one Watch would play, so the choice is visible
				// rather than something the user has to infer.
				if (any && f.path == chosen) {
					kid->setText(col_status, "would be played");
					QFont bold = kid->font(col_name);
					bold.setBold(true);
					kid->setFont(col_name, bold);
				}
			}
		}
		// **Ticked is fetched** (project.md #torrent-files), and can be
		// changed while the job is under way.
		const download_source *from = m_downloads->source_by_id(j.source_id);
		const bool choose = from && from->capabilities().chooses_files && !j.terminal() && j.files.size() > 1;
		for (int i = 0; i < row->childCount() && i < j.files.size(); ++i) {
			QTreeWidgetItem *kid = row->child(i);
			const download_file &f = j.files.at(i);
			const Qt::ItemFlags plain = kid->flags() & ~Qt::ItemIsUserCheckable;
			kid->setFlags(choose ? plain | Qt::ItemIsUserCheckable : plain);
			if (choose || !f.wanted)
				kid->setCheckState(col_name, f.wanted ? Qt::Checked : Qt::Unchecked);
			if (!f.wanted)
				kid->setText(col_status, tr("not fetched"));
			else if (kid->text(col_status) == tr("not fetched"))
				kid->setText(col_status, QString());
		}
	}

	// With nothing current the action buttons are all dead, which reads as a
	// broken window rather than an empty selection.
	if (!m_list->currentItem() && m_list->topLevelItemCount())
		m_list->setCurrentItem(m_list->topLevelItem(0));

	m_note->setVisible(any_public);
	const QString route = download_route::shared().interface_name();
	if (any_public)
		m_note->setText(route.isEmpty()
		  ? QStringLiteral(
		      "<b>⇅ public</b> — those transfers announce your IP address to "
		      "other people and are not private. Hydra does not tunnel them; use "
		      "a system-level VPN or proxy if you need that, and choose it under "
		      "Settings ▸ Downloads.")
		  : QString("<b>⇅ public</b> — those transfers announce the address of "
		            "%1 to other people, and are not private.").arg(route));

	update_buttons();
}

int downloads_dialog::selected_job() const {
	QTreeWidgetItem *item = m_list->currentItem();
	if (!item)
		return 0;
	// A child row is a file inside a job; the job is its parent.
	if (item->parent())
		item = item->parent();
	return item->data(0, role_job_id).toInt();
}

void downloads_dialog::update_buttons() {
	const int id = selected_job();
	const download_job *job = nullptr;
	for (const download_job &j : m_downloads->jobs())
		if (j.id == id)
			job = &j;

	// List-based, not selection-based: Clear Finished is live whenever any
	// finished download exists, so it is set here before the no-selection
	// return that deadens the per-job buttons below.
	if (m_clear) {
		bool any_terminal = false;
		for (const download_job &j : m_downloads->jobs())
			if (j.terminal()) { any_terminal = true; break; }
		m_clear->setEnabled(any_terminal);
	}

	if (!job) {
		for (QPushButton *b : { m_watch, m_pause, m_resume, m_cancel, m_folder,
		                         m_page, m_remove })
			b->setEnabled(false);
		return;
	}

	download_source *src = m_downloads->source_by_id(job->source_id);
	// **`pausable`, not `resumable`.** The latter is about surviving a
	// restart, and gating on it offered Pause for every direct download --
	// where pressing it called an empty virtual and changed nothing.
	const bool pausable = src && src->capabilities().pausable;

	m_pause->setEnabled(pausable && !job->terminal() &&
	                     job->status != download_state::paused);
	m_resume->setEnabled(pausable && job->status == download_state::paused);
	// Cancel covers a seeding job too: it is complete but still working, and
	// stopping it is exactly what a user would expect Cancel to do there.
	m_cancel->setEnabled(!job->terminal());
	m_folder->setEnabled(!job->path.isEmpty());
	m_page->setEnabled(job->page.isValid() && !job->page.isEmpty());
	// Removable once it has stopped -- done, failed or cancelled.
	m_remove->setEnabled(job->terminal());

	// Watch is offered when the source says a partial file is usable and the
	// job contains something worth playing. Whether that is a torrent or an
	// ordinary download is not asked and does not matter.
	const bool streamable = src && src->capabilities().streamable;
	m_watch->setEnabled(streamable && m_players && m_proxy &&
	                     find_playable(*job, nullptr));
}

// Which file in a job is worth playing. This is a media judgement rather than a
// transport one, so it belongs above the seam: the source knows how bytes
// arrive, not which of them is a film.
bool downloads_dialog::find_playable(const download_job &j, QString *rel) const {
	static const QStringList playable = {
		"mp4", "mkv", "webm", "avi", "mov", "m4v", "ts", "mpg", "mpeg",
		"mp3", "m4a", "flac", "ogg", "opus", "wav",
	};
	auto is_playable = [](const QString &p) {
		return playable.contains(QFileInfo(p).suffix().toLower());
	};

	if (rel)
		rel->clear();
	if (j.files.isEmpty())
		return is_playable(j.path);          // the job's own path is the file

	// The **largest** playable file, not the first. Releases routinely ship a
	// short sample clip that sorts ahead of the feature, and picking by order
	// would play the sample. Ties and unknown sizes fall back to order, which
	// is the best available answer rather than a wrong one.
	const download_file *best = nullptr;
	for (const download_file &f : j.files) {
		if (!f.wanted || !is_playable(f.path))
			continue;
		if (!best || f.size > best->size)
			best = &f;
	}
	if (!best)
		return false;
	if (rel)
		*rel = best->path;
	return true;
}

void downloads_dialog::act_pause() {
	if (const int id = selected_job())
		m_downloads->pause(id);
}

void downloads_dialog::act_resume() {
	if (const int id = selected_job())
		m_downloads->unpause(id);
}

void downloads_dialog::act_open_page() {
	const int id = selected_job();
	for (const download_job &j : m_downloads->jobs())
		if (j.id == id && j.page.isValid() && !j.page.isEmpty()) {
			qInfo("downloads: opening the page of download %d", id);
			emit open_page(j.page);
		}
}

void downloads_dialog::act_cancel() {
	if (const int id = selected_job())
		m_downloads->cancel(id);
}

void downloads_dialog::act_watch() {
	const int id = selected_job();
	const download_job *job = nullptr;
	for (const download_job &j : m_downloads->jobs())
		if (j.id == id)
			job = &j;
	if (!job || !m_players || !m_proxy)
		return;

	download_source *src = m_downloads->source_by_id(job->source_id);
	if (!src)
		return;

	// The file to play, and where it actually lives. For a single-file job the
	// job's own path is the file; for a multi-file one the entries are relative
	// to the download directory.
	QString rel;
	if (!find_playable(*job, &rel))
		return;
	const QString path = rel.isEmpty()
	                         ? job->path
	                         : QDir(m_downloads->directory()).filePath(rel);
	if (path.isEmpty())
		return;

	if (!m_proxy->listening()) {
		m_action->setVisible(true);
		m_action->setText("<b>Cannot watch:</b> the local proxy is not listening.");
		return;
	}

	// Ask the source to fetch the front first. Without this a torrent downloads
	// in whatever order the swarm offers, and the beginning of the file may be
	// the last thing to arrive -- which is the difference between "watchable
	// now" and "watchable when it finishes".
	src->prioritize_streaming(id, rel, true);

	m_watch_job   = id;
	m_watch_rel   = rel;
	m_watch_path  = path;
	m_watch_ticks = 0;
	m_watch->setEnabled(false);

	if (!m_watch_wait) {
		m_watch_wait = new QTimer(this);
		m_watch_wait->setInterval(500);
		connect(m_watch_wait, &QTimer::timeout, this,
		         &downloads_dialog::try_launch_watch);
	}
	try_launch_watch();          // it may already be ready
}

void downloads_dialog::try_launch_watch() {
	const download_job *job = nullptr;
	for (const download_job &j : m_downloads->jobs())
		if (j.id == m_watch_job)
			job = &j;
	download_source *src = job ? m_downloads->source_by_id(job->source_id) : nullptr;
	if (!job || !src) {
		m_watch_wait->stop();
		return;
	}

	// How much of the *front of this file* is genuinely readable. -1 means the
	// source writes front-to-back and the file's own size is the truth.
	qint64 have = src->contiguous_bytes(m_watch_job, m_watch_rel);
	if (have < 0)
		have = QFileInfo(m_watch_path).size();

	// Enough for a demuxer to find its headers and a keyframe, and enough that
	// playback does not stall a second later. Sequential order was requested
	// above, so this fills from the front rather than at random.
	static constexpr qint64 k_lead = 1024 * 1024;
	const bool ready = job->complete() || have >= k_lead;

	if (!ready) {
		if (++m_watch_ticks > 120) {         // a minute of getting nowhere
			m_watch_wait->stop();
			m_watch->setEnabled(true);
			m_action->setVisible(true);
			m_action->setText("<b>Cannot watch yet:</b> the start of the file is "
			                   "not arriving. It will play once more of it has "
			                   "downloaded.");
			return;
		}
		m_watch_wait->start();
		m_action->setVisible(true);
		m_action->setText(QString("Preparing to play — %1 of the start ready, "
		                           "waiting for %2.")
		                      .arg(human_bytes(have), human_bytes(k_lead)));
		return;
	}

	m_watch_wait->stop();
	m_watch->setEnabled(true);

	// Serve it through the proxy rather than handing the player the path, so
	// the readable prefix is enforced on every range request. A player pointed
	// straight at a sparse file reads holes as zeros and renders them.
	const int     job_id = m_watch_job;
	const QString rel    = m_watch_rel;

	// The eventual size of the *file*, which for a multi-file job is not the
	// job's total. Without it the proxy can only promise what has arrived, and
	// a player that reaches that point sees a complete response and stops.
	qint64 eventual = -1;
	for (const download_file &f : job->files) {
		if (f.path == rel) {
			eventual = f.size;
			break;
		}
	}
	if (eventual < 0 && job->files.isEmpty())
		eventual = job->total;          // single-file job: the job is the file

	download_manager *dm = m_downloads;
	const QUrl local = m_proxy->publish_file(
	  m_watch_path, content_type_for(m_watch_path),
	  [src, job_id, rel] { return src->contiguous_bytes(job_id, rel); },
	  [eventual, dm, job_id, rel]() -> qint64 {
		  if (eventual >= 0)
			  return eventual;
		  // Fall back to whatever the job now knows -- a magnet has no sizes
		  // until metadata lands, which can be after Watch was pressed.
		  for (const download_job &j : dm->jobs()) {
			  if (j.id != job_id)
				  continue;
			  for (const download_file &f : j.files)
				  if (f.path == rel)
					  return f.size;
			  return j.files.isEmpty() ? j.total : -1;
		  }
		  return -1;
	  });
	if (!local.isValid()) {
		m_action->setVisible(true);
		m_action->setText("<b>Cannot watch:</b> the local proxy refused to "
		                   "publish the file.");
		return;
	}

	media_item item;
	item.kind  = media_kind::direct;
	item.url   = QUrl::fromLocalFile(m_watch_path);
	item.label = QFileInfo(m_watch_path).fileName();

	QString error;
	if (!m_players->play(item, &error, local)) {
		m_action->setVisible(true);
		m_action->setText("<b>Cannot watch:</b> " + error.toHtmlEscaped());
		return;
	}
	m_action->setVisible(true);
	m_action->setText(QString("Playing %1 in %2, from %3 downloaded so far.")
	                      .arg(item.label, m_players->selected(), human_bytes(have)));
}

void downloads_dialog::act_open_folder() {
	const int id = selected_job();
	for (const download_job &j : m_downloads->jobs()) {
		if (j.id != id || j.path.isEmpty())
			continue;
		// **Both answers read, because a silent nothing is what this used to
		// do.** `open_url_externally` already says why in as many words --
		// `QDesktopServices` answers true for a great many things -- and the
		// same call here discarded its result and never asked whether the
		// folder was still on disk. A row outlives the file it names, so
		// pressing this on a download whose folder has been removed did
		// nothing at all and said nothing about why.
		const QString dir = download_folder_to_show(j.path);
		if (dir.isEmpty()) {
			QMessageBox::information(
			  this, "Open Folder",
			  QString("That download is still in this list, but the folder it "
			           "went to is not there any more.\n\n%1")
			    .arg(QDir::toNativeSeparators(QFileInfo(j.path).absolutePath())));
			return;
		}
		if (!QDesktopServices::openUrl(QUrl::fromLocalFile(dir)))
			QMessageBox::information(
			  this, "Open Folder",
			  QString("Nothing on this system offered to open %1.")
			    .arg(QDir::toNativeSeparators(dir)));
		return;
	}
}

void downloads_dialog::act_remove() {
	// forget() refuses a job that is still going and emits changed() on success,
	// which the list is already wired to refresh from.
	m_downloads->forget(selected_job());
}

void downloads_dialog::act_clear_finished() {
	// forget_finished() drops every terminal job and leaves anything still
	// going; it emits changed() when it removed something, which drives the
	// refresh, so there is nothing to update by hand here.
	m_downloads->forget_finished();
}
