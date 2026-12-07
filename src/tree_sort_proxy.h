#pragma once

#include <QSortFilterProxyModel>
#include <QString>
#include <QStringList>

// Hierarchical sort + filter over tab_tree_model (architecture doc sec 5.2/sec 5.3).
// Sorts siblings while preserving nesting; folders are grouped ahead of leaves.
// A search string keeps any node whose title/url matches, plus its ancestors.
class tree_sort_proxy : public QSortFilterProxyModel {
	Q_OBJECT
public:
	enum class sort_mode { tree_order, title_asc, newest_created, recently_seen };

	explicit tree_sort_proxy(QObject *parent = nullptr);

	void set_sort_mode(sort_mode mode);

	// Whether the rows are in the tree's own order right now.
	//
	// **Derived, not stored.** The view needs this to decide whether a drop
	// between two rows means anything, and the obvious implementations are both
	// worse: a flag on the model that the shell must remember to update, or a
	// copy of the mode kept here beside the sort role that already encodes it.
	// `setSortRole` is the state; asking it cannot go stale, and there is
	// nothing to keep in step.
	bool in_tree_order() const;
	void set_search_text(const QString &text);

	// **Which kind of tab to show** (architecture sec 5.3, filter by node
	// type). Open counts a suspended tab, since that is an open tab whose
	// view was freed and it is in the strip; Unopened is a link filed and
	// never loaded. A folder stays while it holds something shown, as with
	// the search, so a hit is never inside something hidden.
	enum class shown { all, open, unopened };
	void set_shown(shown which);
	shown shown_kind() const { return m_shown; }
	// The same question as a predicate, for the flat list beside the tree.
	static bool kind_matches(shown which, int node_type);
	// Whether a search matches a node's title, address or tags; shared with
	// the flat list so the two answer alike.
	static bool text_matches(const QString &title, const QString &url,
	                         const QStringList &tags, const QString &search);

protected:
	bool lessThan(const QModelIndex &left, const QModelIndex &right) const override;
	bool filterAcceptsRow(int row, const QModelIndex &parent) const override;

private:
	bool node_matches(const QModelIndex &source_index) const;

	QString m_search;
	shown   m_shown = shown::all;
};
