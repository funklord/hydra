#include "tree_diff.h"
#include "node.h"

#include <QHash>
#include <QSet>

namespace {

void collect(node *n, QList<node *> &out, bool leaves_only) {
	for (node *c : n->children) {
		if (!leaves_only || !c->is_folder())
			out.push_back(c);
		collect(c, out, leaves_only);
	}
}

QList<node *> all_nodes(node *root) {
	QList<node *> out;
	if (root)
		collect(root, out, false);
	return out;
}

QList<node *> all_leaves(node *root) {
	QList<node *> out;
	if (root)
		collect(root, out, true);
	return out;
}

// Detach a node from its parent's child list without deleting it.
void detach(node *n) {
	if (n && n->parent)
		n->parent->children.removeAll(n);
}

void renumber(node *parent) {
	for (int i = 0; i < parent->children.size(); ++i)
		parent->children[i]->order = i;
}

}  // namespace

namespace tree_diff {

QStringList leaf_ids(node *root) {
	QStringList ids;
	for (node *n : all_leaves(root))
		ids << n->id;
	return ids;
}

proposal_report check_and_repair(node *original, node *proposal) {
	proposal_report rep;
	if (!original || !proposal) {
		rep.message = "No proposal to check.";
		return rep;
	}

	// **"root" names the tree, and is not an id a node may carry.** `compute`
	// and `snapshot` both write it as the parent of anything at the top level,
	// so a node holding it collides with the tree itself rather than with
	// another node -- and nothing downstream can tell the two apart.
	//
	// Measured before this check existed, on a proposal with four things at
	// the top level and one of them a folder the model called [root]: `apply`
	// created the folder, its id overwrote the real root in `apply`'s own
	// lookup, and every later change naming "root" as its parent landed
	// inside the folder. The shape came out root[root[f1[a1,a2],f2,a3]] --
	// one folder holding everything the person had accepted as top level.
	//
	// Rejected rather than repaired, for the reason an invented leaf is: a
	// repair would have to choose an id, and a proposal naming things it was
	// never given is not one to guess on behalf of.
	for (node *n : all_nodes(proposal)) {
		if (n->id != "root")
			continue;
		rep.message = "Rejected: the proposal gives a node the id \"root\", "
		               "which is the name of the tree itself.";
		return rep;
	}

	QHash<QString, node *> original_by_id;
	for (node *n : all_nodes(original))
		original_by_id.insert(n->id, n);

	// --- Pass 1: walk the proposal, dropping duplicates and invented leaves.
	QSet<QString> seen;
	QList<node *> doomed;
	for (node *n : all_nodes(proposal)) {
		if (seen.contains(n->id)) {
			rep.duplicated_ids << n->id;
			doomed << n;                  // keep the first occurrence only
			continue;
		}
		seen.insert(n->id);

		node *orig = original_by_id.value(n->id, nullptr);
		if (!orig) {
			if (n->is_folder()) {
				rep.new_folders++;        // folders are the model's to invent
			} else {
				// A leaf id that never existed is a fabricated tab. There is no
				// safe repair, so the whole proposal fails.
				rep.invented_ids << n->id;
			}
			continue;
		}
		// An existing id that changed kind (leaf <-> folder) would silently
		// convert a tab into a folder or vice versa. Treat it as invented.
		if (orig->is_folder() != n->is_folder())
			rep.invented_ids << n->id;
	}

	if (!rep.invented_ids.isEmpty()) {
		rep.usable = false;
		rep.message = QString("Rejected: the proposal contains %1 tab id(s) that "
		                      "do not exist in the tree (%2).")
		                  .arg(rep.invented_ids.size())
		                  .arg(rep.invented_ids.join(", "));
		return rep;
	}

	for (node *d : doomed) {
		detach(d);
		delete d;   // takes its subtree; those ids re-appear as dropped below
	}

	// --- Pass 2: re-attach any original leaf the model omitted.
	// Recompute what survives after the duplicate cull, so a leaf that only
	// existed inside a deleted duplicate subtree is still recovered.
	QSet<QString> present;
	for (node *n : all_nodes(proposal))
		present.insert(n->id);

	for (node *orig : all_leaves(original)) {
		if (present.contains(orig->id))
			continue;
		rep.dropped_ids << orig->id;

		// Put it back where it was if that parent survived, else at the root.
		node *dest = proposal;
		if (orig->parent && present.contains(orig->parent->id)) {
			for (node *cand : all_nodes(proposal)) {
				if (cand->id == orig->parent->id) { dest = cand; break; }
			}
		}
		// **Copied whole, then re-parented**, rather than field by field.
		// The list here was id, type, title, url and tags -- so a tab this
		// net rescued came back **unlocked**, un-renamed, with no dates and
		// no history. Every one of those is either a decision the person made
		// or content: `locked` pins a tab beside its siblings, `renamed` is
		// what stops a page title overwriting the one they chose, and
		// `history` is the past this tab arrived with.
		//
		// Worst of all in a *safety net*, which runs precisely when something
		// has already gone wrong and is therefore the code least likely to be
		// watched.
		//
		// Copying the struct makes it exhaustive by construction: a field
		// added to `node` comes along without anybody remembering this line.
		// Only the three that describe where it sits are then set.
		node *copy = new node(*orig);
		copy->children.clear();   // a leaf, and its subtree is not ours to move
		copy->parent = dest;
		copy->order  = dest->children.size();
		dest->children.push_back(copy);
		present.insert(copy->id);
	}

	for (node *n : all_nodes(proposal))
		renumber(n);
	renumber(proposal);

	rep.usable = true;
	QStringList notes;
	if (!rep.dropped_ids.isEmpty())
		notes << QString("%1 dropped tab(s) restored").arg(rep.dropped_ids.size());
	if (!rep.duplicated_ids.isEmpty())
		notes << QString("%1 duplicate(s) collapsed").arg(rep.duplicated_ids.size());
	if (rep.new_folders)
		notes << QString("%1 new folder(s)").arg(rep.new_folders);
	rep.message = notes.isEmpty() ? "Proposal is clean." : notes.join("; ") + ".";
	return rep;
}

// **A pinned tab stays, and so does what was opened from it** (sec 5.5): that
// a sub-tab is under its anchor is the record of where it came from, and the
// only one. A person may still drag it out; a proposal may not.
static bool stays_put(const node *n) {
	return n->locked || (n->parent && n->parent->locked && !n->parent->is_folder());
}

QList<tree_change> compute(node *original, node *proposal) {
	QList<tree_change> changes;
	if (!original || !proposal)
		return changes;

	QHash<QString, node *> orig_by_id;
	for (node *n : all_nodes(original))
		orig_by_id.insert(n->id, n);

	for (node *n : all_nodes(proposal)) {
		const QString parent_id = (n->parent && n->parent != proposal)
		                              ? n->parent->id : QString("root");
		node *orig = orig_by_id.value(n->id, nullptr);

		if (!orig) {
			tree_change c;
			c.kind          = change_kind::folder_new;
			c.node_id       = n->id;
			c.new_parent_id = parent_id;
			c.new_order     = n->order;
			c.new_title     = n->title;
			c.summary = QString("New folder \"%1\" in %2").arg(n->title, parent_id);
			changes << c;
			continue;
		}

		const QString orig_parent_id = (orig->parent && orig->parent != original)
		                                   ? orig->parent->id : QString("root");
		// What will not be moved is not offered: a ticked line that does
		// nothing is a promise the tree does not keep.
		const bool moved = orig_parent_id != parent_id;
		if (moved ? stays_put(orig) : orig->locked && orig->order != n->order) {
			qDebug("reorganize: a move of %s is not offered: it is pinned, or came from a pinned tab",
			       qPrintable(n->id));
		} else if (moved) {
			tree_change c;
			c.kind          = change_kind::reparented;
			c.node_id       = n->id;
			c.new_parent_id = parent_id;
			c.new_order     = n->order;
			c.summary = QString("Move \"%1\": %2 → %3")
			                .arg(orig->title.isEmpty() ? orig->id : orig->title,
			                     orig_parent_id, parent_id);
			changes << c;
		} else if (orig->order != n->order) {
			tree_change c;
			c.kind          = change_kind::reordered;
			c.node_id       = n->id;
			c.new_parent_id = parent_id;
			c.new_order     = n->order;
			c.summary = QString("Reorder \"%1\" in %2: %3 → %4")
			                .arg(orig->title.isEmpty() ? orig->id : orig->title,
			                     parent_id)
			                .arg(orig->order).arg(n->order);
			changes << c;
		}

		if (orig->is_folder() && orig->title != n->title) {
			tree_change c;
			c.kind      = change_kind::folder_renamed;
			c.node_id   = n->id;
			c.new_title = n->title;
			c.summary   = QString("Rename folder \"%1\" → \"%2\"")
			                  .arg(orig->title, n->title);
			changes << c;
		}
	}

	// Duplicate URLs, offered for merge (sec 9.5).
	//
	// **A merge moves the second tab under the first, as a sub-tab (sec
	// 5.5); it deletes nothing.** Decided 2026-11-02 from sec 9's own words:
	// the pipeline is non-destructive, and any accepted change is one undo
	// away. Deleting the duplicate breaks both -- `restore` cannot put back a
	// node that is gone, and `unused_id` hands its id to the next tab, with
	// that tab's zoom and history behind it. Re-parenting keeps both and
	// still takes the duplicate out of the way. Never pre-ticked: it is a
	// suggestion about two tabs the person may have meant to keep apart.
	QHash<QString, node *> first_by_url;   // url -> the first leaf with it
	for (node *n : all_leaves(proposal)) {
		if (n->url.isEmpty())
			continue;
		const node *orig = orig_by_id.value(n->id, nullptr);
		if (orig && stays_put(orig) && first_by_url.contains(n->url))
			continue;
		if (node *first = first_by_url.value(n->url, nullptr)) {
			tree_change c;
			c.kind          = change_kind::duplicate_url;
			c.node_id       = n->id;
			c.new_parent_id = first->id;
			c.accepted      = false;
			c.summary       = QString("Same page as \"%1\": move \"%2\" under it")
			                      .arg(first->title.isEmpty() ? first->url : first->title,
			                           n->title.isEmpty() ? n->url : n->title);
			changes << c;
		} else {
			first_by_url.insert(n->url, n);
		}
	}

	return changes;
}

int apply(node *original, const QList<tree_change> &changes) {
	if (!original)
		return 0;

	QHash<QString, node *> by_id;
	for (node *n : all_nodes(original))
		by_id.insert(n->id, n);

	// **The sentinel is resolved before the map, which is what `restore` has
	// always done and this did not.** "root" is not an id; it is what
	// `compute` and `snapshot` write when they mean the top level. Seeding
	// the map with it instead left it shadowable by any node carrying that
	// id -- see `check_and_repair`, which now refuses a proposal that does,
	// and the measurement there. The gate cannot cover an ORIGINAL node
	// holding the id, which a hand-edited tree file can produce, so the
	// precedence is settled here as well as refused there.
	const auto parent_for = [&](const QString &id) {
		return id == QStringLiteral("root") ? original
		                                     : by_id.value(id, original);
	};

	int applied = 0;

	// New folders first, so a move into one has somewhere to land.
	for (const tree_change &c : changes) {
		if (!c.accepted || c.kind != change_kind::folder_new)
			continue;
		node *parent = parent_for(c.new_parent_id);
		node *f   = new node;
		f->id     = c.node_id;
		f->type   = node_type::folder;
		f->title  = c.new_title;
		f->parent = parent;
		// **At the position it was proposed at, rather than appended.** The
		// reorder changes beside this one say where the *existing* siblings go,
		// and none of them can say where a folder that did not exist before
		// goes -- so appending leaves the invented folder wherever the other
		// insertions happen to push it. Measured: a folder proposed first among
		// root's children came out second, because the one sibling that had to
		// move was inserted in front of it. The person accepted an arrangement
		// and got a different one.
		const int at = qBound(0, c.new_order, parent->children.size());
		parent->children.insert(at, f);
		by_id.insert(f->id, f);
		++applied;
	}

	for (const tree_change &c : changes) {
		if (!c.accepted)
			continue;
		node *n = by_id.value(c.node_id, nullptr);
		if (!n)
			continue;

		switch (c.kind) {
			case change_kind::reparented:
			case change_kind::reordered: {
				// A locked node does not move, and the model is not the only
				// thing that has to know it (sec 5.5). The reorganizer proposes
				// from a serialized tree, so a lock has to be enforced where
				// the move is *applied* rather than trusted to survive a round
				// trip through a model's answer -- this is the same shape as
				// the subtree check below, which is also a refusal rather than
				// an instruction not to ask.
				if (n->locked)
					break;
				node *parent = parent_for(c.new_parent_id);
				if (parent != n->parent && stays_put(n))
					break;
				if (!parent || parent == n)
					break;
				// Refuse to move a node inside its own subtree.
				for (node *p = parent; p; p = p->parent)
					if (p == n) { parent = nullptr; break; }
				if (!parent)
					break;
				detach(n);
				n->parent = parent;
				const int at = qBound(0, c.new_order, parent->children.size());
				parent->children.insert(at, n);
				++applied;
				break;
			}
			case change_kind::folder_renamed:
				n->title = c.new_title;
				++applied;
				break;
			case change_kind::folder_new:      // already handled above
			case change_kind::duplicate_url:   // after every move, below
				break;
		}
	}

	// **Merges last**, so each lands under its original where the original
	// ended up. The same refusals as a move: a locked tab stays, and nothing
	// goes inside its own subtree.
	for (const tree_change &c : changes) {
		if (!c.accepted || c.kind != change_kind::duplicate_url)
			continue;
		node *n = by_id.value(c.node_id, nullptr);
		node *first = by_id.value(c.new_parent_id, nullptr);
		if (!n || !first || n == first || stays_put(n))
			continue;
		bool inside = false;
		for (node *p = first; p; p = p->parent)
			if (p == n) { inside = true; break; }
		if (inside || n->parent == first)
			continue;
		detach(n);
		n->parent = first;
		first->children.append(n);
		++applied;
	}

	renumber(original);
	for (node *n : all_nodes(original))
		renumber(n);
	return applied;
}

}  // namespace tree_diff

