#pragma once

#include <functional>
#include <QUrl>

#include <QStringList>
#include <QPoint>

class QTimer;
#include <QElapsedTimer>
#include <QTreeView>

class QLabel;

class tab_tree_model;
class tree_sort_proxy;
struct node;

// The tree, with the drag-and-drop policy that only it can enforce.
//
// **Why a subclass rather than configuration on a plain QTreeView.** Dropping
// *between* two rows is a position, and a position only means anything in tree
// order -- sorted by title the row jumps back on the next re-sort, which reads
// as the app ignoring you. Something has to refuse that gesture, and the view
// is the only object that can: the model cannot see which sort is active, and
// the proxy cannot see where the pointer is.
//
// The first arrangement had the model hold a `reorder_allowed` flag that the
// shell set from the sort combo -- two calls that had to be kept in step by
// hand, so any other route to changing the sort (a settings restore, a
// shortcut, a test) would leave the model believing a stale answer. That is the
// same shape as every "wired but never exercised" defect in this project's
// history. The flag is gone: the answer is derived from the proxy at the moment
// of the gesture, so there is nothing to keep in sync.
// How wide the drawer's grip is, which runs down the inside of its right edge.
// Here because the row's delete button has to stand clear of it.
constexpr int k_drawer_grip_width = 14;

class tab_tree_view : public QTreeView {
	Q_OBJECT
public:
	explicit tab_tree_view(QWidget *parent = nullptr);

	// Rename, in the sense a file manager means it: the properties of one node.
	// Public because it has more than one way in -- the context menu, and F2,
	// which is what a hand reaches for. A shell wanting it on a toolbar would
	// use the same entry.
	void edit_properties(node *n);
	// Ask which folder to move a node into, by path, and move it. Public for
	// the same reason as the others: a test presses what a person presses.
	void choose_folder_for(node *n);
	// Ask before removing a node, and remove it if the answer is yes. Public
	// because both ways of asking for a deletion -- this view's context menu
	// and the window's Edit menu, which also owns the Delete key -- must put
	// the same question. Returns whether anything was removed.
	bool confirm_and_remove(node *n, bool clear_current = false);
	// The page in the row beside `going`, as the rows are shown: the next one
	// below them, else the nearest above. Folders are passed over, and so is
	// anything inside `going`. Null when no page is left.
	node *page_beside(const QList<node *> &going) const;
	// Delete the whole current selection (the tree is ExtendedSelection), each
	// subtree reopenable, behind one confirmation. Falls back to the single
	// question for a lone selection. Returns whether anything was removed.
	bool confirm_and_remove_selection();
	// Duplicate the whole current selection, covered descendants dropped.
	// Returns how many copies were made.
	int duplicate_selection();

	// Make `n` the current row: expanded to, highlighted, scrolled into view.
	//
	// Opening a tab and highlighting it are one act from where the user sits,
	// and they were two here -- nothing set the current row when a tab opened,
	// so the highlight stayed wherever it was last clicked. More than cosmetic:
	// the shell reads the highlight to decide where a *new* tab goes, so a tab
	// opened by any route but a click filed the next one under the wrong parent.
	void show_node(node *n);

	// Add beside what was right-clicked -- into a folder, or next to a tab --
	// and reveal only the new row.
	//
	// **Public because the menu that held this code is a modal `exec()`**, so
	// the behaviour was unreachable by any test: the two bodies sat after
	// `menu.exec()` in `show_menu` and nothing could call them. Returns the
	// node so a caller can rename or open it, as the menu does.
	node *add_tab_here(node *at);
	node *add_folder_here(node *at);

	// **The row menu for a node, at a point on the screen**, for a list that
	// shows the same nodes elsewhere -- the flat list (sec 5.2) has no menu
	// of its own, so it offers this one rather than a second copy of it.
	// `n` null is the empty-space menu.
	void show_menu_for(node *n, const QPoint &global);

	// **Scroll to the tab you are on.**
	//
	// The tree keeps whatever scroll position it was left at, which is right
	// while somebody is reading it and wrong the moment it is shown again:
	// measured with 40 tabs and the current one at #35, opening the drawer
	// put the current row at y=665 in a viewport 493 tall, so a phone showed
	// its tab tree scrolled to somewhere the tab in front of you is not.
	//
	// `reopen_folders` ended with a block like this and calls this instead,
	// so the rule lives in one place rather than at each site that shows the
	// tree. **It scrolls to `currentIndex`, not to `m_current_id`** -- that
	// member is captured before a model rebuild and cleared on every call, so
	// it says what was current then rather than what is current now, and the
	// first version of this returned early whenever no rebuild had happened.
	void reveal_current();

