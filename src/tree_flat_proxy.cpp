#include "tree_flat_proxy.h"
#include "tab_tree_model.h"
#include "tree_sort_proxy.h"
#include "node.h"

tree_flat_proxy::tree_flat_proxy(QObject *parent) : QAbstractProxyModel(parent) {}

void tree_flat_proxy::setSourceModel(QAbstractItemModel *source) {
	for (const QMetaObject::Connection &c : std::as_const(m_wired))
		disconnect(c);
	m_wired.clear();
	beginResetModel();
	QAbstractProxyModel::setSourceModel(source);
	m_rows.clear();
	m_row_of.clear();
	endResetModel();
	if (!source)
		return;
	// Every change of shape rebuilds the list. A change of data within a row
	// is forwarded instead, so the sorting proxy above re-sorts that row
	// alone -- which is what happens each time a tab is looked at.
	auto again = [this] { rebuild(); };
	m_wired << connect(source, &QAbstractItemModel::rowsInserted, this, again)
	        << connect(source, &QAbstractItemModel::rowsRemoved, this, again)
	        << connect(source, &QAbstractItemModel::rowsMoved, this, again)
	        << connect(source, &QAbstractItemModel::modelReset, this, again)
	        << connect(source, &QAbstractItemModel::layoutChanged, this, again)
	        << connect(source, &QAbstractItemModel::dataChanged, this,
	                   &tree_flat_proxy::forward_changes);
	rebuild();
}

void tree_flat_proxy::set_search_text(const QString &text) {
	const QString trimmed = text.trimmed();
	if (trimmed == m_search)
		return;
	m_search = trimmed;
	rebuild();
}

void tree_flat_proxy::set_shown(int which) {
	if (which == m_shown)
		return;
	m_shown = which;
	rebuild();
}

bool tree_flat_proxy::matches(const QModelIndex &source) const {
	if (!tree_sort_proxy::tab_shown(static_cast<tree_sort_proxy::shown>(m_shown),
	                                source.data(tab_tree_model::node_type_role).toInt(),
	                                source.data(tab_tree_model::url_role).toString(),
	                                m_site_test))
		return false;
	if (m_search.isEmpty())
		return true;
	return tree_sort_proxy::text_matches(
	  source.data(tab_tree_model::title_role).toString(),
	  source.data(tab_tree_model::url_role).toString(),
	  source.data(tab_tree_model::tags_role).toString().split(QLatin1Char(','), Qt::SkipEmptyParts),
	  m_search);
}

void tree_flat_proxy::collect(const QModelIndex &parent) {
	QAbstractItemModel *src = sourceModel();
	const int rows = src->rowCount(parent);
	for (int i = 0; i < rows; ++i) {
		const QModelIndex at = src->index(i, 0, parent);
		const bool folder = at.data(tab_tree_model::node_type_role).toInt() ==
		                    static_cast<int>(node_type::folder);
		if (!folder && matches(at)) {
			m_row_of.insert(at.internalPointer(), int(m_rows.size()));
			m_rows << QPersistentModelIndex(at);
		}
		// A tab can hold tabs (sub-tabs, sec 5.5), so every node is walked,
		// not only folders.
		collect(at);
	}
}

void tree_flat_proxy::rebuild() {
	beginResetModel();
	m_rows.clear();
	m_row_of.clear();
	if (sourceModel())
		collect(QModelIndex());
	endResetModel();
}

void tree_flat_proxy::forward_changes(const QModelIndex &top_left,
                                      const QModelIndex &bottom_right,
                                      const QList<int> &roles) {
	if (!top_left.isValid())
		return;
	const QModelIndex parent = top_left.parent();
	// **Whether a row now belongs in the list is asked again**, since a
	// title can enter or leave a search, a tab can open or close while one
	// kind is shown, and a tab can become a folder. Only a row whose answer
	// changed rebuilds; the rest -- a title arriving, a look at a tab -- is
	// forwarded, so the list is not reset under somebody reading it.
	for (int r = top_left.row(); r <= bottom_right.row(); ++r) {
		const QModelIndex at = sourceModel()->index(r, 0, parent);
		const bool folder = at.data(tab_tree_model::node_type_role).toInt() ==
		                    static_cast<int>(node_type::folder);
		if ((!folder && matches(at)) != m_row_of.contains(at.internalPointer())) {
			rebuild();
			return;
		}
	}
	for (int r = top_left.row(); r <= bottom_right.row(); ++r) {
		const QModelIndex at = sourceModel()->index(r, 0, parent);
		const auto it = m_row_of.constFind(at.internalPointer());
		if (it == m_row_of.cend())
			continue;
		const QModelIndex here = index(*it, 0);
		emit dataChanged(here, here, roles);
	}
}

QModelIndex tree_flat_proxy::mapToSource(const QModelIndex &proxy) const {
	if (!proxy.isValid() || proxy.row() < 0 || proxy.row() >= m_rows.size())
		return QModelIndex();
	return QModelIndex(m_rows.at(proxy.row()));
}

QModelIndex tree_flat_proxy::mapFromSource(const QModelIndex &source) const {
	if (!source.isValid() || source.column() != 0)
		return QModelIndex();
	const auto it = m_row_of.constFind(source.internalPointer());
	return it == m_row_of.cend() ? QModelIndex() : index(*it, 0);
}

QModelIndex tree_flat_proxy::index(int row, int column, const QModelIndex &parent) const {
	if (parent.isValid() || column != 0 || row < 0 || row >= m_rows.size())
		return QModelIndex();
	return createIndex(row, column);
}

QModelIndex tree_flat_proxy::parent(const QModelIndex &) const {
	return QModelIndex();
}

int tree_flat_proxy::rowCount(const QModelIndex &parent) const {
	return parent.isValid() ? 0 : int(m_rows.size());
}

int tree_flat_proxy::columnCount(const QModelIndex &parent) const {
	return parent.isValid() ? 0 : 1;
}

bool tree_flat_proxy::hasChildren(const QModelIndex &parent) const {
	return !parent.isValid() && !m_rows.isEmpty();
}

QVariant tree_flat_proxy::data(const QModelIndex &index, int role) const {
	if (role != Qt::ToolTipRole)
		return QAbstractProxyModel::data(index, role);
	const QModelIndex source = mapToSource(index);
	if (!source.isValid())
		return QVariant();
	QStringList path;
	for (QModelIndex p = source.parent(); p.isValid(); p = p.parent())
		path.prepend(p.data(tab_tree_model::title_role).toString());
	const QString url = source.data(tab_tree_model::url_role).toString();
	return path.isEmpty() ? url
	                      : url + QLatin1Char('\n') + QStringLiteral("in ") +
	                          path.join(QStringLiteral(" \u203a "));
}

Qt::ItemFlags tree_flat_proxy::flags(const QModelIndex &index) const {
	// Selectable and nothing more: a drag or an edit here would have to mean
	// something in the tree, and in a flat list it has no place to say what.
	return index.isValid() ? Qt::ItemIsEnabled | Qt::ItemIsSelectable : Qt::NoItemFlags;
}
