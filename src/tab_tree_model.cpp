#include "tab_tree_model.h"

#include "address_input.h"
#include "tree_invariants.h"
#include "node.h"
#include "tree_outline.h"
#include "tree_diff.h"

#include <QMimeData>
#include <functional>
#include <QApplication>
#include <QStyle>
#include <QFont>
#include <QBrush>
#include <QColor>
#include <QIcon>
#include <QPainter>
#include <QPixmap>
#include <QPolygonF>

tab_tree_model::tab_tree_model(QObject *parent)
  : QAbstractItemModel(parent) {
	m_root = new node;
	m_root->id   = "root";
	m_root->type = node_type::folder;
}

tab_tree_model::~tab_tree_model() {
	delete m_root;  // deletes the whole tree recursively (node dtor)
	for (const closed_entry &c : m_closed)
		delete c.tree;
}

// A padlock in the corner of whatever icon the row already had.
//
// **The desktop's own lock, where there is one.** The first version drew the
// shape by hand, on the reasoning that QStyle has no lock among its standard
// icons and a bundled image would need one per scale factor. Photographing it
// settled that: at the 16px a tree row actually gets, the shackle had about two
// pixels to exist in and vanished, the white outline disappeared against a
// light background, and what reached the screen was a dark blob. An emblem
// theme designers drew *for* 16px reads at 16px, which is the whole difference.
//
// The hand-drawn shape stays as the fallback for a machine with no icon theme:
// a light fill with a dark stroke, which is an outlined shape and therefore
// reads on either background. The first version was a white outline with no
// fill and vanished against a light tree -- and the reasoning that replaced it,
// "the tree's background is light", was itself wrong: this desktop's portal
// answers *prefer dark*, and every screenshot that had been used to judge the
// icon was taken in a light palette no user here sees, because the drivers
// applied no scheme at all. An outline needs neither assumption.
//
// The base icon is kept underneath instead of replaced, so a locked folder
// still reads as a folder and a locked tab as a tab. Locking is a property of
// a row, not a kind of row.
// What a desktop icon theme is likely to call a lock, most specific first.
// `emblem-*` is the freedesktop namespace for exactly this -- a mark placed on
// another icon -- and the rest are the fallbacks a theme without one tends to
// have. A theme with none of them gets the drawn shape below.
static const char *const k_lock_icon_names[] = {
	"emblem-locked", "object-locked", "system-lock-screen", "lock",
	"changes-prevent",
};

static QIcon with_padlock(const QIcon &base) {
	const int side = 16;
	QPixmap pm = base.pixmap(side, side);
	if (pm.isNull())
		return base;

	// Bottom-right, at 60% of the tile: big enough to be a shape rather than a
	// speck, small enough that the icon underneath is still identifiable.
	const int mark = qMax(9, pm.height() * 3 / 5);
	const QRect corner(pm.width() - mark, pm.height() - mark, mark, mark);

	QIcon lock;
	for (const char *name : k_lock_icon_names) {
		if (QIcon::hasThemeIcon(name)) {
			lock = QIcon::fromTheme(name);
			break;
		}
	}

	QPainter p(&pm);
	p.setRenderHint(QPainter::Antialiasing, true);
	p.setRenderHint(QPainter::SmoothPixmapTransform, true);

	if (!lock.isNull()) {
		p.drawPixmap(corner, lock.pixmap(mark, mark));
	} else {
		const qreal w = mark * 0.72;
		const QRectF body(pm.width() - w - 0.5, pm.height() - mark * 0.55 - 0.5,
		                   w, mark * 0.55);
		const qreal shackle = body.width() * 0.32;
		p.setPen(QPen(QColor(20, 20, 20), 1.0));
		p.setBrush(Qt::NoBrush);
		p.drawArc(QRectF(body.center().x() - shackle, body.top() - shackle,
		                  shackle * 2, shackle * 2), 0, 180 * 16);
		p.setBrush(QColor(250, 250, 250));
		p.drawRoundedRect(body, 1.0, 1.0);
	}
	p.end();

	return QIcon(pm);
}

// A speaker in the other corner, for the row sound is coming from: which of
// forty tabs it is, is otherwise found by opening them one by one.
static QIcon with_speaker(const QIcon &base) {
	QPixmap pm = base.pixmap(16, 16);
	if (pm.isNull())
		return base;
	QPainter p(&pm);
	p.setRenderHint(QPainter::Antialiasing, true);
	// Drawn rather than the theme's, whose volume icons are one thin colour
	// made for a panel: light on dark, and so seen on any row and any icon.
	p.setPen(Qt::NoPen);
	p.setBrush(QColor(30, 30, 30));
	p.drawRoundedRect(QRectF(0, 5, 11, 11), 2, 2);
	p.setBrush(QColor(255, 255, 255));
	p.drawPolygon(QPolygonF{ QPointF(1.5, 9), QPointF(3.5, 9), QPointF(6, 6.5), QPointF(6, 14.5), QPointF(3.5, 12),
	                         QPointF(1.5, 12) });
	p.setBrush(Qt::NoBrush);
	p.setPen(QPen(QColor(255, 255, 255), 1.2));
	p.drawArc(QRectF(4.5, 7.5, 5, 6), -60 * 16, 120 * 16);
	p.end();
	return QIcon(pm);
}

static void index_subtree(node *n, QHash<QString, node *> &map) {
	for (node *c : n->children) {
		map.insert(c->id, c);
		index_subtree(c, map);
	}
}

// A node's `order` is its position in its parent's child list, written down.
// Keep the two in step at the point the list changes.
//
// It used to be set once, at creation, from `parent->children.size()` -- one
// past the highest, which is true only while nothing has *left* the list. A
// delete and a drag-out each leave a gap in the numbering without leaving one
// in the count, so the next node added collides with a sibling that is still
// there; three siblings were measured holding order 2. Two rows with the same
// order are not in the wrong order, they have *no* order: `lessThan` reports
// them equal, and the reorganizer's diff reads the tie as a move nobody made.
static void renumber(node *parent) {
	if (!parent)
		return;
	for (int i = 0; i < parent->children.size(); ++i)
		parent->children[i]->order = i;
}

void tab_tree_model::reindex() {
	m_id_index.clear();
	index_subtree(m_root, m_id_index);
}