	// **Keeps folders open across a model reset.** Several operations rebuild
	// the model wholesale -- a drop, a load, a mirror swap -- and a reset tells
	// the view that everything it knew is void, so it collapses the lot. After
	// moving one tab between folders the whole tree folded up, which made drag
	// and drop unusable for anything past the first gesture.
	//
	// Done here rather than by teaching six call sites to emit fine-grained row
	// signals: which folders are open is the *view's* state, not the model's,
	// and a fix in the view covers resets that have not been written yet.
	// Nodes are remembered by id, so it works whether a reset moved the
	// existing nodes or replaced them all.
	void setModel(QAbstractItemModel *m) override;

	// **Whether a delete asks first.** Off by default: a delete is undoable
	// now (Edit > Undo Delete, and the Undo the status bar offers), and a
	// question before every one is a toll on the common case paid to guard
	// the rare one. The shell sets it from Settings.
	void set_ask_before_delete(bool on) { m_ask_before_delete = on; }
	bool ask_before_delete() const { return m_ask_before_delete; }
	// Where a row's delete button is drawn, in viewport coordinates; empty
	// for a row that does not show one. Public so a test presses what a
	// person presses.
	QRect delete_button_rect(const QModelIndex &index) const;

	// **Where a drop between rows goes, when the rows are at two depths.**
	// Under the last row of a folder the gap belongs to the folder and to
	// every level above it at once, and Qt answers from a few pixels of
	// height: the bottom of the last row is the folder, the top of the row
	// after it is that row's level, and the space under the whole tree is the
	// top level -- one line across the full width for all of them. So a tab
	// dragged to the end of a nested folder went to the top level (the
	// holder, 2026-12-12). Here the pointer's distance from the left picks
	// the level, as an outliner does, and the line is drawn from that indent.
	//
	// True, with the parent and row to drop at (the view's model) and the line
	// to draw, only for a gap of that kind at `pos` (viewport coordinates);
	// false where Qt's own answer is the only one there is. Public so a test
	// asks what a drag asks.
	bool drop_gap(const QPoint &pos, QModelIndex *parent, int *row,
	              QRect *line) const;

protected:
	void dragLeaveEvent(QDragLeaveEvent *event) override;
	void dropEvent(QDropEvent *event) override;
	void paintEvent(QPaintEvent *event) override;
	bool eventFilter(QObject *o, QEvent *e) override;
	void drawRow(QPainter *painter, const QStyleOptionViewItem &option,
	             const QModelIndex &index) const override;
	void mouseMoveEvent(QMouseEvent *event) override;
	void mousePressEvent(QMouseEvent *event) override;
	void leaveEvent(QEvent *event) override;
	bool viewportEvent(QEvent *event) override;

#ifdef Q_OS_ANDROID
	// **The tab menu, on a device with no right button.** Everything done to a
	// tab -- rename, new folder, lock, forget -- arrives through
	// `customContextMenuRequested`, which a finger never raises, so the tree
	// was read-only on a phone.
	//
	// Qt's plugin has `QT_ANDROID_ENABLE_RIGHT_MOUSE_FROM_LONG_PRESS` and it
	// was tried first, on the reasoning that reusing the desktop's path beats
	// a second one. Reported back: the menu came on a *double tap* rather than
	// a hold, and appeared where it was not wanted. So it is done here
	// instead, where it applies to this widget and cannot surprise the page or
	// the address bar.
	//
	// A hold that *moves* is a drag and not a menu, which is why the timer is
	// cancelled on movement rather than only on release -- the tree's
	// drag-and-drop has to keep working, and it is the same gesture up to the
	// point where a finger travels.
	QTimer *m_hold = nullptr;
	QPoint  m_hold_at;
#endif
	bool m_ask_before_delete = false;
	// The gap the drag in progress is over, set by `dragMoveEvent` from
	// `drop_gap` and spent by the drop; an empty line means Qt's own.
	QPersistentModelIndex m_gap_parent;
	int                   m_gap_row = -1;
	QRect                 m_gap_line;
	// The row under the pointer, whose delete button is drawn.
	QPersistentModelIndex m_hover;
	QElapsedTimer         m_since_x;   // Android: since the X last deleted a row
	// The row a delete button belongs on: the hovered one, or on a device
	// with no hover the current one.
	bool shows_delete_button(const QModelIndex &index) const;

public:

