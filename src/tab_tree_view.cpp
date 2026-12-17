#include "tab_tree_view.h"
#include "touch_scroll.h"
#include <QMouseEvent>
#include <QHelpEvent>
#include <QToolTip>
#include <QPainter>
#include <QTimer>
#include <QEvent>
#include "tree_sort_proxy.h"

#include "node.h"
#include "tab_tree_model.h"

#include <QApplication>
#include <QClipboard>
#include <QDialog>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QDragMoveEvent>
#include <QKeyEvent>
#include <QFormLayout>
#include <QLabel>
#include <QLocale>
#include <QListWidget>
#include <QInputDialog>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>

tab_tree_view::tab_tree_view(QWidget *parent) : QTreeView(parent) {
	// The gesture set, kept here rather than at the call site so a second tree
	// -- or a test -- cannot get a differently configured one.
	setDragEnabled(true);
	setAcceptDrops(true);
	setDropIndicatorShown(true);
	// DragDrop rather than InternalMove: the model also publishes urls, so a
	// tab can be dragged out to another application, and InternalMove would
	// refuse to hand anything over.
	setDragDropMode(QAbstractItemView::DragDrop);
	setDefaultDropAction(Qt::MoveAction);
	// For the delete button, which follows the pointer.
	setMouseTracking(true);
#ifdef Q_OS_ANDROID
	// **A swipe scrolls the tree.** Without this a finger swipe was the
	// tree's drag-and-drop: on the emulator, swiping up a 40-row tree to
	// scroll it lifted the row under the finger and dropped it inside
	// another, nesting a tab nobody meant to move (2026-11-03). With it the
	// same swipe scrolls and the file is unchanged, a tap still opens and a
	// still hold still opens the menu. What it costs, measured: Android's
	// own hold-then-drag no longer moves a row either, so on a phone a tab
	// is moved from the menu.
	setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
	enable_touch_scroll(this);
#endif
	setSelectionMode(QAbstractItemView::ExtendedSelection);
	// **Rows, not cells.** The default is `SelectItems`, which is invisible
	// while a model has one column and breaks everything the moment it has
	// two: clicking the history column would select that cell alone, and
	// `selected_node` -- which takes column 0 and skips the rest -- would find
	// nothing to open, rename or delete. The row is the thing a person is
	// pointing at; the columns are how it is drawn.
	setSelectionBehavior(QAbstractItemView::SelectRows);
	// So the focus rectangle follows the whole row rather than boxing the
	// title and leaving the count outside it.
	setAllColumnsShowFocus(true);

	// **Hovering a closed folder opens it.** Without this a collapsed folder
	// cannot be dropped into at all: the drag has nowhere to land, so somebody
	// has to abandon it, expand the folder by hand, and start again. In a tree
	// whose whole point is folders that is the difference between drag-and-drop
	// working and merely existing.
	//
	// 400 ms, chosen by dragging rather than by precedent. The first value here
	// was 600, picked because that is roughly what file managers have used for
	// twenty years -- a defensible argument and the wrong kind of evidence for
	// something whose only real measure is whether it feels stuck. Tried by
	// hand, 600 does.
	//
	// The tension is real in both directions: too eager and a folder opens
	// while a drag is merely passing over it on the way somewhere else, too
	// slow and the gesture stalls. 400 is on the near side of that and was
	// picked with a hand on the mouse.
	setAutoExpandDelay(400);

	// Dragging towards an edge scrolls rather than stopping at it, which is
	// what makes a tree taller than the window reachable at all. Qt defaults
	// this on; set it explicitly so it survives somebody tuning the view.
	setAutoScroll(true);
	setAutoScrollMargin(24);

	// **Why the tree is empty, which is two different questions.** Typing a
	// search that matches nothing emptied the pane with no explanation -- and
	// that reads identically to a tree with no tabs in it, or to the filter
	// being broken. The one thing it does not read as is "your search matched
	// nothing", which is what happened.
	m_empty = new QLabel(viewport());
	m_empty->setObjectName("tree_empty");
	m_empty->setAlignment(Qt::AlignCenter);
	m_empty->setWordWrap(true);
	m_empty->setAttribute(Qt::WA_TransparentForMouseEvents);
	m_empty->setEnabled(false);   // the style's dimmed text rather than a picked grey
	m_empty->hide();
	viewport()->installEventFilter(this);

	setContextMenuPolicy(Qt::CustomContextMenu);
	connect(this, &QWidget::customContextMenuRequested,
	        this, &tab_tree_view::show_menu);

#ifdef Q_OS_ANDROID
	// Half a second, which is Android's own long-press threshold, so the
	// gesture feels like every other hold on the device rather than like a
	// setting somebody picked here.
	m_hold = new QTimer(this);
	m_hold->setSingleShot(true);
	m_hold->setInterval(500);
	connect(m_hold, &QTimer::timeout, this, [this] {
		emit customContextMenuRequested(m_hold_at);
	});
#endif
}

QString tab_tree_view::empty_text(bool has_tabs, bool by_kind, bool by_text) {
	if (!has_tabs)
		return "No tabs yet.\n\nFile > New Tab, or drag one in from another browser.";
	if (by_kind && by_text)
		return "Nothing of that kind matches that search.\n\nClear the box above, "
		       "or Show all tabs.";
	if (by_kind)
		return "No tabs of that kind.\n\nShow all tabs to see them all again.";
	return "Nothing matches that search.\n\nClear the box above to see them all again.";
}

void tab_tree_view::setModel(QAbstractItemModel *m) {
	if (tab_tree_model *old = source_model())
		old->disconnect(this);
	if (QAbstractItemModel *prev = model())
		prev->disconnect(this);
	QTreeView::setModel(m);
	if (m) {
		// Every way the visible row count can change. `layoutChanged` is the
		// one a filter emits, and the one that would have been missed by
		// watching insertions and removals alone.
		connect(m, &QAbstractItemModel::layoutChanged,
		        this, &tab_tree_view::update_empty_state);
		connect(m, &QAbstractItemModel::modelReset,
		        this, &tab_tree_view::update_empty_state);
		connect(m, &QAbstractItemModel::rowsInserted,
		        this, &tab_tree_view::update_empty_state);
		connect(m, &QAbstractItemModel::rowsRemoved,
		        this, &tab_tree_view::update_empty_state);
		// **A row arriving while a search or a Show choice holds the folds
		// is opened like the rest.** The filter's expandAll ran once, when it
		// was set; a folder that comes to hold a match afterwards -- a tab
		// suspended while Suspended tabs is shown -- arrived shut, hiding the
		// one row it was shown for.
		connect(m, &QAbstractItemModel::rowsInserted, this,
		        [this](const QModelIndex &parent, int first, int last) {
			if (!m_folds_held)
				return;
			for (int r = first; r <= last; ++r)
				expandRecursively(model()->index(r, 0, parent));
			if (parent.isValid())
				expand(parent);
		});
	}
	update_empty_state();
	if (tab_tree_model *src = source_model()) {
		connect(src, &QAbstractItemModel::modelAboutToBeReset,
		        this, &tab_tree_view::remember_open_folders);
		connect(src, &QAbstractItemModel::modelReset,
		        this, &tab_tree_view::reopen_folders);
	}
}