bool tab_tree_model::load(const QString &path) {
	node *fresh = tree_outline::load(path, &m_last_flattened, &m_last_unparsed);
	if (!fresh)
		return false;
	beginResetModel();
	delete m_root;
	m_root = fresh;
	m_path = path;
	reindex();
	// Indexed first, so `unused_id` is answering about this tree rather than
	// the one just deleted, and again afterwards because a reminted id is not
	// the one the index holds. Twice is nothing here -- load is not a hot path
	// -- and doing it in the other order silently reserves names from a tree
	// that no longer exists.
	m_last_reminted = remint_repeats(m_root);
	if (m_last_reminted > 0)
		reindex();
	// **The one place untrusted input becomes the tree, and the checker was
	// never pointed at it.** `tree_invariants::check` is called from four test
	// suites and from nowhere in `src/` -- so the instrument written for
	// exactly this question was not asking it where the answer comes from
	// outside the program. The duplicate ids repaired above were reported by
	// it on the first try, having been invisible to `unparsed` and
	// `flattened`.
	//
	// Counted and warned rather than refused: refusing would lose every tab
	// to report a structural complaint, which is the trade the depth clamp and
	// the partial read both decline. The count is what a test can assert on --
	// a warning alone would have been a line nobody reads, since the suites'
	// message handler counts warnings only inside the one section that resets
	// and checks it.
	//
	// **What it can still catch is a class nobody has anticipated**, and that
	// is the honest description. With ids repaired above, no file this reader
	// accepts produces a violation: depth is clamped, order and parent are
	// assigned by the loader, and a mirror mark is never written to a file.
	// The control is the repair removed -- then a copied block of lines loads
	// with two violations and this says so.
	const auto inv = tree_invariants::check(m_root);
	m_last_violations = inv.problems.size();
	if (!inv.ok)
		qWarning("tree: %s loaded with %s", qPrintable(path),
		          qPrintable(inv.summary()));
	endResetModel();
	return true;
}

bool tab_tree_model::save(const QString &path) const {
	return tree_outline::save(path.isEmpty() ? m_path : path, m_root);
}

node *tab_tree_model::node_for_index(const QModelIndex &index) const {
	if (!index.isValid())
		return m_root;
	return static_cast<node *>(index.internalPointer());
}

node *tab_tree_model::node_by_id(const QString &id) const {
	return m_id_index.value(id, nullptr);
}

QModelIndex tab_tree_model::index_for_node(node *n) const {
	if (!n || n == m_root)
		return {};
	return createIndex(n->row(), 0, n);
}

void tab_tree_model::refresh_node(node *n) {
	const QModelIndex idx = index_for_node(n);
	if (idx.isValid())
		emit dataChanged(idx, idx);
}

QModelIndex tab_tree_model::index(int row, int column, const QModelIndex &parent) const {
	if (!hasIndex(row, column, parent))
		return {};
	node *parent_node = node_for_index(parent);
	if (row < 0 || row >= parent_node->children.size())
		return {};
	return createIndex(row, column, parent_node->children.at(row));
}

QModelIndex tab_tree_model::parent(const QModelIndex &index) const {
	if (!index.isValid())
		return {};
	node *n = static_cast<node *>(index.internalPointer());
	node *parent_node = n ? n->parent : nullptr;
	if (!parent_node || parent_node == m_root)
		return {};
	return createIndex(parent_node->row(), 0, parent_node);
}

int tab_tree_model::rowCount(const QModelIndex &parent) const {
	if (parent.column() > 0)
		return 0;
	return node_for_index(parent)->children.size();
}

int tab_tree_model::columnCount(const QModelIndex &) const {
	// Two: the row, and how much history it brought with it.
	//
	// **A column rather than a suffix on the label**, which is where this
	// started. Appended to the title it was the first thing elision ate -- a
	// narrow tree panel showed `PDA / RetroGameHandhelds  - 6...`, cutting off
	// the one part that was not already obvious from the row. A column of its
	// own is sized to its contents and never elided, and the title elides
	// around it as it always did.
	return column_count;
}

// The count a row carries, or empty when it has nothing to say.
//
// Pages *behind* the tab, because that is the question people have -- unless
// there are none, in which case the ones ahead, because a tab at the start of
// its own history would otherwise say nothing and hide the fact that a record
// exists at all. Only ever one of the two: this is a hint that there is
// something to open, not a summary of it, and the properties dialog states
// both.
static QString history_count_text(const node *n) {
	if (const int behind = n->history.back_count(); behind > 0)
		return QString("%1 back").arg(behind);
	if (const int ahead = n->history.forward_count(); ahead > 0)
		return QString("%1 ahead").arg(ahead);
	return QString();
}

QVariant tab_tree_model::data(const QModelIndex &index, int role) const {
	if (!index.isValid())
		return {};
	node *n = static_cast<node *>(index.internalPointer());
	if (!n)
		return {};

	// The history column. Answered separately and narrowly: everything not
	// named here is deliberately empty, so the column carries no icon of its
	// own, no second tooltip, and nothing for a sort to catch hold of.
	if (index.column() == history_column) {
		const QString text = history_count_text(n);
		switch (role) {
			case Qt::DisplayRole:
				return text.isEmpty() ? QVariant() : text;
			case Qt::TextAlignmentRole:
				return QVariant(Qt::AlignRight | Qt::AlignVCenter);
			case Qt::ForegroundRole:
				// Muted whatever the row is: this is an annotation, and it
				// should not compete with the title for attention.
				return QBrush(QColor(140, 140, 140));
			case Qt::ToolTipRole:
				// The row's tooltip is its url, which says nothing about this.
				return text.isEmpty()
				         ? QVariant()
				         : QVariant("Where this tab had been. Open Properties "
				                     "(F2) to see the pages.");
			default:
				return {};
		}
	}

	switch (role) {
		case Qt::DisplayRole:
			return n->title.isEmpty() ? n->url : n->title;
		case Qt::ToolTipRole:
			return audible(n) ? tr("Playing sound\n%1").arg(n->url) : n->url;
		case Qt::DecorationRole: {
			QStyle *s = QApplication::style();
			QIcon base;
			if (!n->is_folder() && m_icon_source)
				base = m_icon_source(n);
			if (base.isNull())
				base = s->standardIcon(n->is_folder() ? QStyle::SP_DirIcon : QStyle::SP_FileIcon);
			if (audible(n))
				base = with_speaker(base);
			return n->locked ? with_padlock(base) : base;
		}
		case Qt::FontRole: {
			// Open (live) tabs are bold; suspended are italic.
			QFont f;
			if (n->type == node_type::open_tab)      f.setBold(true);
			if (n->type == node_type::suspended_tab) f.setItalic(true);
			return f;
		}
		case Qt::ForegroundRole:
			// Unopened links are muted; everything else default.
			if (n->type == node_type::unopened_tab)
				return QBrush(QColor(140, 140, 140));
			return {};
		case title_role:      return n->title;
		case url_role:        return n->url;
		case created_role:    return n->created;
		case last_seen_role:  return n->last_seen;
		case tree_order_role: return n->order;
		case node_type_role:  return static_cast<int>(n->type);
		case locked_role:     return n->locked;
		case tags_role:       return n->tags.join(QLatin1Char(','));
		default:              return {};
	}
}