	// Asked before rows are deleted, past the question of Settings: what is
	// open in them may object. The rows are looked up again after it.
	void set_may_delete(std::function<bool(const QList<node *> &)> may) { m_may_delete = std::move(may); }

private:
	bool may_delete(const QList<node *> &going) const;
	std::function<bool(const QList<node *> &)> m_may_delete;

signals:
	// The two things the menu offers that this view cannot do itself: opening a
	// tab needs an engine and a stacked widget, suspending it needs the state
	// store. Everything else on the menu -- duplicate, new folder, delete,
	// properties -- is the model's own business and is done here.
	void open_requested(node *n);
	// Hand this address to another application. The view cannot do it: on
	// Android it is an intent through the activity, on desktop the system's
	// default handler, and neither is a tree's business.
	void open_externally_requested(node *n);
	// The address in a private window of its own (project.md #private-window).
	void open_privately_requested(node *n);
	// Beside the page in front (project.md #side-by-side).
	void open_beside_requested(node *n);
	void suspend_requested(node *n);
	// Pin or unpin, and it goes to the shell for one reason: locking means
	// "keep *this* page", the one showing right now, and only the shell can see
	// which page that is. A non-locked node's stored url follows the page, but
	// the live view is still what knows the exact address -- fragment and all --
	// at the instant the lock is applied.
	void lock_requested(node *n);
	// One entry from a tab's imported history, opened as a **sub-tab** of the
	// row it belongs to (sec 5.5). The shell, for the same reason as the rest
	// of these: making a tab needs an engine and a stacked widget. A sub-tab
	// rather than a navigation because the record is the point -- sending the
	// row itself back into its own past would rewrite the address the record
	// exists to preserve.
	void history_open_requested(node *parent, const QUrl &url);
	// The address in the properties dialog was changed. The tree has no engine
	// to load it, so the shell does: into the node's live view if it has one,
	// and nothing when the tab is not open, its stored url having just been
	// updated and its next activation loading from it.
	void navigate_requested(node *n);
	// Something was deleted, so the shell can offer to undo it. `what` names
	// it: the title of a lone row, or a count.
	void deleted(const QString &what);
	// Rows are about to go, for what has to be asked while they are there.
	void about_to_delete(const QList<node *> &going);

public:
	// **Hold the folds across a search, and give them back afterwards.**
	// Searching expands everything so matches are visible, which used to be
	// the end of whatever the person had folded: nothing put it back when the
	// box emptied. Holding is idempotent, so every keystroke of a search does
	// not overwrite the state the first one saved.
	void hold_folds_for_search();
	void release_folds_after_search();
	// The folds as the person left them: the held set while a search or a
	// Show filter has everything expanded, else what is open now. What a
	// saved view.ini should record, since the expansion a filter makes is
	// the filter's, not theirs.
	QStringList folds_to_keep() const {
		return m_folds_held ? m_pre_search_ids : expanded_ids();
	}

	// **Reveal these rows and the folders above them, and nothing else.**
	// `show_node` is the single-row version and also moves the selection;
	// this is for the operations that create several rows at once and want
	// them visible without unfolding the rest of the tree.
	void reveal_ids(const QStringList &ids);

	// Why a list of tabs is empty, in words: none at all, or which narrowing
	// -- the search, the Show choice, or both -- left nothing. Shared with
	// the flat list, which is narrowed by the same two.
	static QString empty_text(bool has_tabs, bool by_kind, bool by_text);

protected:
	// Where the file-manager gestures are actually decided.
	void dragMoveEvent(QDragMoveEvent *event) override;

private:
	// Says why the tree is empty, which is not always the same reason.
	void update_empty_state();

	void remember_open_folders();
	void reopen_folders();
	// The walk and the re-expansion, each written once. `remember_open_folders`
	// and the search hold below are two callers of the same pair, which is why
	// the parents-before-children retry lives here rather than in both.
	QStringList expanded_ids() const;
	void expand_ids(const QStringList &ids);
	QModelIndex view_index(node *n) const;
	node *node_at_index(const QModelIndex &idx) const;
	QList<node *> selected_nodes() const;

	QLabel     *m_empty = nullptr;
	QStringList m_open_ids;
	// **The folds as they were before a search, kept apart from
	// `m_open_ids`.** That one is overwritten by every model reset, and a
	// search outlives a reset -- so sharing it would lose what the person had
	// folded the moment anything rebuilt the tree.
	QStringList m_pre_search_ids;
	bool        m_folds_held = false;
	QString     m_current_id;

	// Whether a drop *between* rows would mean anything right now.
	bool reordering_is_meaningful() const;

	tab_tree_model *source_model() const;
	node *node_at(const QPoint &pos) const;
	void show_menu(const QPoint &pos);

protected:
	void keyPressEvent(QKeyEvent *event) override;
};