bool tab_tree_view::eventFilter(QObject *o, QEvent *e) {
	// The viewport knows when it is the size it will be drawn at; the widget's
	// own resizeEvent fires before that, which is how the same message came out
	// clipped into a corner in the downloads dialog.
	if (o == viewport() && e->type() == QEvent::Resize && m_empty &&
	    m_empty->isVisible())
		m_empty->setGeometry(viewport()->rect());

#ifdef Q_OS_ANDROID
	if (o == viewport() && m_hold) {
		switch (e->type()) {
			case QEvent::MouseButtonPress: {
				const auto *me = static_cast<QMouseEvent *>(e);
				if (me->button() == Qt::LeftButton) {
					m_hold_at = me->pos();
					m_hold->start();
				}
				break;
			}
			case QEvent::MouseMove: {
				// Past a few pixels this is a drag, and the tree's own
				// drag-and-drop should have it. Qt's start distance is the
				// right threshold to borrow: below it nothing else treats the
				// gesture as movement either.
				const auto *me = static_cast<QMouseEvent *>(e);
				const int moved = (me->pos() - m_hold_at).manhattanLength();
				if (moved > QApplication::startDragDistance())
					m_hold->stop();
				break;
			}
			case QEvent::MouseButtonRelease:
			case QEvent::TouchCancel:
				m_hold->stop();
				break;
			default:
				break;
		}
	}
#endif
	return QTreeView::eventFilter(o, e);
}

void tab_tree_view::update_empty_state() {
	if (!m_empty)
		return;
	const bool nothing_shown = !model() || model()->rowCount() == 0;
	if (!nothing_shown) {
		m_empty->hide();
		return;
	}
	// The distinction worth drawing: a tree with nothing in it, and a tree
	// whose contents are all filtered away, look identical and mean opposite
	// things. Only the second is somebody's own doing, and only the second has
	// an obvious way out.
	tab_tree_model *src = source_model();
	const bool has_tabs = src && src->root() && !src->root()->children.isEmpty();
	// **Which narrowing did it**: the search box or the Show choice, since
	// "clear the box above" is no way out of a Show choice with an empty box.
	const auto *proxy = qobject_cast<const tree_sort_proxy *>(model());
	const bool by_kind = proxy && proxy->shown_kind() != tree_sort_proxy::shown::all;
	const bool by_text = !proxy || !proxy->search_text().isEmpty();
	m_empty->setText(empty_text(has_tabs, by_kind, by_text));
	m_empty->setGeometry(viewport()->rect());
	m_empty->show();
	m_empty->raise();
}

// Walks the source tree and records the id of every row the view has open, plus
// whatever was current, so the selection does not jump to the top either.
//
// **Every row, not every folder**, and the difference is a reported bug. This
// filtered on `is_folder()`, written when only a folder could hold children --
// sub-tabs (arch sec 5.5) made a tab a parent too, and this was never revisited.
// So a tab opened to show its sub-tabs was never recorded, and any rebuild of
// the model shut it: deleting one sub-tab folded the parent it was under, which
// is where this was found. `isExpanded` is already false for a row with no
// children, so asking about folders bought nothing even before that.
QStringList tab_tree_view::expanded_ids() const {
	QStringList out;
	tab_tree_model *src = source_model();
	if (!src)
		return out;
	QList<node *> stack;
	for (node *c : src->root()->children)
		stack << c;
	while (!stack.isEmpty()) {
		node *n = stack.takeLast();
		if (!n)
			continue;
		if (isExpanded(view_index(n)))
			out << n->id;
		for (node *c : n->children)
			stack << c;
	}
	return out;
}

void tab_tree_view::expand_ids(const QStringList &ids) {
	tab_tree_model *src = source_model();
	if (!src)
		return;
	// Parents before children, which the id list does not guarantee -- so this
	// runs until nothing more can be opened. Expanding a child of a collapsed
	// parent silently does nothing, and one pass would leave the deeper folders
	// shut.
	bool progress = true;
	QSet<QString> done;
	while (progress) {
		progress = false;
		for (const QString &id : ids) {
			if (done.contains(id))
				continue;
			node *n = src->node_by_id(id);
			if (!n)
				continue;
			const QModelIndex idx = view_index(n);
			if (!idx.isValid())
				continue;
			setExpanded(idx, true);
			if (isExpanded(idx)) {
				done << id;
				progress = true;
			}
		}
	}
}

// **Held once per search, not once per keystroke.** `on_search_changed` fires
// on every character, and saving again each time would record the
// everything-expanded state the previous character produced -- so the first
// keystroke's save is the only one that holds anything worth giving back.
void tab_tree_view::hold_folds_for_search() {
	if (m_folds_held)
		return;
	m_pre_search_ids = expanded_ids();
	m_folds_held = true;
}

void tab_tree_view::release_folds_after_search() {
	if (!m_folds_held)
		return;
	m_folds_held = false;
	// **Collapse first, then reopen what was open.** Without the collapse this
	// could only ever add folders: the search left everything expanded, so
	// re-expanding a saved subset would leave every other folder open too and
	// the restore would look like it had done nothing. The same ordering
	// `restore_view_state` uses, and for the same reason.
	collapseAll();
	expand_ids(m_pre_search_ids);
	m_pre_search_ids.clear();
	reveal_current();
}

void tab_tree_view::reveal_ids(const QStringList &ids) {
	tab_tree_model *src = source_model();
	if (!src)
		return;
	for (const QString &id : ids) {
		node *n = src->node_by_id(id);
		if (!n)
			continue;
		const QModelIndex idx = view_index(n);
		if (!idx.isValid())
			continue;
		// Ancestors outermost first, for the reason `show_node` records:
		// `setExpanded` on a row inside a folder that is still shut does
		// nothing, so working inwards leaves the deeper ones closed.
		QList<QModelIndex> chain;
		for (QModelIndex p = idx.parent(); p.isValid(); p = p.parent())
			chain.prepend(p);
		for (const QModelIndex &p : chain)
			setExpanded(p, true);
		// And the row itself, because what is being revealed here is a folder
		// and its contents are the thing worth seeing.
		setExpanded(idx, true);
	}
}

void tab_tree_view::remember_open_folders() {
	m_open_ids.clear();
	m_current_id.clear();
	tab_tree_model *src = source_model();
	if (!src)
		return;

	if (node *cur = node_at_index(currentIndex()))
		m_current_id = cur->id;
	m_open_ids = expanded_ids();
}