void tab_tree_model::site_icon_changed(std::function<bool(const node *)> of) {
	for (node *n : std::as_const(m_id_index)) {
		if (n->is_folder() || !of(n))
			continue;
		const QModelIndex at = index_for_node(n);
		emit dataChanged(at, at, { Qt::DecorationRole });
	}
}

bool tab_tree_model::audible(const node *n) const {
	return n && m_audible.contains(n->id);
}

void tab_tree_model::set_audible(node *n, bool on) {
	if (!n || audible(n) == on)
		return;
	if (on)
		m_audible.insert(n->id);
	else
		m_audible.remove(n->id);
	const QModelIndex at = index_for_node(n);
	emit dataChanged(at, at, { Qt::DecorationRole, Qt::ToolTipRole });
}

tree_snapshot tab_tree_model::take_snapshot() const {
	return tree_diff::snapshot(m_root);
}

int tab_tree_model::restore_snapshot(const tree_snapshot &snap) {
	beginResetModel();
	const int n = tree_diff::restore(m_root, snap);
	reindex();
	endResetModel();
	return n;
}

int tab_tree_model::apply_reorganization(const QList<tree_change> &changes) {
	// Moves and new folders restructure whole subtrees at once, so a reset is
	// both simpler and safer here than a sequence of begin/endMoveRows calls --
	// and this runs once, on an explicit user action, not on a hot path.
	beginResetModel();
	const int applied = tree_diff::apply(m_root, changes);
	reindex();
	endResetModel();
	return applied;
}

// --- Moving nodes about ---------------------------------------------------

Qt::ItemFlags tab_tree_model::flags(const QModelIndex &index) const {
	Qt::ItemFlags f = QAbstractItemModel::flags(index);
	if (!index.isValid())
		return f | Qt::ItemIsDropEnabled;   // the root accepts drops
	node *n = node_for_index(index);
	f |= Qt::ItemIsDragEnabled;

	// **A tab can contain something now**, which reverses the rule this used to
	// state. The old one said only a folder may be a drop target, on the
	// grounds that dropping onto a tab would have to mean "beside it" and a
	// gesture meaning one thing on one row and another on the next is one
	// people stop trusting. That reasoning was right and its premise is gone:
	// sub-tabs (sec 5.5) make "inside a tab" a real place, so the gesture is the
	// same everywhere -- onto a row puts it under that row.
	f |= Qt::ItemIsDropEnabled;

	// A locked node does not move (sec 5.5). Refusing the drag here is what makes
	// that visible rather than surprising: the row simply does not lift, so
	// nobody carries it across the tree and discovers at the drop that it was
	// pinned. `dropMimeData` refuses it as well, since a drag is not the only
	// way a move can be asked for.
	if (n && n->locked)
		f &= ~Qt::ItemIsDragEnabled;
	return f;
}

Qt::DropActions tab_tree_model::supportedDropActions() const {
	return Qt::MoveAction | Qt::CopyAction;
}

QStringList tab_tree_model::mimeTypes() const {
	// Our own type, carrying ids rather than urls. An id is what the state
	// blob and the outline file are keyed by, so moving by id keeps a tab's
	// history and suspended state attached to it; moving by url would quietly
	// produce a new tab that had forgotten where it had been.
	return { QStringLiteral("application/x-hydra-node-ids"),
		       QStringLiteral("text/uri-list") };
}

QMimeData *tab_tree_model::mimeData(const QModelIndexList &indexes) const {
	QStringList ids, urls;
	for (const QModelIndex &i : indexes) {
		if (i.column() != 0)
			continue;   // one entry per row, not per column
		if (node *n = node_for_index(i)) {
			ids << n->id;
			if (!n->url.isEmpty())
				urls << n->url;
		}
	}
	if (ids.isEmpty())
		return nullptr;
	auto *m = new QMimeData;
	m->setData("application/x-hydra-node-ids", ids.join('\n').toUtf8());
	// And as plain urls, so a tab can be dragged to any other application that
	// takes one. Costs two lines and is the difference between a tree that
	// talks to the desktop and one that only talks to itself.
	if (!urls.isEmpty())
		m->setText(urls.join('\n'));
	return m;
}

bool tab_tree_model::is_ancestor_of(const node *maybe_ancestor, const node *n) const {
	for (const node *p = n; p; p = p->parent)
		if (p == maybe_ancestor)
			return true;
	return false;
}

QString tab_tree_model::unused_id(const QString &like) const {
	return unused_id(like, QSet<QString>());
}

// `also_taken` is for a caller holding ids the index does not: a subtree being
// re-minted before it is grafted, where the index cannot answer for the names
// the walk has already handed out. Empty for everybody else.
QString tab_tree_model::unused_id(const QString &like,
                                   const QSet<QString> &also_taken) const {
	// Keep the shape of the id it came from -- they are short and opaque, and a
	// copy of `a1` reading `a1-2` stays readable in the outline file a person
	// may well open in an editor.
	//
	// Terminates because both sets are finite: `n` is unbounded, so some
	// `like-n` is in neither.
	for (int n = 2; ; ++n) {
		const QString candidate = QString("%1-%2").arg(like).arg(n);
		if (!m_id_index.contains(candidate) && !also_taken.contains(candidate))
			return candidate;
	}
}

static node *deep_copy(const node *src, tab_tree_model *model,
                        const std::function<QString(const QString &)> &fresh,
                        bool keep_state = false) {
	node *c = new node;
	c->id       = fresh(src->id);
	c->type     = src->type;
	c->title    = src->title;
	c->url      = src->url;
	c->created  = src->created;
	c->last_seen = src->last_seen;
	c->tags     = src->tags;
	// **The row's place among its siblings, which nothing downstream rebuilds
	// for a clone.** `order` was simply absent from this list, so every copied
	// child carried the default 0 -- and the only renumbering any caller does
	// is of the list the clone is inserted INTO, never of the clone's own
	// interior. A reopened or duplicated folder therefore came back with all
	// of its children recording order 0.
	//
	// `tree_invariants` names that: `order` "is what tree-order sorting
	// compares on and what the reorganizer diffs, so a stored value that
	// disagrees with the list is two answers to one question -- and the sort
	// has no defined result for a tie". So a reopened folder's children sorted
	// arbitrarily and a reorganisation diff read the ties as moves nobody
	// made.
	//
	// Copied rather than recomputed because the source is well formed by that
	// same invariant, and copying keeps this function what it is: one decision
	// per field, with a reason.
	c->order    = src->order;
	// Copied, for the same reason `tags` is and the state blob is not: it
	// describes the *address*, not a live view of it. This is also the one
	// path that matters most -- dragging a tab out of the Firefox or Chromium
	// mirror is a `deep_copy`, and it is the only moment the imported history
	// has to cross into the tree or it is lost with the mirror.
	c->history  = src->history;
	// **Not** a copy of the open/suspended state. A copied tab is a second
	// bookmark of the same address, not a second live view of it: the state
	// blob belongs to the id it was written under, and duplicating the id is
	// exactly what `unused_id` exists to prevent.
	if (c->type == node_type::open_tab || c->type == node_type::suspended_tab)
		c->type = node_type::unopened_tab;
	// Not a copy of `locked` or `renamed` for a duplicate or a mirror drag:
	// both say something a person decided about *that* row, and a copy nobody
	// has pinned yet starts unpinned (sec 5.5). A *restore* is the exception --
	// it is the same row coming back, so `keep_state` carries them across.
	if (keep_state) {
		c->locked  = src->locked;
		c->renamed = src->renamed;
	}
	for (const node *k : src->children) {
		node *kid = deep_copy(k, model, fresh, keep_state);
		kid->parent = c;
		c->children << kid;
	}
	return c;
}

