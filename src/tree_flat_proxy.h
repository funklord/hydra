#pragma once

#include <QAbstractProxyModel>
#include <QHash>
#include <QList>
#include <QPersistentModelIndex>
#include <QString>

#include <functional>

struct node;

// **Every tab in the tree as one list, whatever folder it is in**
// (architecture doc sec 5.2, the flat sort). `tree_sort_proxy` sorts each
// folder's children and keeps the nesting, which answers "how is this
// arranged" and not "what did I look at yesterday": a tab seen an hour ago
// three folders down sorts first among its siblings and is still out of
// sight. This lists every node that is not a folder, at any depth, and a
// QSortFilterProxyModel on top sorts the list by any of the model's roles.
//
// **A view of the tree, never an edit to it**: nothing here moves a node,
// and the list is rebuilt from the tree whenever its shape changes. Rebuilt
// with a reset rather than per-row signals, because the tree's moves arrive
// as moves between folders, which in a flat list are not moves at all, and a
// reset is what a list of a few thousand rows can afford.
//
// The search is here rather than in the sorting proxy above, because it is
// the same question `tree_sort_proxy` asks -- title or address, case ignored
// -- without the ancestors, which a flat list does not have.
class tree_flat_proxy : public QAbstractProxyModel {
	Q_OBJECT
public:
	explicit tree_flat_proxy(QObject *parent = nullptr);

	void setSourceModel(QAbstractItemModel *source) override;
	void set_search_text(const QString &text);
	// The tree's Show choice, `tree_sort_proxy::shown` as an int.
	void set_shown(int which);
	// The tree's site test, for "Sites with their own settings".
	void set_site_test(std::function<bool(const QString &url)> test) {
		m_site_test = std::move(test);
	}
	// Ask every row again, for when the site test's answers changed.
	void refilter() { rebuild(); }

	QModelIndex mapToSource(const QModelIndex &proxy) const override;
	QModelIndex mapFromSource(const QModelIndex &source) const override;
	QModelIndex index(int row, int column, const QModelIndex &parent = QModelIndex()) const override;
	QModelIndex parent(const QModelIndex &child) const override;
	int rowCount(const QModelIndex &parent = QModelIndex()) const override;
	int columnCount(const QModelIndex &parent = QModelIndex()) const override;
	bool hasChildren(const QModelIndex &parent = QModelIndex()) const override;
	Qt::ItemFlags flags(const QModelIndex &index) const override;
	// The tooltip says where the tab lives, which the flat list took away:
	// its address, and the folders above it.
	QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;

private:
	void rebuild();
	void collect(const QModelIndex &parent);
	bool matches(const QModelIndex &source) const;
	void forward_changes(const QModelIndex &top_left, const QModelIndex &bottom_right,
	                     const QList<int> &roles);

	QList<QPersistentModelIndex> m_rows;   // source indexes, column 0
	QHash<const void *, int>     m_row_of; // source internalPointer -> row
	QList<QMetaObject::Connection> m_wired;
	QString m_search;
	int     m_shown = 0;
	std::function<bool(const QString &url)> m_site_test;
};