void tab_tree_view::reopen_folders() {
	tab_tree_model *src = source_model();
	if (!src)
		return;
	expand_ids(m_open_ids);
	// **`m_current_id` is what was current before the rebuild, not what is
	// current now.** It is captured by `remember_open_folders` and cleared on
	// every call, so it exists to carry the selection ACROSS a rebuild --
	// which is why restoring it belongs here and not in `reveal_current`.
	if (!m_current_id.isEmpty()) {
		if (node *cur = src->node_by_id(m_current_id)) {
			const QModelIndex idx = view_index(cur);
			if (idx.isValid())
				selectionModel()->setCurrentIndex(
				  idx, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
		}
	}
	reveal_current();
}

void tab_tree_view::reveal_current() {
	// Whatever is current NOW, which after the restore above is the row that
	// survived the rebuild, and elsewhere is simply the tab in front of you.
	const QModelIndex idx = currentIndex();
	if (idx.isValid())
		scrollTo(idx, QAbstractItemView::EnsureVisible);
}

void tab_tree_view::show_node(node *n) {
	const QModelIndex idx = view_index(n);
	if (!idx.isValid())
		return;
	// Ancestors first, outermost in: `setExpanded` on a row inside a folder
	// that is still shut does nothing, so opening from the inside out leaves
	// the deeper ones closed -- the same ordering `reopen_folders` learned.
	QList<QModelIndex> chain;
	for (QModelIndex p = idx.parent(); p.isValid(); p = p.parent())
		chain.prepend(p);
	for (const QModelIndex &p : chain)
		setExpanded(p, true);
	// **The row shown, and only it**, said outright. `setCurrentIndex` asks
	// the keyboard which way to select, and under ExtendedSelection a Ctrl
	// still held from Ctrl+T toggled the new row into the selection beside
	// the old one: two rows lit, no telling which tab was in front
	// (2026-12-11, a new user's Ctrl+T on a virtual screen).
	selectionModel()->setCurrentIndex(idx, QItemSelectionModel::ClearAndSelect |
	                                       QItemSelectionModel::Rows);
	scrollTo(idx, QAbstractItemView::EnsureVisible);
}

// **Reveal the new row; never expand the tree.**
//
// Both of these called `expandAll()` after inserting, which unfolded every
// folder somebody had closed in order to show one new row. Reported twice by
// the copyright holder as "a new tab still expands the tree", and the answer
// was already written down one function away: `new_tab()`'s comment says
// `show_node` reveals a row through its ancestors, "so expanding the whole
// tree only unfolded what somebody had folded". The context menu was the path
// that never got the fix, because a sweep for `expandAll` found these two and
// read them as the gesture needing the tree open -- they do not, they need one
// row visible.
//
// Where the new row goes is a deliberate choice kept from the menu: into the
// folder that was clicked, or beside a tab -- which is what a file manager
// does, and saves a drag immediately afterwards.
node *tab_tree_view::add_tab_here(node *at) {
	tab_tree_model *m = source_model();
	if (!m)
		return nullptr;
	node *parent = !at ? nullptr : (at->is_folder() ? at : at->parent);
	node *t = m->add_tab(parent, QString(), QString());
	if (t)
		show_node(t);
	return t;
}

node *tab_tree_view::add_folder_here(node *at) {
	tab_tree_model *m = source_model();
	if (!m)
		return nullptr;
	node *parent = !at ? nullptr : (at->is_folder() ? at : at->parent);
	node *f = m->add_folder(parent, QString());
	if (f)
		show_node(f);
	return f;
}

// The view's index for a node, through the proxy when there is one.
QModelIndex tab_tree_view::view_index(node *n) const {
	tab_tree_model *src = source_model();
	if (!src || !n)
		return QModelIndex();
	const QModelIndex s = src->index_for_node(n);
	if (auto *proxy = qobject_cast<tree_sort_proxy *>(model()))
		return proxy->mapFromSource(s);
	return s;
}

// **Never the root, whatever the index turns out to be.** `node_for_index`
// answers the root for an invalid index, because `rowCount(QModelIndex())` has
// to mean "how many top-level rows" -- correct there, and a trap here. A view
// index is a *row*, the root is not one, and a caller writing the obvious
// `if (node *n = ...)` gets a non-null answer it cannot tell apart from a real
// one. Two indices arrive invalid: no current row at all, and a source index
// the proxy could not map. F2 with nothing selected took the first and opened
// the properties editor on the invisible root, where OK edited a node nobody
// can see and the typing went nowhere.
static node *row_node(tab_tree_model *src, const QModelIndex &source_index) {
	if (!src || !source_index.isValid())
		return nullptr;
	node *n = src->node_for_index(source_index);
	return n == src->root() ? nullptr : n;
}

node *tab_tree_view::node_at_index(const QModelIndex &idx) const {
	tab_tree_model *src = source_model();
	if (!src || !idx.isValid())
		return nullptr;
	if (auto *proxy = qobject_cast<tree_sort_proxy *>(model()))
		return row_node(src, proxy->mapToSource(idx));
	return row_node(src, idx);
}

tab_tree_model *tab_tree_view::source_model() const {
	if (auto *proxy = qobject_cast<tree_sort_proxy *>(model()))
		return qobject_cast<tab_tree_model *>(proxy->sourceModel());
	return qobject_cast<tab_tree_model *>(model());
}

node *tab_tree_view::node_at(const QPoint &pos) const {
	tab_tree_model *m = source_model();
	if (!m)
		return nullptr;
	const QModelIndex at = indexAt(pos);
	if (!at.isValid())
		return nullptr;
	// Through the proxy if there is one: the row under the pointer is a proxy
	// row, and mapping it here is the only place that has to know that.
	if (auto *proxy = qobject_cast<tree_sort_proxy *>(model()))
		return row_node(m, proxy->mapToSource(at));
	return row_node(m, at);
}

void tab_tree_view::show_menu(const QPoint &pos) {
	// A right-click on empty space is still a place to make a folder. The first
	// version of this returned here, and returned for folders too, so the only
	// rows with a menu at all were tabs -- and the containers everything lives
	// in could not be renamed, emptied or added to.
	show_menu_for(node_at(pos), viewport()->mapToGlobal(pos));
}

void tab_tree_view::show_menu_for(node *n, const QPoint &global) {
	tab_tree_model *m = source_model();
	if (!m)
		return;

	QMenu menu(this);
	QAction *open_a = nullptr, *sus_a = nullptr, *beside_a = nullptr;
	if (n && !n->is_folder()) {
		open_a = menu.addAction("&Open");
#ifndef Q_OS_ANDROID
		beside_a = menu.addAction(tr("Open &Beside"));
#endif
		sus_a  = menu.addAction("&Suspend");
		// **Asked of the node, not of the shell.** This used to test the
		// shell's map of live views, which is a second record of a fact the
		// node already carries -- `open_node` sets the type and `suspend_node`
		// clears it. Two records of one fact is one of them being wrong later.
		sus_a->setEnabled(n->type == node_type::open_tab);
		menu.addSeparator();
	}

	// **Ordered the way a file manager's context menu has been since Explorer:**
	// open at the top, then the things you do *with* the item, then the things
	// you make, then the destructive one, and Properties last on its own.
	//
	// Delete used to sit *below* Properties, which puts the irreversible action
	// where three decades of muscle memory expects the harmless one.
	QAction *copy_url_a = nullptr, *dup_a = nullptr, *external_a = nullptr;
	QAction *group_a = nullptr, *private_a = nullptr;
	if (n && !n->url.isEmpty()) {
		copy_url_a = menu.addAction("&Copy Address");
#ifndef Q_OS_ANDROID
		private_a = menu.addAction(tr("Open in Pri&vate Window"));
#endif
		external_a = menu.addAction("Open in &Another App…");
		menu.addSeparator();
	}

	// **`k`, not `l`.** "Loc&k" rather than "&Lock", because Dup&licate already
	// holds l and a mnemonic that matches two items picks neither -- which is
	// what the Alt-key audit exists to catch.
	QAction *lock_a = nullptr;
	if (n) {
		lock_a = menu.addAction(n->locked ? "Un&lock" : "Loc&k");
		menu.addSeparator();
	}

	QAction *tab_a    = menu.addAction("New &Tab Here");
	QAction *folder_a = menu.addAction("New &Folder Here");
	if (n)
		dup_a = menu.addAction("Dup&licate");
	// Wrap the current selection in a new folder, when a right-click lands
	// within a selection of two or more -- the tree-native "group these tabs".
	{
		const QList<node *> gsel = tab_tree_model::top_level_only(selected_nodes());
		if (n && gsel.size() > 1 && selected_nodes().contains(n))
			group_a = menu.addAction("&Group into Folder");
	}
	// The inverse, on a folder: dissolve it and lift its children up. Offered
	// only when it would work -- an unlocked folder with no locked child --
	// since a menu entry that silently does nothing is worse than an absent one.
	QAction *dissolve_a = nullptr;
	if (n && n->is_folder() && !n->locked) {
		bool locked_child = false;
		for (node *k : n->children)
			if (k->locked) { locked_child = true; break; }
		if (!locked_child)
			dissolve_a = menu.addAction("&Dissolve Folder");
	}

	// Reorder among siblings, greyed at the ends -- only where a move would
	// show, which is tree order (a drag is refused otherwise for the same
	// reason). The shortcut is Ctrl+Shift+Up / Ctrl+Shift+Down.
	QAction *up_a = nullptr, *down_a = nullptr;
	if (n && n->parent && reordering_is_meaningful()) {
		const int row = n->parent->children.indexOf(n);
		up_a = menu.addAction("Move &Up");
		up_a->setEnabled(row > 0);
		down_a = menu.addAction("Move &Down");
		down_a->setEnabled(row >= 0 && row + 1 < n->parent->children.size());
	}
	// Un-nest one level -- a reparent, so unlike reorder it is offered under any
	// sort. Shown for a nested, unlocked row: its parent has a parent of its
	// own (root has none), and a lock means the row does not change parent.
	QAction *out_a = nullptr;
	if (n && n->parent && n->parent->parent && !n->locked)
		out_a = menu.addAction("Move &Out of Folder");
	// **Into a folder, from the menu.** On a phone a finger drag scrolls the
	// tree, so this is how a tab gets into a folder that already exists;
	// the other moves only go up, down or out. On a desktop it is the same
	// move a drop makes, for anyone who would rather pick than drag.
	QAction *into_a = nullptr;
	if (n && !n->locked && m) {
		const bool top_level = n->parent && !n->parent->parent;
		if (!m->move_targets(n).isEmpty() || !top_level)
			into_a = menu.addAction("Move &into Folder…");
	}

	QAction *del_a = nullptr, *props_a = nullptr;
	if (n) {
		menu.addSeparator();
		del_a = menu.addAction("&Delete");
		menu.addSeparator();
		props_a = menu.addAction("P&roperties…");
	}

	QAction *chosen = menu.exec(global);
	if (!chosen)
		return;
	if (chosen == open_a)           emit open_requested(n);
	else if (chosen == sus_a)       emit suspend_requested(n);
	else if (chosen == beside_a)    emit open_beside_requested(n);
	else if (chosen == copy_url_a)  QGuiApplication::clipboard()->setText(n->url);
	else if (chosen == external_a)  emit open_externally_requested(n);
	else if (chosen == private_a)   emit open_privately_requested(n);
	else if (chosen == dup_a) {
		// Like Delete: a right-click within a multi-selection copies the
		// selection; on a row outside it, that one row.
		const QList<node *> dsel = selected_nodes();
		if (n && dsel.size() > 1 && dsel.contains(n))
			duplicate_selection();
		else
			m->duplicate_node(n);
	}
	else if (chosen == group_a) {
		// Named on the spot, like New Folder Here: the folder opens for rename
		// rather than being left as "New folder" to find and fix.
		if (node *f = m->group_into_folder(selected_nodes(), QString())) {
			show_node(f);
			edit_properties(f);
		}
	}
	else if (chosen == dissolve_a)  m->dissolve_folder(n);
	else if (chosen == up_a)        m->move_sibling(n, -1);
	else if (chosen == down_a)      m->move_sibling(n, 1);
	else if (chosen == out_a)       m->move_out(n);
	else if (chosen == into_a)      choose_folder_for(n);
	else if (chosen == lock_a)      emit lock_requested(n);
	else if (chosen == folder_a) {
		if (node *f = add_folder_here(n))
			edit_properties(f);
	} else if (chosen == tab_a) {
		if (node *t = add_tab_here(n))
			// Opened straight away rather than left as a row to find: a new tab
			// you then have to go and click is not what the gesture meant.
			emit open_requested(t);
	} else if (chosen == props_a)   edit_properties(n);
	else if (chosen == del_a) {
		// Deleting a folder takes what is in it, so the count goes in the
		// question rather than being discovered afterwards.
		// **Every descendant, not the direct children.** `remove_node` does
		// `delete n`, and its own comment says that takes the whole subtree --
		// "deleting a folder in a file manager takes what is in it. The
		// caller is responsible for having asked first." This is that caller,
		// and it was asking about a different number: a folder holding two
		// sub-folders of twenty tabs said "and the 2 items inside it?" and
		// removed forty-two.
		//
		// The comment above exists to say the count is here so it is not
		// discovered afterwards, and a direct count cannot deliver that for
		// any nested tree -- which is the ordinary case, since the context
		// menu offers "New Folder Here" inside a folder.
		//
		// A right-click within a multi-selection is about the selection; on a
		// row outside it, about that one row.
		const QList<node *> sel = selected_nodes();
		if (n && sel.size() > 1 && sel.contains(n))
			confirm_and_remove_selection();
		else
			confirm_and_remove(n);
	}
}

// **The question, in one place, because there are two ways to ask for a
// deletion and only one of them used to put it.**
//
// `remove_node` does `delete n`, and its own comment says that takes the
// whole subtree: "The caller is responsible for having asked first." The
// context menu asked. The Edit menu's `&Delete` -- which also binds
// `QKeySequence::Delete`, so it is what the Delete key reaches -- called
// `remove_node` directly, so a selected folder and every tab in it went
// without a word, and the only undo in this window is for Reorganize.
//
// `keyPressEvent` below declines to bind Delete on the stated grounds that
// "a stray key should not remove a folder and everything in it, and the menu
// entry asks first". The first half was a real decision; the second was not
// true, and the key was bound at the window instead. A safety property that
// one file states and another file has to provide is one that drifts.
node *tab_tree_view::page_beside(const QList<node *> &going) const {
	auto gone = [&](const node *n) {
		for (; n; n = n->parent)
			if (going.contains(const_cast<node *>(n)))
				return true;
		return false;
	};
	auto walk = [&](QModelIndex i, bool down) -> node * {
		while ((i = down ? indexBelow(i) : indexAbove(i)).isValid()) {
			node *n = node_at_index(i);
			if (n && !n->is_folder() && !gone(n))
				return n;
		}
		return nullptr;
	};
	for (node *n : going) {
		QModelIndex at = view_index(n);
		if (!at.isValid())
			continue;
		// A row inside a shut folder is not shown, so it has no neighbours:
		// start from the outermost shut folder around it.
		for (QModelIndex p = at.parent(); p.isValid(); p = p.parent())
			if (!isExpanded(p))
				at = p;
		if (node *found = walk(at, true))
			return found;
		if (node *found = walk(at, false))
			return found;
	}
	return nullptr;
}

// False too where a row went meanwhile: the question waits on a page, and a
// page can close itself.
bool tab_tree_view::may_delete(const QList<node *> &going) const {
	if (!m_may_delete)
		return true;
	QStringList ids;
	for (const node *n : going)
		ids << n->id;
	if (!m_may_delete(going))
		return false;
	for (qsizetype i = 0; i < going.size(); ++i)
		if (source_model()->node_by_id(ids.at(i)) != going.at(i))
			return false;
	return true;
}

bool tab_tree_view::confirm_and_remove(node *n, bool clear_current) {
	tab_tree_model *m = source_model();
	if (!n || !m)
		return false;

	// **Every descendant, not the direct children.** A folder holding two
	// sub-folders of twenty tabs said "and the 2 items inside it?" and removed
	// forty-two. The count goes in the question rather than being discovered
	// afterwards, which is the whole point of asking.
	int kids = 0;
	QList<node *> stack = n->children;
	while (!stack.isEmpty()) {
		node *k = stack.takeLast();
		++kids;
		stack << k->children;
	}
	const QString what = kids > 0
	  ? QString("Delete \"%1\" and the %2 item%3 inside it?")
	        .arg(n->title).arg(kids).arg(kids == 1 ? "" : "s")
	  : QString("Delete \"%1\"?").arg(n->title);
	if (m_ask_before_delete &&
	    QMessageBox::question(this, "Delete", what) != QMessageBox::Yes)
		return false;
	if (!may_delete({ n }))
		return false;
	const QString title = n->title.isEmpty() ? n->url : n->title;
	emit about_to_delete({ n });
	if (!m->remove_node(n, /*remember=*/true))
		return false;
	// Before `deleted`, which may bring up the next page and its row.
	if (clear_current && selectionModel())
		selectionModel()->clearCurrentIndex();
	emit deleted(kids > 0 ? QString("\"%1\" and %2 inside").arg(title).arg(kids)
	                      : QString("\"%1\"").arg(title));
	return true;
}

QList<node *> tab_tree_view::selected_nodes() const {
	QList<node *> out;
	if (!selectionModel())
		return out;
	for (const QModelIndex &i : selectionModel()->selectedIndexes()) {
		if (i.column() != 0)
			continue;
		if (node *n = node_at_index(i))
			if (!out.contains(n))
				out << n;
	}
	return out;
}

bool tab_tree_view::confirm_and_remove_selection() {
	tab_tree_model *m = source_model();
	if (!m)
		return false;
	const QList<node *> roots = tab_tree_model::top_level_only(selected_nodes());
	if (roots.isEmpty())
		return false;
	// A lone selection gets the single-item question, which names it.
	if (roots.size() == 1)
		return confirm_and_remove(roots.first());
	// Count every descendant too, so the question states what actually goes
	// rather than only the rows that were clicked.
	int extra = 0;
	for (node *n : roots) {
		QList<node *> stack = n->children;
		while (!stack.isEmpty()) {
			node *k = stack.takeLast();
			++extra;
			stack << k->children;
		}
	}
	const QString what = extra > 0
	  ? QString("Delete %1 selected items and the %2 item%3 inside them?")
	        .arg(roots.size()).arg(extra).arg(extra == 1 ? "" : "s")
	  : QString("Delete %1 selected items?").arg(roots.size());
	if (m_ask_before_delete &&
	    QMessageBox::question(this, "Delete", what) != QMessageBox::Yes)
		return false;
	if (!may_delete(roots))
		return false;
	emit about_to_delete(roots);
	const int gone = m->remove_nodes(roots, /*remember=*/true);
	if (gone > 0)
		emit deleted(QString("%1 items").arg(gone));
	return gone > 0;
}

// ---- The delete button ------------------------------------------------------
//
// **An X on the row under the pointer, the way a tab strip closes a tab.**
// Deleting took a right-click and a menu, or a selection and the Edit menu;
// a tab list is closed from the tab. Shown on one row at a time so the tree
// does not become a column of crosses, and on a phone -- which has no hover
// -- on the current row instead. It deletes without asking unless Settings
// says to ask, and Undo is what makes that safe (holder, 2026-11-03).

bool tab_tree_view::shows_delete_button(const QModelIndex &index) const {
	if (!index.isValid())
		return false;
	const QModelIndex row = index.siblingAtColumn(0);
#ifdef Q_OS_ANDROID
	return row == currentIndex().siblingAtColumn(0);
#else
	return m_hover.isValid() && row == QModelIndex(m_hover).siblingAtColumn(0);
#endif
}

QRect tab_tree_view::delete_button_rect(const QModelIndex &index) const {
	if (!shows_delete_button(index))
		return QRect();
	const QRect r = visualRect(index.siblingAtColumn(0));
	if (!r.isValid())
		return QRect();
	// A square the row's height at the viewport's right edge, inset a little,
	// so it sits over whatever column is last and never under a scrollbar.
	//
	// **And never under the drawer's grip**, which is invisible, raised over the
	// tree, and stands just inside the scrollbar. With tabs enough to scroll it
	// lay across the X: a tap on the X dragged the drawer's edge, narrowing it,
	// and deleted nothing (emulator, 2026-11-05).
	const int side = qMax(16, r.height() - 4);
	return QRect(viewport()->width() - side - 4 - k_drawer_grip_width,
	             r.top() + (r.height() - side) / 2, side, side);
}

void tab_tree_view::drawRow(QPainter *painter, const QStyleOptionViewItem &option,
                             const QModelIndex &index) const {
	QTreeView::drawRow(painter, option, index);
	const QRect b = delete_button_rect(index);
	if (b.isEmpty())
		return;
	painter->save();
	painter->setRenderHint(QPainter::Antialiasing);
	const bool selected = option.state & QStyle::State_Selected;
	const QColor ink = option.palette.color(
	  selected ? QPalette::HighlightedText : QPalette::Text);
	QPen pen(ink, qMax(1.5, b.width() / 10.0));
	pen.setCapStyle(Qt::RoundCap);
	painter->setPen(pen);
	const QRectF x = QRectF(b).adjusted(b.width() * 0.3, b.height() * 0.3,
	                                    -b.width() * 0.3, -b.height() * 0.3);
	painter->drawLine(x.topLeft(), x.bottomRight());
	painter->drawLine(x.topRight(), x.bottomLeft());
	painter->restore();
}

void tab_tree_view::mouseMoveEvent(QMouseEvent *event) {
	const QModelIndex at = indexAt(event->position().toPoint());
	if (QPersistentModelIndex(at) != m_hover) {
		m_hover = at;
		viewport()->update();
	}
	QTreeView::mouseMoveEvent(event);
}

void tab_tree_view::leaveEvent(QEvent *event) {
	if (m_hover.isValid()) {
		m_hover = QPersistentModelIndex();
		viewport()->update();
	}
	QTreeView::leaveEvent(event);
}

void tab_tree_view::mousePressEvent(QMouseEvent *event) {
	if (event->button() == Qt::LeftButton) {
		const QPoint p = event->position().toPoint();
		const QModelIndex at = indexAt(p);
		if (delete_button_rect(at).contains(p)) {
			if (node *n = node_at_index(at)) {
				m_hover = QPersistentModelIndex();
				// **No X under the finger afterwards.** On a phone the X sits
				// on the current row, and after a delete the next row became
				// current with its X exactly where the finger was -- on the
				// emulator a folder, so a second tap would have taken a folder
				// and everything in it (2026-11-03). Nothing is current until
				// somebody picks a row, or the page beside it comes up.
				//
				// That row is a page and it does get an X there, so a tap
				// doubled by accident is swallowed. A second close on purpose
				// comes later than this; Undo covers the rest.
#ifdef Q_OS_ANDROID
				if (m_since_x.isValid() && m_since_x.elapsed() < 600) {
					event->accept();
					return;
				}
				m_since_x.start();
#endif
				confirm_and_remove(n, /*clear_current=*/true);
			}
			event->accept();
			return;
		}
	}
	QTreeView::mousePressEvent(event);
}

bool tab_tree_view::viewportEvent(QEvent *event) {
	if (event->type() == QEvent::ToolTip) {
		const auto *he = static_cast<QHelpEvent *>(event);
		if (delete_button_rect(indexAt(he->pos())).contains(he->pos())) {
			QToolTip::showText(he->globalPos(),
			                   m_ask_before_delete ? QStringLiteral("Delete…")
			                                       : QStringLiteral("Delete (Undo brings it back)"),
			                   viewport());
			return true;
		}
	}
	return QTreeView::viewportEvent(event);
}

int tab_tree_view::duplicate_selection() {
	tab_tree_model *m = source_model();
	return m ? m->duplicate_nodes(selected_nodes()) : 0;
}

void tab_tree_view::keyPressEvent(QKeyEvent *event) {
	// F2 is what a hand reaches for to rename something in a tree, and it cost
	// nothing to answer. Delete is deliberately *not* bound here: the Edit
	// menu's entry owns the key, so there is one path for it, and Undo Delete
	// is what answers a stray press.
	if (event->key() == Qt::Key_F2) {
		// `node_at_index` rather than the mapping written out here: it is the
		// one that refuses the root, and this is where that mattered. With no
		// row selected the index is invalid, which used to resolve to the root
		// and open a properties dialog for a node that is not on screen.
		if (node *n = node_at_index(currentIndex())) {
			edit_properties(n);
			return;
		}
	}
	// Ctrl+Shift+Up / Ctrl+Shift+Down reorders the current row among its
	// siblings -- but only in tree order, since under any other sort the
	// canonical order the file keeps is not what is shown and a move would do
	// nothing visible, exactly as a drag-reorder is refused there. Consumed on
	// match so it never falls through to extending the selection.
	if ((event->modifiers() & Qt::ControlModifier) &&
	    (event->modifiers() & Qt::ShiftModifier) &&
	    (event->key() == Qt::Key_Up || event->key() == Qt::Key_Down)) {
		if (reordering_is_meaningful())
			if (node *n = node_at_index(currentIndex()))
				if (tab_tree_model *m = source_model())
					if (m->move_sibling(n, event->key() == Qt::Key_Up ? -1 : 1))
						show_node(n);
		return;
	}
	QTreeView::keyPressEvent(event);
}

// What a node *is*, as opposed to where it sits. The id is shown and not
// editable: it keys `state/<id>.blob` and the outline file, so retyping it
// would orphan a tab's history with no warning.
// A folder named by its path, so two folders called "Work" in different
// places can be told apart in the list.
static QString folder_path(const node *f) {
	QStringList parts;
	for (const node *p = f; p && p->parent; p = p->parent)
		parts.prepend(p->title.isEmpty() ? QStringLiteral("(untitled)") : p->title);
	return parts.join(QStringLiteral(" / "));
}

void tab_tree_view::choose_folder_for(node *n) {
	tab_tree_model *m = source_model();
	if (!m || !n)
		return;
	const QList<node *> targets = m->move_targets(n);
	QStringList labels;
	QList<node *> picks;
	// The top level first, when the row is not already there. Move Out goes
	// one level; this is the way all the way out.
	if (n->parent && n->parent->parent) {
		labels << QStringLiteral("(Top level)");
		picks << nullptr;
	}
	for (node *f : targets) {
		// Two folders with one path would be one label, and the second could
		// never be picked; number the repeats.
		QString label = folder_path(f);
		for (int k = 2; labels.contains(label); ++k)
			label = QString("%1 (%2)").arg(folder_path(f)).arg(k);
		labels << label;
		picks << f;
	}
	if (labels.isEmpty())
		return;
	bool ok = false;
	const QString title = n->title.isEmpty() ? n->url : n->title;
	const QString pick = QInputDialog::getItem(
	  this, QStringLiteral("Move into Folder"),
	  QString("Move \"%1\" into:").arg(title), labels, 0, false, &ok);
	if (!ok)
		return;
	const int i = labels.indexOf(pick);
	if (i >= 0)
		m->move_into(n, picks.at(i));
}

void tab_tree_view::edit_properties(node *n) {
	tab_tree_model *m = source_model();
	if (!n || !m)
		return;
	QDialog dlg(this);
	dlg.setWindowTitle(n->is_folder() ? "Folder properties" : "Tab properties");
	dlg.setObjectName("properties_dialog");
	// **Wide enough for the field that matters.** With no minimum this sizes to
	// whatever the current values happen to be, and a short title produced a
	// 200-pixel dialog whose Address box was about 120 wide -- for the one
	// field somebody is most likely to be editing, and the one that grows. The
	// values a form starts with are a poor guide to the values it is about to
	// hold.
	dlg.setMinimumWidth(460);
	auto *form = new QFormLayout(&dlg);

	auto *title = new QLineEdit(n->title, &dlg);
	auto *url   = new QLineEdit(n->url, &dlg);
	url->setObjectName("properties_url");
	auto *tags  = new QLineEdit(n->tags.join(", "), &dlg);
	// **Show each value from its start.** Qt leaves the cursor at the end of a
	// line edit's text -- for the constructor that takes text as much as for
	// `setText`, measured 50 of 50 either way -- and the widget scrolls to
	// keep the cursor in view, so a value longer than its box opens showing
	// its finish. For the address that means the query string and not the
	// host, which is the part that says what the row is. `settings_dialog`
	// does the same thing through a `put_value` helper for the sixteen places
	// it has; three lines here rather than a second copy of the helper, since
	// extracting a shared one is not a change to make in passing.
	for (QLineEdit *box : { title, url, tags })
		box->setCursorPosition(0);
	url->setPlaceholderText("about:blank");
	tags->setPlaceholderText("comma separated");

	auto *id = new QLabel(n->id, &dlg);
	id->setTextInteractionFlags(Qt::TextSelectableByMouse);
	id->setToolTip("Not editable: this is what the tab's saved state and the "
	                "tree file are keyed by.");

	// **The lock belongs here too.** It is a property of the node, like the
	// title and the tags, and a dialog called "properties" that does not show
	// one of them makes the tree's context menu the only place to learn it
	// exists -- or to discover that a row will not move because of it.
	//
	// Ticking it here pins to the address in the box above, which is the
	// address OK is about to write. The context menu pins to the page actually
	// showing, because there it has no box to read. One rule underneath both:
	// locking pins to the url the node ends up with.
	auto *locked = new QCheckBox(
	  n->is_folder() ? "Keep this folder where it is"
	                  : "Keep this tab on this page, and in this place", &dlg);
	locked->setObjectName("properties_locked");
	locked->setChecked(n->locked);
	locked->setToolTip(n->is_folder()
	                       ? "A locked folder cannot be dragged, reordered, or "
	                         "moved by the reorganizer."
	                       : "A locked tab keeps its page -- browsing opens a "
	                         "sub-tab below it -- and cannot be moved.");

	form->addRow("Title", title);
	// A folder has no address. Left out of the form the edit was still a child
	// of the dialog, drawn at its top-left over the title with its placeholder
	// showing (reported 2026-11-04), so it is hidden as well as unlisted.
	if (!n->is_folder())
		form->addRow("Address", url);
	else
		url->hide();
	form->addRow("Tags", tags);
	form->addRow("Locked", locked);
	form->addRow("Id", id);
	// In the person's own date format: these are read, not parsed, and the
	// ISO form with its `T` was a timestamp rather than a date. The tree
	// file keeps ISO, which is where something parses it.
	const QLocale here = QLocale::system();
	form->addRow("Added", new QLabel(here.toString(n->created, QLocale::ShortFormat), &dlg));
	form->addRow("Last seen", new QLabel(here.toString(n->last_seen, QLocale::ShortFormat), &dlg));

	// **Where this tab had been, when it was imported from another browser.**
	//
	// Shown here rather than in the tree because it is the answer to a
	// question nobody asks often: the row already says how many pages are
	// behind this one, and this is where somebody goes when they want to know
	// *which*. A read-only list, because it is a record -- there is nothing to
	// edit and nothing that would be true if it were edited.
	//
	// Absent entirely when there is none, which is the usual case: an empty
	// box captioned "History" tells a person their tab has lost something,
	// when in fact it never had one.
	// Set by the list below, acted on after `exec` returns. **Not emitted from
	// inside the dialog**: that runs while a modal event loop is still on the
	// stack, so the shell would build a view and start a load underneath one --
	// the same re-entrancy the locked-tab sub-tab path avoids by queueing.
	QUrl chosen_from_history;
	QListWidget *history = nullptr;
	if (!n->history.is_empty()) {
		history = new QListWidget(&dlg);
		history->setObjectName("properties_history");
		history->setAlternatingRowColors(true);
		// Four rows of it. The list can hold hundreds -- one imported tab here
		// had ninety -- and a dialog that grows to fit its longest field is
		// one that goes off the bottom of the screen for the tab that most
		// needs reading.
		history->setMaximumHeight(4 * history->fontMetrics().height() + 24);
		for (int i = 0; i < n->history.entries.size(); ++i) {
			const history_entry &e = n->history.entries.at(i);
			auto *row = new QListWidgetItem(e.title, history);
			row->setToolTip(e.url);
			// The url on the item, so a reordered or filtered list cannot hand
			// back the wrong one by index.
			row->setData(Qt::UserRole, e.url);
			if (i == n->history.index) {
				// Where the tab stands in its own past, marked rather than
				// merely selected: selection is the user's and is about to
				// move the moment they click anything.
				QFont f = row->font();
				f.setBold(true);
				row->setFont(f);
				row->setText(e.title + "  (this page)");
				history->setCurrentItem(row);
			}
		}
		connect(history, &QListWidget::itemActivated, &dlg,
		         [&chosen_from_history, &dlg](QListWidgetItem *item) {
			const QUrl u(item->data(Qt::UserRole).toString());
			if (!u.isValid() || u.isEmpty())
				return;
			// Rejected rather than accepted: opening a page out of the record
			// is not a reason to write the form back, and leaving the dialog
			// up over the tab that just appeared hides the thing the click
			// asked for.
			chosen_from_history = u;
			dlg.reject();
		});
		auto *caption = new QLabel(
		  QString("%1 %2, %3 back and %4 ahead. Double-click to open one below "
		           "this tab.")
		      .arg(n->history.entries.size())
		      .arg(n->history.entries.size() == 1 ? "page" : "pages")
		      .arg(n->history.back_count())
		      .arg(n->history.forward_count()), &dlg);
		caption->setWordWrap(true);
		form->addRow("History", history);
		form->addRow(QString(), caption);
	}

	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok |
	                                      QDialogButtonBox::Cancel, &dlg);
	connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	form->addRow(buttons);

	if (dlg.exec() != QDialog::Accepted) {
		if (!chosen_from_history.isEmpty())
			emit history_open_requested(n, chosen_from_history);
		return;
	}
	QStringList tag_list;
	for (const QString &t : tags->text().split(',', Qt::SkipEmptyParts))
		if (!t.trimmed().isEmpty())
			tag_list << t.trimmed();
	const QString url_before = n->url;
	m->update_node(n, title->text(), n->is_folder() ? n->url : url->text(),
	                tag_list);
	// After update_node, so the pin is the address just written rather than the
	// one the dialog opened on.
	m->set_locked(n, locked->isChecked());
	// A changed address is a request to go there. The tree has no engine, so
	// the shell loads it into the node's live view; a tab that is not open
	// needs nothing done, its stored url having just been updated and its next
	// activation loading from it. Emitted after set_locked so a lock applied in
	// the same edit has already pinned to this address -- the load then matches
	// the pin instead of tripping the locked-tab sub-tab redirect.
	if (!n->is_folder() && n->url != url_before)
		emit navigate_requested(n);
}