bool tab_tree_model::dropMimeData(const QMimeData *data, Qt::DropAction action,
                                   int row, int column, const QModelIndex &parent) {
	Q_UNUSED(column);
	if (!data || action == Qt::IgnoreAction)
		return false;
	if (!data->hasFormat("application/x-hydra-node-ids"))
		return false;

	node *target = parent.isValid() ? node_for_index(parent) : m_root;
	if (!target)
		return false;

	const QStringList ids =
	  QString::fromUtf8(data->data("application/x-hydra-node-ids")).split('\n');

	QList<node *> moving;
	for (const QString &id : ids) {
		node *n = m_id_index.value(id);
		if (!n)
			continue;
		// A folder cannot be dropped inside itself: the tree would become a
		// ring, the outline writer would recurse forever, and every node below
		// the drag would vanish from the file. The reorganizer refuses the same
		// move for the same reason (sec 9.4) and this is that rule again, one
		// gesture closer to the user.
		if (is_ancestor_of(n, target))
			return false;
		if (n == target)
			return false;
		// Pinned nodes do not move, and a *copy* of one is a new row rather
		// than a move, so only the move branch is refused. Refusing the whole
		// drop would mean one locked node in a multi-node selection cancelled
		// everything, which punishes the wrong rows.
		if (n->locked && action != Qt::CopyAction)
			continue;
		moving << n;
	}
	if (moving.isEmpty())
		return false;

	// Reset rather than fine-grained move signals, matching what `load` and
	// `apply_reorganization` already do here. It costs the view's expansion
	// state on a drop, which is worth revisiting; it is not worth risking a
	// begin/endMoveRows index mistake for, since those corrupt the view in ways
	// that show up much later than they happen.
	beginResetModel();
	// Parents a move takes something *out* of. Only the target was renumbered
	// before, so a tab dragged from one folder to another left the folder it
	// came from numbered around the gap -- and the next tab added there took a
	// number one of its siblings already had.
	QList<node *> emptied;
	for (node *n : moving) {
		if (action == Qt::CopyAction) {
			node *c = deep_copy(n, this, [this](const QString &like) {
				return unused_id(like);
			});
			c->parent = target;
			if (row >= 0 && row <= target->children.size())
				target->children.insert(row++, c);
			else
				target->children << c;
		} else {
			// **Where it sits now matters when it is already in here.** A view
			// hands `dropMimeData` a row counted against the list as it stands
			// *before* anything moves. Taking the node out of that same list
			// shifts every later sibling down by one, so inserting at the
			// number we were given lands one place too far.
			//
			// Only when moving downwards -- removing from *below* the insertion
			// point changes nothing above it -- and dropping past the last row
			// appends either way. So the fault was invisible in three of the
			// four directions somebody might drag, which is what made it read
			// as the tree being unreliable rather than as an off-by-one.
			//
			// Worth stating what it cost, because the no-op case is the one
			// that reads as corruption: dropping a row back into its own gap
			// moved it one place down. The gesture that means "leave this
			// where it is" was the gesture that disturbed it.
			const int was = n->parent == target
			                  ? target->children.indexOf(n) : -1;
			if (n->parent) {
				if (n->parent != target && !emptied.contains(n->parent))
					emptied << n->parent;
				n->parent->children.removeOne(n);
			}
			if (was >= 0 && row > was)
				--row;
			n->parent = target;
			if (row >= 0 && row <= target->children.size())
				target->children.insert(row++, n);
			else
				target->children << n;
		}
	}
	// **Out of a mirror is out of it.** A copy never carried the mark --
	// `deep_copy` does not take it -- but a move did, so a plainly dragged
	// row landed in the user's folder looking filed and was then skipped by
	// the writer for belonging to somebody else. It was gone at the next
	// launch, with nothing having reported anything: the tree on screen and
	// the tree on disk disagreed, and only one of them survived.
	//
	// Asked of the destination rather than the source, because that is what
	// decides it. Dropping *into* a mirror is the same rule read the other
	// way and does not arise -- a refresh replaces the whole folder.
	if (target->mirror.isEmpty())
		for (node *n : moving)
			clear_mirror(n);

	// Sibling order is what the outline file records, so it has to agree with
	// the list we just rearranged or the next save undoes the drag.
	renumber(target);
	for (node *p : emptied)
		renumber(p);
	reindex();
	endResetModel();
	emit structure_changed();
	return true;
}

// --- Operations the context menu offers -----------------------------------

node *tab_tree_model::add_folder(node *parent, const QString &title) {
	if (!parent)
		parent = m_root;
	// **An insertion, not a reset.** A reset invalidates every index the view
	// holds and it rebuilds from nothing, so adding one row shut every open row
	// in the tree; what put them back afterwards only knew about folders. Both
	// halves are fixed, and this is the half that means there is nothing to put
	// back.
	const int at = int(parent->children.size());
	beginInsertRows(index_for_node(parent), at, at);
	node *f = new node;
	f->id      = unused_id("f");
	f->type    = node_type::folder;
	f->title   = title.isEmpty() ? QStringLiteral("New folder") : title;
	f->created = QDateTime::currentDateTime();
	f->last_seen = f->created;
	f->parent  = parent;
	parent->children << f;
	renumber(parent);
	reindex();
	endInsertRows();
	emit structure_changed();
	return f;
}