namespace tree_diff {

tree_snapshot snapshot(node *root) {
	tree_snapshot snap;
	if (!root)
		return snap;
	for (node *n : all_nodes(root)) {
		tree_snapshot_entry e;
		e.id        = n->id;
		e.parent_id = (n->parent && n->parent != root) ? n->parent->id
		                                              : QString("root");
		e.title     = n->title;
		e.order     = n->order;
		e.folder    = n->is_folder();
		snap.entries.push_back(e);
	}
	return snap;
}

int restore(node *root, const tree_snapshot &snap) {
	if (!root || !snap.valid())
		return 0;

	QHash<QString, node *> by_id;
	for (node *n : all_nodes(root))
		by_id.insert(n->id, n);

	// Detach everything first, so re-attaching in snapshot order reproduces
	// the recorded sibling order exactly rather than approximating it.
	for (node *n : all_nodes(root))
		n->children.clear();
	root->children.clear();

	QSet<QString> known;
	int restored = 0;
	for (const tree_snapshot_entry &e : snap.entries) {
		node *n = by_id.value(e.id, nullptr);
		if (!n)
			continue;   // vanished since the snapshot; nothing to put back
		node *parent = (e.parent_id == "root") ? root
		                                       : by_id.value(e.parent_id, root);
		if (!parent)
			parent = root;
		n->parent = parent;
		parent->children.push_back(n);
		if (e.folder)
			n->title = e.title;   // undo a folder rename too
		known.insert(e.id);
		++restored;
	}

	// **What the snapshot does not know is not the reorganization's.** This
	// deleted every unknown node, on the strength of a comment saying
	// "whatever the snapshot never knew about is a folder the reorganization
	// invented" -- which holds only if nothing has been added since the
	// snapshot was taken. The undo stays available until it is pressed and
	// nothing invalidates it when the tree changes, so a tab opened between
	// accepting a reorganization and pressing Undo was **deleted**: not moved,
	// not closed through the path that feeds Reopen Closed Tab, deleted. A
	// folder created in the same window went the same way, for the same reason
	// and one fix later.
	//
	// So the reorganization's folders are **named** rather than inferred from
	// absence, which is the rule this workspace already holds for deleting
	// files. Everything else unknown is kept: a tab, because
	// `check_and_repair` REJECTS a proposal that invents a leaf id and an
	// unknown leaf therefore cannot be the model's, and a folder, because
	// nobody but the person could have made it.
	QSet<QString> doomed;
	for (const QString &id : snap.invented_folders) {
		if (known.contains(id))
			continue;              // the snapshot knew it: not the model's
		node *n = by_id.value(id, nullptr);
		if (n && n->is_folder())
			doomed.insert(id);
	}

	// **Two passes, and the second one is why.** Reading `kept->parent->id`
	// while deleting in the same loop is a use-after-free waiting on a hash's
	// iteration order: a node whose parent is a doomed folder can be visited
	// after that folder has been deleted, and the one-pass version of this
	// crashed exactly that way under a sabotage that changed nothing about the
	// order. Every parent pointer is still valid throughout the first pass,
	// because nothing is deleted until the second.
	for (auto it = by_id.cbegin(); it != by_id.cend(); ++it) {
		if (known.contains(it.key()) || doomed.contains(it.key()))
			continue;
		node *kept = it.value();
		// Its own parent when that survived, the root when it did not -- a
		// doomed parent's child list is about to be cleared, and a node in a
		// cleared list is unreachable from the root while still being alive,
		// which is a leak wearing the appearance of a survivor.
		node *parent = (kept->parent && kept->parent != root &&
		                 by_id.contains(kept->parent->id) &&
		                 !doomed.contains(kept->parent->id))
		                 ? kept->parent : root;
		kept->parent = parent;
		parent->children.push_back(kept);
	}

	for (const QString &id : doomed) {
		node *invented = by_id.value(id, nullptr);
		if (!invented)
			continue;
		// Its children have been re-attached above, so this cannot take a tab
		// -- or a folder somebody made inside it -- with it.
		invented->children.clear();   // belt and braces: never delete a subtree
		invented->parent = nullptr;
		delete invented;
	}

	renumber(root);
	for (node *n : all_nodes(root))
		renumber(n);
	return restored;
}

}  // namespace tree_diff