bool tab_tree_view::reordering_is_meaningful() const {
	// Asked of the proxy, now, rather than remembered from when the sort last
	// changed. A view with no sort proxy under it is in tree order by
	// definition, so reordering means what it says.
	if (auto *proxy = qobject_cast<tree_sort_proxy *>(model()))
		return proxy->in_tree_order();
	return true;
}

namespace {

int depth_of(QModelIndex i) {
	int d = 0;
	while ((i = i.parent()).isValid())
		++d;
	return d;
}

}  // namespace

bool tab_tree_view::drop_gap(const QPoint &pos, QModelIndex *parent, int *row,
                             QRect *line) const {
	QAbstractItemModel *m = model();
	if (!m || !reordering_is_meaningful())
		return false;
	// The rows either side of the gap: `above` is the row the gap is under,
	// `below` the one it is over (none at the end of the tree).
	QModelIndex above, below;
	// **The row at this height, in the title column.** The history count
	// has a column of its own at the right, and a row taken from there has
	// its left edge there too, which would make every level the deepest.
	const QModelIndex at_y = indexAt(QPoint(columnViewportPosition(0) + 1, pos.y()));
	const QModelIndex hit = at_y.isValid() ? at_y.siblingAtColumn(0) : at_y;
	if (hit.isValid()) {
		const QRect r = visualRect(hit);
		// Qt's own margin (`QAbstractItemViewPrivate::position`), so the gap
		// is where Qt's line would have been drawn.
		const int margin = qBound(2, qRound(qreal(r.height()) / 5.5), 12);
		if (pos.y() - r.top() < margin) {
			below = hit;
			above = indexAbove(hit);
		} else if (r.bottom() - pos.y() < margin) {
			above = hit;
			below = indexBelow(hit);
		} else {
			return false;   // on a row: into it, Qt's answer
		}
	} else {
		// Under the last row, or nowhere a row is.
		const int n = m->rowCount(rootIndex());
		if (n == 0)
			return false;
		QModelIndex last = m->index(n - 1, 0, rootIndex());
		while (isExpanded(last) && m->rowCount(last) > 0)
			last = m->index(m->rowCount(last) - 1, 0, last);
		if (pos.y() <= visualRect(last).bottom())
			return false;
		above = last;
	}
	if (!above.isValid())
		return false;
	// The levels the gap belongs to run from the row below's (or the top) to
	// the row above's. One level is no choice: Qt's answer is that one.
	const int deepest = depth_of(above);
	const int shallowest = below.isValid() ? depth_of(below) : 0;
	if (shallowest >= deepest)
		return false;
	// The pointer's distance from the left picks the level: each indent step
	// is one level, measured from where the row above starts.
	const int step = qMax(1, indentation());
	const int origin = visualRect(above).left() - deepest * step;
	const int wanted = qBound(shallowest, (pos.x() - origin) / step, deepest);
	// After the row above's ancestor at that level, as its next sibling.
	QModelIndex after = above;
	for (int d = deepest; d > wanted; --d)
		after = after.parent();
	if (parent)
		*parent = after.parent();
	if (row)
		*row = after.row() + 1;
	if (line) {
		const int y = visualRect(above).bottom();
		const int x = visualRect(after).left();
		*line = QRect(QPoint(x, y), QPoint(viewport()->width() - 1, y));
	}
	return true;
}