node *tab_tree_model::group_into_folder(const QList<node *> &nodes,
                                        const QString &title) {
	// Only the roots of the selection, and never a pinned row: the same rules
	// delete uses (top_level_only) and a drag uses (locked rows do not move).
	QList<node *> moving;
	for (node *n : top_level_only(nodes))
		if (n && n->parent && !n->locked)
			moving << n;
	if (moving.isEmpty())
		return nullptr;

	// The folder takes the first grouped row's place, counted among the
	// siblings that are staying so removing the moved rows does not drift it.
	node *anchor = moving.first();
	node *dest = anchor->parent;
	int pos = 0;
	for (node *sib : dest->children) {
		if (sib == anchor)
			break;
		if (!moving.contains(sib))
			++pos;
	}

	// A reset, like dropMimeData: arbitrary rows change parent at once, and a
	// begin/endMoveRows index slip corrupts the view in ways that surface far
	// from here. The open-row state is the cost, matching a drag.
	beginResetModel();
	node *f = new node;
	f->id        = unused_id("f");
	f->type      = node_type::folder;
	f->title     = title.isEmpty() ? QStringLiteral("New folder") : title;
	f->created   = QDateTime::currentDateTime();
	f->last_seen = f->created;
	f->parent    = dest;

	QList<node *> emptied;
	for (node *n : moving) {
		if (n->parent && n->parent != dest && !emptied.contains(n->parent))
			emptied << n->parent;
		n->parent->children.removeOne(n);
	}
	dest->children.insert(qBound(0, pos, int(dest->children.size())), f);
	for (node *n : moving) {
		n->parent = f;
		f->children << n;
		// Out of a mirror is out of it: the new folder carries no mirror mark,
		// so a grouped row loses its own, exactly as a drag into a plain folder.
		clear_mirror(n);
	}
	renumber(f);
	renumber(dest);
	for (node *p : emptied)
		renumber(p);
	reindex();
	endResetModel();
	emit structure_changed();
	return f;
}

bool tab_tree_model::dissolve_folder(node *folder) {
	if (!folder || !folder->is_folder() || !folder->parent)
		return false;
	// A lock means the row does not change parent. The folder itself moving
	// nowhere is fine, but its children move up into the grandparent -- so a
	// locked folder, or one holding a locked child, cannot be dissolved
	// without breaking that promise. Refused whole rather than done in part.
	if (folder->locked)
		return false;
	for (node *k : folder->children)
		if (k->locked)
			return false;

	node *parent = folder->parent;
	const int at = parent->children.indexOf(folder);

	// A reset, like group_into_folder and dropMimeData: rows change parent at
	// once, and a fine-grained move index slip corrupts the view out of sight.
	beginResetModel();
	const QList<node *> kids = folder->children;
	folder->children.clear();
	parent->children.removeOne(folder);
	// The folder sat at `at`; with it gone, inserting the children there puts
	// them exactly where it was, in their own order.
	int pos = at;
	for (node *k : kids) {
		k->parent = parent;
		parent->children.insert(qBound(0, pos, int(parent->children.size())), k);
		++pos;
	}
	delete folder;   // detached and empty
	renumber(parent);
	reindex();
	endResetModel();
	emit structure_changed();
	return true;
}

bool tab_tree_model::move_out(node *n) {
	// A lock means the row does not change parent; refuse rather than break it.
	if (!n || n->locked || !n->parent)
		return false;
	node *parent = n->parent;
	node *grand = parent->parent;
	if (!grand)
		return false;   // already at the top level -- nowhere to move out to

	// A reset, like the other cross-parent moves here, for the reason stated at
	// dropMimeData: a fine-grained move index slip corrupts the view out of
	// sight. Placed just after the folder it left, where the eye expects it.
	beginResetModel();
	parent->children.removeOne(n);
	const int at = grand->children.indexOf(parent) + 1;
	n->parent = grand;
	grand->children.insert(qBound(0, at, int(grand->children.size())), n);
	renumber(parent);
	renumber(grand);
	reindex();
	endResetModel();
	emit structure_changed();
	return true;
}

bool tab_tree_model::move_into(node *n, node *folder) {
	if (!folder)
		folder = m_root;
	if (!n || n->locked || n == folder || n->parent == folder)
		return false;
	if (folder != m_root && !folder->is_folder())
		return false;
	// The drag's own payload and the drag's own drop, so a menu move cannot
	// drift from a dragged one: one code path for renumbering, the mirror
	// mark and the ring check.
	QMimeData *payload = mimeData({ index_for_node(n) });
	if (!payload)
		return false;
	const QModelIndex at = folder == m_root ? QModelIndex() : index_for_node(folder);
	const bool moved = dropMimeData(payload, Qt::MoveAction, -1, 0, at);
	delete payload;
	return moved;
}

QList<node *> tab_tree_model::move_targets(const node *n) const {
	QList<node *> out;
	if (!n)
		return out;
	std::function<void(node *)> walk = [&](node *p) {
		for (node *k : p->children) {
			if (k == n)
				continue;   // nor anything inside it
			if (k->is_folder() && k != n->parent)
				out << k;
			walk(k);
		}
	};
	walk(m_root);
	return out;
}

node *tab_tree_model::add_tab(node *parent, const QString &title,
                               const QString &url) {
	if (!parent)
		parent = m_root;
	// **A tab is a legal parent now.** This used to redirect to the nearest
	// folder, because a tab held no children and "in here" had no meaning for
	// one. Sub-tabs (sec 5.5) give it a meaning, and the redirect would now
	// silently put a sub-tab somewhere other than under the tab that spawned
	// it -- which is the whole relationship the feature exists to record.
	const int at = int(parent->children.size());
	beginInsertRows(index_for_node(parent), at, at);
	node *t = new node;
	t->id        = unused_id("t");
	t->type      = node_type::unopened_tab;
	t->title     = title.isEmpty() ? QStringLiteral("New tab") : title;
	t->url       = url;
	t->created   = QDateTime::currentDateTime();
	t->last_seen = t->created;
	t->parent    = parent;
	parent->children << t;
	renumber(parent);
	reindex();
	endInsertRows();
	emit structure_changed();
	return t;
}

node *tab_tree_model::adopt_subtree(node *top, node *parent) {
	if (!top)
		return nullptr;
	if (!parent)
		parent = m_root;
	// One count for all of them rather than `unused_id` for each, which looks
	// from the beginning every time: a file holds thousands.
	int           next = 1;
	QList<node *> waiting{ top };
	while (!waiting.isEmpty()) {
		node *n = waiting.takeLast();
		const QString letter = n->is_folder() ? QStringLiteral("f") : QStringLiteral("t");
		do
			n->id = letter + QLatin1Char('-') + QString::number(++next);
		while (m_id_index.contains(n->id));
		waiting << n->children;
	}
	const int at = int(parent->children.size());
	beginInsertRows(index_for_node(parent), at, at);
	top->parent = parent;
	parent->children << top;
	renumber(parent);
	reindex();
	endInsertRows();
	emit structure_changed();
	return top;
}

bool tab_tree_model::remove_node(node *n, bool remember) {
	// A new user delete starts a new undo group; an internal one leaves the
	// last group alone, since it stashes nothing.
	if (remember)
		m_last_delete = 0;
	return remove_one(n, remember);
}

bool tab_tree_model::remove_one(node *n, bool remember) {
	// The root is the tree; removing it would leave the model pointing at
	// nothing and the outline writer with no document to write.
	if (!n || n == m_root || !n->parent)
		return false;
	// Announced first, while `n` and its children are still there to be found.
	// Deleting a node with a live view used to leave that view in the shell's
	// map under an id nothing could resolve any more -- which leaked the view
	// and, worse, stopped the live-view cap being enforced at all, because the
	// cap gives up when it cannot resolve its chosen victim.
	node *parent = n->parent;
	const int row = parent->children.indexOf(n);
	if (row < 0)
		return false;

	// A user delete is reopenable (Ctrl+Shift+T); an internal one is not.
	// Captured here, before the node and its subtree are gone, as a faithful
	// copy -- locked pins kept, unlike a duplicate -- with the parent and row
	// to graft it back to. Capped, oldest dropped, so a long session does not
	// hoard deleted trees.
	if (remember) {
		node *clone = deep_copy(n, this,
		                         [](const QString &id) { return id; },
		                         /*keep_state=*/true);
		m_closed.append({clone, parent->id, row});
		// Counted here, before anything is announced: `structure_changed`
		// below is what the shell reads Undo's enabled state from, and a count
		// set after it was read a step late -- Undo stayed greyed after the
		// delete it was for.
		++m_last_delete;
		const int cap = 25;
		while (m_closed.size() > cap)
			delete m_closed.takeFirst().tree;
	}

	emit about_to_remove(n);
	// **A remembered tab records the id of the folder it was in, and an id is
	// only that node's while that node exists.** `unused_id` hands out the
	// first free name, so deleting a folder frees its id for the next one --
	// and a closed entry still naming it then reopens its tab into a folder
	// it was never in. Measured: a tab closed out of `f-2`, that folder
	// deleted, any new folder created (and minted `f-2`), and the reopen
	// filed the tab inside the new one.
	//
	// So the reference is dropped when its referent goes. `reopen_closed_at`
	// already answers a missing parent with the root, which is the honest
	// place for a tab whose folder no longer exists -- this is what lets that
	// fallback be reached instead of being defeated by a recycled name.
	//
	// The whole subtree, because deleting a folder deletes what is in it and
	// any of those could be somebody's recorded parent. Twenty-five entries
	// at most, so the walk costs nothing worth measuring.
	forget_closed_parents(n);
	// **A removal, not a reset.** `beginResetModel` invalidates every index the
	// view holds, and a QTreeView rebuilding from nothing has no expansion
	// state left to restore -- so deleting one sub-tab folded its parent, and
	// in fact folded the whole tree. Nothing here saves and restores that,
	// because with a targeted removal there is nothing to save: every row the
	// view keeps is still the row it was.
	beginRemoveRows(index_for_node(parent), row, row);
	parent->children.removeOne(n);
	// Deletes the whole subtree through node's destructor, which is what the
	// gesture means -- deleting a folder in a file manager takes what is in it.
	// The caller is responsible for having asked first.
	delete n;
	renumber(parent);
	reindex();
	endRemoveRows();
	emit structure_changed();
	return true;
}

QString tab_tree_model::closed_title(int index) const {
	// Newest-first: the list is appended to, so 0 is the last entry.
	if (index < 0 || index >= m_closed.size())
		return QString();
	const node *t = m_closed.at(m_closed.size() - 1 - index).tree;
	if (!t)
		return QString();
	if (!t->title.isEmpty())
		return t->title;
	return t->url.isEmpty() ? QStringLiteral("(untitled)") : t->url;
}

node *tab_tree_model::reopen_closed() {
	return reopen_closed_at(0);
}

node *tab_tree_model::reopen_closed_at(int index) {
	// Newest-first index, so 0 maps to the last entry -- what reopen_closed
	// took before this was generalised, and still does through it.
	if (index < 0 || index >= m_closed.size())
		return nullptr;
	// A reopen spends an entry the undo group may have counted.
	m_last_delete = 0;
	closed_entry e = m_closed.takeAt(m_closed.size() - 1 - index);
	node *sub = e.tree;
	// The folder it lived in may be gone; the root always answers.
	node *parent = node_by_id(e.parent_id);
	if (!parent)
		parent = m_root;
	remint_if_taken(sub);
	int at = e.index;
	if (at < 0)
		at = 0;
	if (at > parent->children.size())
		at = parent->children.size();
	beginInsertRows(index_for_node(parent), at, at);
	sub->parent = parent;
	parent->children.insert(at, sub);
	renumber(parent);
	reindex();
	endInsertRows();
	emit structure_changed();
	return sub;
}

// **Every id in the subtree is reserved before any of them is replaced**,
// which is the difference between this and what it used to do. The old
// version minted straight from `unused_id`, and `unused_id` consults only
// `m_id_index` -- which does not hold the subtree, because the caller does
// not insert or reindex until this has finished. Two nodes needing a new id
// therefore both got the first free one.
//
// Measured: a folder holding `t-2` and `t-3`, closed; two new tabs take those
// names back, which is the ordinary consequence of `unused_id` handing out the
// first free one; reopen the folder and both of its tabs come back as `t-4`.
// What that costs is on `unused_id`: they share `state/<id>.blob`, so one
// tab's scroll position and form contents are restored into the other, and the
// shell keys live views, zoom and the recently-used list by id as well.
//
// **A kept id is reserved too, not only a reminted one**, because the second
// collision runs the other way: a node whose id is free keeps it, and a
// sibling minted earlier in the walk can be handed that same name out of the
// live index. Reserving the whole subtree up front is what makes the order of
// the walk stop mattering.
//
// `clear_mirror` does the same job and keeps its index honest by inserting
// each minted id as it goes. That works there because the nodes it renames are
// already in the tree; these are not, so an insert here would leave
// `m_id_index` pointing at an ungrafted node until the caller reindexed. A set
// of its own makes this function right on its own rather than right because of
// what happens next.
// Clear any remembered parent id that names a node in this subtree, so a
// reopen falls back to the root rather than following a name that has since
// been minted for something else. See the call site for the measurement.
void tab_tree_model::forget_closed_parents(const node *gone) {
	QSet<QString> ids;
	collect_ids(gone, &ids);
	for (closed_entry &c : m_closed)
		if (ids.contains(c.parent_id))
			c.parent_id.clear();
}

void tab_tree_model::remint_if_taken(node *n) {
	QSet<QString> claimed;
	collect_ids(n, &claimed);
	remint_if_taken(n, &claimed);
}

void tab_tree_model::collect_ids(const node *n, QSet<QString> *into) {
	if (!n->id.isEmpty())
		into->insert(n->id);
	for (const node *k : n->children)
		collect_ids(k, into);
}

void tab_tree_model::remint_if_taken(node *n, QSet<QString> *claimed) {
	if (node_by_id(n->id)) {
		// The old name stays in `claimed`, reserving something nothing holds,
		// which costs one skipped candidate and no correctness.
		n->id = unused_id(n->is_folder() ? "f" : "t", *claimed);
		claimed->insert(n->id);
	}
	for (node *k : n->children)
		remint_if_taken(k, claimed);
}