void tab_tree_view::dragLeaveEvent(QDragLeaveEvent *event) {
	m_gap_line = QRect();
	QTreeView::dragLeaveEvent(event);
	viewport()->update();
}

void tab_tree_view::dropEvent(QDropEvent *event) {
	const QRect line = m_gap_line;
	m_gap_line = QRect();
	QModelIndex parent = m_gap_parent;
	int row = m_gap_row;
	// Asked again at the drop rather than trusted from the last move: a
	// drop can arrive with no move after the last change under it.
	if (line.isNull() || !drop_gap(event->position().toPoint(), &parent, &row, nullptr)) {
		QTreeView::dropEvent(event);
		return;
	}
	// What `QAbstractItemView::dropEvent` does, at this parent and row.
	if (model()->dropMimeData(event->mimeData(), event->dropAction(), row, 0, parent))
		event->acceptProposedAction();
	stopAutoScroll();
	setState(NoState);
	viewport()->update();
}

void tab_tree_view::paintEvent(QPaintEvent *event) {
	if (m_gap_line.isNull()) {
		QTreeView::paintEvent(event);
		return;
	}
	// Qt's full-width line says nothing about the level, so it is left out
	// and this one, drawn from the level's indent, is drawn instead.
	setDropIndicatorShown(false);
	QTreeView::paintEvent(event);
	setDropIndicatorShown(true);
	QPainter p(viewport());
	p.setPen(QPen(palette().color(QPalette::Highlight), 2));
	p.drawLine(m_gap_line.topLeft(), m_gap_line.topRight());
}

void tab_tree_view::dragMoveEvent(QDragMoveEvent *event) {
	QTreeView::dragMoveEvent(event);
	const QRect was = m_gap_line;
	QModelIndex parent;
	m_gap_line = QRect();
	if (drop_gap(event->position().toPoint(), &parent, &m_gap_row, &m_gap_line) &&
	    model()->canDropMimeData(event->mimeData(), event->dropAction(),
	                             m_gap_row, 0, parent)) {
		m_gap_parent = parent;
		event->accept();
	} else {
		m_gap_line = QRect();
	}
	if (m_gap_line != was)
		viewport()->update();
	if (reordering_is_meaningful())
		return;
	// Sorted by something other than the tree's own order: a drop *onto* a
	// folder still means "put it in here" and is left alone, while a drop
	// between two rows is refused -- no indicator, no drop. Refusing the
	// gesture is kinder than accepting it and putting the row somewhere the
	// next re-sort will move again.
	const DropIndicatorPosition where = dropIndicatorPosition();
	if (where == QAbstractItemView::AboveItem || where == QAbstractItemView::BelowItem)
		event->ignore();
}