// **One rule covers two faults, because the synthetic root is called "root".**
// Seeding the walk with its name means a file node that claims that id is a
// repeat like any other, and `tree_diff` uses the same string as the sentinel
// for "the top level" -- so a node holding it could answer for the tree.
//
// What a repeat costs is in the header: the shell keys live views, zoom, the
// recently-used list and `state/<id>.blob` by id. Measured on a file with a
// copied block -- two nodes carrying `t-2` -- `node_by_id("t-2")` returned the
// second, so the first tab was unreachable by id while both shared one state
// sidecar, and `tree_invariants::check` reported it as two violations that
// nothing on the load path was asking for.
//
// The first occurrence keeps its id, which is what makes this repair rather
// than a shuffle: whichever node the file described first keeps whatever state
// was saved under that name.
int tab_tree_model::remint_repeats(node *root) {
	if (!root)
		return 0;
	QSet<QString> taken;
	collect_ids(root, &taken);
	QSet<QString> seen;
	seen.insert(root->id);
	int count = 0;
	remint_repeats(root, &taken, &seen, &count);
	return count;
}

void tab_tree_model::remint_repeats(node *n, QSet<QString> *taken,
                                     QSet<QString> *seen, int *count) {
	for (node *k : n->children) {
		if (k->id.isEmpty() || seen->contains(k->id)) {
			k->id = unused_id(k->is_folder() ? "f" : "t", *taken);
			taken->insert(k->id);
			++*count;
		}
		seen->insert(k->id);
		remint_repeats(k, taken, seen, count);
	}
}

QList<node *> tab_tree_model::top_level_only(const QList<node *> &nodes) {
	// Drop any node with an ancestor also in the set: removing the ancestor
	// takes the whole subtree, so keeping the descendant would double-count it
	// and -- worse -- a later delete would dereference memory already freed.
	QList<node *> roots;
	for (node *n : nodes) {
		if (!n)
			continue;
		bool covered = false;
		for (node *p = n->parent; p; p = p->parent)
			if (nodes.contains(p)) {
				covered = true;
				break;
			}
		if (!covered && !roots.contains(n))
			roots << n;
	}
	return roots;
}

int tab_tree_model::remove_nodes(const QList<node *> &nodes, bool remember) {
	int removed = 0;
	if (remember)
		m_last_delete = 0;
	for (node *n : top_level_only(nodes))
		if (remove_one(n, remember))
			++removed;
	return removed;
}

int tab_tree_model::undo_delete() {
	// The cap may have evicted the oldest of a large group; what is left of
	// it is still the newest entries.
	const int n = qMin(m_last_delete, int(m_closed.size()));
	m_last_delete = 0;
	int restored = 0;
	for (int i = 0; i < n; ++i) {
		// reopen_closed_at clears the count, which is why it was read first.
		if (reopen_closed_at(0))
			++restored;
	}
	return restored;
}

bool tab_tree_model::move_sibling(node *n, int delta) {
	if (!n || !n->parent)
		return false;
	node *parent = n->parent;
	const int row = parent->children.indexOf(n);
	const int to = row + delta;
	if (row < 0 || to < 0 || to >= parent->children.size())
		return false;
	// A remove then an insert, keeping the node alive -- the pattern the rest of
	// this file uses, which sidesteps beginMoveRows' destination-index trap.
	// After the removal the tail has shifted down by one, so `to = row + delta`
	// lands correctly for both directions.
	const QModelIndex pidx = index_for_node(parent);
	beginRemoveRows(pidx, row, row);
	parent->children.removeAt(row);
	endRemoveRows();
	beginInsertRows(pidx, to, to);
	parent->children.insert(to, n);
	endInsertRows();
	renumber(parent);
	reindex();
	emit structure_changed();
	return true;
}

int tab_tree_model::adopt_order(const QHash<node *, QList<node *>> &orders) {
	// Checked before anything is announced: a list that is not a permutation
	// of the parent's children would lose a node or hold one twice.
	QList<node *> parents;
	for (auto it = orders.cbegin(); it != orders.cend(); ++it) {
		node *p = it.key();
		const QList<node *> &want = it.value();
		if (!p || want.size() != p->children.size() || want == p->children)
			continue;
		const QSet<node *> have(p->children.cbegin(), p->children.cend());
		const QSet<node *> got(want.cbegin(), want.cend());
		if (have != got || got.size() != want.size())
			continue;
		parents << p;
	}
	if (parents.isEmpty())
		return 0;

	emit layoutAboutToBeChanged();
	const QModelIndexList before = persistentIndexList();
	QList<QPair<node *, int>> held;
	held.reserve(before.size());
	for (const QModelIndex &i : before)
		held.append({ static_cast<node *>(i.internalPointer()), i.column() });
	for (node *p : std::as_const(parents)) {
		p->children = orders.value(p);
		renumber(p);
	}
	QModelIndexList after;
	after.reserve(held.size());
	for (const auto &[n, column] : std::as_const(held))
		after << (n ? createIndex(n->row(), column, n) : QModelIndex());
	changePersistentIndexList(before, after);
	emit layoutChanged();
	emit structure_changed();
	return int(parents.size());
}

void tab_tree_model::update_node(node *n, const QString &title,
                                  const QString &url, const QStringList &tags) {
	if (!n)
		return;
	// Coming through here means a person did it -- this is what the properties
	// editor and the rename prompt call, and nothing else does. Marked only on
	// an actual change, so opening the editor and pressing OK does not pin a
	// title nobody touched.
	//
	// **Clearing the name gives the tab back to the page.** Emptying the field
	// is the natural way to say "stop calling it that", and the alternative --
	// a checkbox marked "follow the page title" beside the name -- explains a
	// mechanism where the gesture already says it. The label falls back to the
	// address meanwhile, which is what an unvisited tab wears anyway, and the
	// next title the page reports replaces it.
	if (title.trimmed().isEmpty()) {
		n->renamed = false;
		n->title   = url.isEmpty() ? QStringLiteral("New tab") : url;
	} else {
		if (title != n->title)
			n->renamed = true;
		n->title = title;
	}
	n->url   = url;
	n->tags  = tags;
	refresh_node(n);
	// Saved like a move is: what a tab is called is as much a part of the
	// canonical file as where it sits.
	emit structure_changed();
}

bool tab_tree_model::set_locked(node *n, bool locked, const QString &pin_url) {
	// The root is the tree rather than a row in it: there is nothing to pin it
	// beside and no view to pin to a url.
	if (!n || n == m_root || n->locked == locked)
		return false;
	n->locked = locked;
	// Recorded on the node, so the pin survives a suspend, a restart, and the
	// tab being reopened from the outline file -- all of which throw away the
	// live view that knew which page was showing.
	if (locked && !pin_url.isEmpty())
		n->url = pin_url;
	// `refresh_node` is a dataChanged, which repaints the row and is what puts
	// the padlock there. It is not enough on its own: `flags()` now answers
	// differently for this row, and a view that has already decided the row is
	// draggable keeps that answer until something tells it otherwise. A
	// dataChanged does tell it -- the view re-reads flags for a changed row --
	// which is why this needs no separate reset.
	refresh_node(n);
	emit structure_changed();
	return true;
}

namespace {
// Whether a title says nothing but where the page is: its host, or its
// address with or without the scheme and a trailing slash.
bool address_like(const QString &title, const QString &url) {
	const QString t = title.trimmed();
	const QUrl u(url);
	if (t.isEmpty() || !u.isValid())
		return false;
	if (t.compare(u.host(), Qt::CaseInsensitive) == 0)
		return true;
	auto bare = [](QString s) {
		const int scheme = s.indexOf(QLatin1String("://"));
		if (scheme > 0)
			s = s.mid(scheme + 3);
		while (s.endsWith(QLatin1Char('/')))
			s.chop(1);
		return s.toLower();
	};
	return bare(t) == bare(u.toString());
}
}  // namespace

bool tab_tree_model::set_page_title(node *n, const QString &title) {
	if (!n || title.isEmpty() || n->renamed || title == n->title)
		return false;
	// **`about:blank` is not a name.** An empty tab now genuinely loads the
	// blank page -- that is what makes it the current tab, and what stopped a
	// typed address going to the tab before it -- and Chromium duly reports the
	// address as the title, which is correct of Chromium and useless on a row.
	// The label a person is looking at should say what `add_tab` called it
	// until a real page says otherwise.
	// Nor Android's `chrome://blank` for the same page (`shown_address`).
	if (shown_address(title).isEmpty())
		return false;
	// **An address is not a better name than the one the row has.** Chromium
	// titles a page that has none -- an error page above all -- with its
	// address or host, so a tab warmed in the background while offline, or
	// whose site was down, had its saved title replaced by a bare host and
	// written to disk: "Qt documentation" became "docs.example.test" before
	// anyone had opened it (try_look, 2026-11-02). A row whose title is
	// already only an address takes it, so a new tab still shows where it is.
	if (address_like(title, n->url) && !n->title.isEmpty() &&
	    !address_like(n->title, n->url))
		return false;
	n->title = title;
	refresh_node(n);
	return true;
}

int tab_tree_model::duplicate_nodes(const QList<node *> &nodes) {
	int made = 0;
	for (node *n : top_level_only(nodes))
		if (duplicate_node(n))
			++made;
	return made;
}

node *tab_tree_model::duplicate_node(node *n) {
	if (!n || !n->parent)
		return nullptr;
	// Directly below the row it copies, which is where the gesture puts it --
	// and an insertion rather than a reset, so the rest of the tree keeps the
	// rows it had open.
	node *parent = n->parent;
	const int at = parent->children.indexOf(n) + 1;
	beginInsertRows(index_for_node(parent), at, at);
	node *c = deep_copy(n, this, [this](const QString &like) {
		return unused_id(like);
	});
	c->parent = parent;
	parent->children.insert(at, c);
	for (int i = 0; i < parent->children.size(); ++i)
		parent->children[i]->order = i;
	reindex();
	endInsertRows();
	emit structure_changed();
	return c;
}

// --- Mirrors of other browsers --------------------------------------------

void tab_tree_model::mark_mirror(node *n, const QString &source) {
	if (!n)
		return;
	n->mirror = source;
	for (node *c : n->children)
		mark_mirror(c, source);
}

void tab_tree_model::clear_mirror(node *n) {
	// **Nothing to do, and it must be nothing.** A node with no mark has no
	// marked descendant either -- a mirror is a whole subtree -- so returning
	// here is not an optimisation, it is what keeps an ordinary drag from
	// re-minting ids. Falling through renamed every moved node in the tree,
	// which three tests caught by asking whether a dragged row was still
	// itself afterwards.
	if (!n || n->mirror.isEmpty())
		return;
	n->mirror.clear();
	// **And the id, which belonged to the mirror as much as the mark did.**
	// Mirror ids are scoped to their source -- `firefox-0`, `firefox-1` -- and
	// `replace_mirror` mints those same names again on the next refresh. A row
	// that kept one after being dragged into the tree would collide with a
	// mirrored tab in `m_id_index`, and `node_by_id` -- which the lifecycle and
	// the AI payload both use -- would answer with whichever won. They would
	// also share `state/<id>.blob` and `state/<id>.history`.
	//
	// Announced rather than done quietly: the shell keys live views and the
	// recently-used list by id, and a mirrored tab can be open at the moment it
	// is dragged.
	if (!n->id.isEmpty()) {
		const QString was = n->id;
		n->id = unused_id(n->is_folder() ? "f" : "t");
		m_id_index.insert(n->id, n);
		emit id_changed(was, n->id);
	}
	// The whole subtree, because a mirrored folder's children are mirrored
	// too and half a mirror is the shape `tree_invariants` refuses.
	for (node *c : n->children)
		clear_mirror(c);
}

node *tab_tree_model::replace_mirror(const QString &source, const QString &title,
                                      const QList<node *> &tabs) {
	if (source.isEmpty())
		return nullptr;

	// Row signals rather than a full reset, and that matters once this is on a
	// timer: a reset collapses every folder in the tree, so a background
	// refresh would fold up the user's own work every time the other browser
	// happened to write its file. Only the root's own children change here, so
	// the fine-grained calls are tractable -- one row out, one row in.
	for (int i = m_root->children.size() - 1; i >= 0; --i) {
		node *c = m_root->children.at(i);
		if (c->mirror == source) {
			// A mirrored tab can be opened like any other, so a refresh that
			// replaces the folder has to say so first for the same reason.
			emit about_to_remove(c);
			beginRemoveRows(QModelIndex(), i, i);
			m_root->children.removeAt(i);
			delete c;
			endRemoveRows();
		}
	}

	node *folder = new node;
	folder->id        = unused_id("m");
	folder->type      = node_type::folder;
	folder->title     = title;
	folder->created   = QDateTime::currentDateTime();
	folder->last_seen = folder->created;
	folder->parent    = m_root;
	for (node *t : tabs) {
		t->parent = folder;
		t->order  = folder->children.size();
		folder->children << t;
	}
	mark_mirror(folder, source);

	// Mirrors sit at the top, where a thing that is not yours is easiest to
	// tell apart from the tree you built.
	beginInsertRows(QModelIndex(), 0, 0);
	m_root->children.prepend(folder);
	for (int i = 0; i < m_root->children.size(); ++i)
		m_root->children[i]->order = i;
	reindex();
	endInsertRows();

	// **Not** `structure_changed`: that signal means "save the tree", and a
	// mirror is the one thing that must not be saved. The shell shows it and
	// forgets it, which is what makes it safe to replace on every refresh.
	return folder;
}
