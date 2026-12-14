#include "tree_sort_proxy.h"
#include "tab_tree_model.h"
#include "node.h"

#include <QDateTime>

tree_sort_proxy::tree_sort_proxy(QObject *parent)
  : QSortFilterProxyModel(parent) {
	setDynamicSortFilter(true);
	// **Qt keeps a hit's ancestors, not `node_matches`.** This walked the
	// descendants itself, which answers right when the filter is asked and
	// is never asked again for the folder: Qt re-filters the row whose data
	// changed and not its parents. So a tab woken while Suspended was shown
	// left its folder in the tree, empty, and a tab that came to match
	// inside a folder shown for nothing else never appeared, its change
	// dropped as belonging to a hidden row (2026-12-14). Recursive filtering
	// re-asks the ancestors on every insert, removal and change.
	setRecursiveFilteringEnabled(true);
	set_sort_mode(sort_mode::tree_order);
}

void tree_sort_proxy::setSourceModel(QAbstractItemModel *source) {
	if (sourceModel())
		disconnect(sourceModel(), nullptr, this, nullptr);
	QSortFilterProxyModel::setSourceModel(source);
	// Connected after the base class's own handler, so this sees its result.
	if (source)
		connect(source, &QAbstractItemModel::dataChanged, this, &tree_sort_proxy::recheck);
}

// **A row that now matches and is still not shown is filtered again.**
// Recursive filtering brings the folder of a newly matching row back, but
// a folder whose rows Qt had already mapped -- hidden by a Show choice
// after being shown -- came back with that old list, and the row it came
// back for stayed out of it: Show: Suspended tabs, a tab suspended in a
// folder, and the folder appeared open and empty (test_rotation,
// 2026-12-14). Asked only of the rows that changed, so a filter that
// changes nothing costs a lookup per row.
void tree_sort_proxy::recheck(const QModelIndex &top_left, const QModelIndex &bottom_right) {
	if (!top_left.isValid() || (m_search.isEmpty() && m_shown == shown::all))
		return;
	const QModelIndex parent = top_left.parent();
	for (int r = top_left.row(); r <= bottom_right.row(); ++r) {
		const QModelIndex at = sourceModel()->index(r, 0, parent);
		if (node_matches(at) && !mapFromSource(at).isValid()) {
			refilter();
			return;
		}
	}
}

bool tree_sort_proxy::in_tree_order() const {
	return sortRole() == tab_tree_model::tree_order_role;
}

void tree_sort_proxy::set_sort_mode(sort_mode mode) {
	switch (mode) {
		case sort_mode::tree_order:
			setSortRole(tab_tree_model::tree_order_role);
			sort(0, Qt::AscendingOrder);
			break;
		case sort_mode::title_asc:
			setSortRole(tab_tree_model::title_role);
			sort(0, Qt::AscendingOrder);
			break;
		case sort_mode::newest_created:
			setSortRole(tab_tree_model::created_role);
			sort(0, Qt::DescendingOrder);
			break;
		case sort_mode::recently_seen:
			setSortRole(tab_tree_model::last_seen_role);
			sort(0, Qt::DescendingOrder);
			break;
	}
}

bool tree_sort_proxy::text_matches(const QString &title, const QString &url,
                                   const QStringList &tags, const QString &search) {
	if (title.contains(search, Qt::CaseInsensitive) ||
	    url.contains(search, Qt::CaseInsensitive))
		return true;
	// **A tag is matched whole, or by a leading #**: "work" finds a tab
	// tagged work, and "#wo" finds what is tagged anything starting "wo".
	// Whole rather than any substring, because a tag is a word somebody
	// chose, and "art" finding every tab tagged "party" is noise.
	const bool hashed = search.startsWith(QLatin1Char('#'));
	const QString want = hashed ? search.mid(1) : search;
	if (want.isEmpty())
		return hashed && !tags.isEmpty();
	for (const QString &t : tags) {
		const QString tag = t.trimmed();
		if (hashed ? tag.startsWith(want, Qt::CaseInsensitive)
		           : tag.compare(want, Qt::CaseInsensitive) == 0)
			return true;
	}
	return false;
}

bool tree_sort_proxy::kind_matches(shown which, int node_type) {
	const auto t = static_cast<::node_type>(node_type);
	switch (which) {
		case shown::all:      return true;
		case shown::open:
			return t == ::node_type::open_tab || t == ::node_type::suspended_tab;
		case shown::unopened: return t == ::node_type::unopened_tab;
		case shown::own_settings: return t != ::node_type::folder;
		case shown::suspended: return t == ::node_type::suspended_tab;
	}
	return true;
}

bool tree_sort_proxy::tab_shown(shown which, int node_type, const QString &url,
                                const site_test &test) {
	if (!kind_matches(which, node_type))
		return false;
	if (which != shown::own_settings)
		return true;
	return test && test(url);
}

void tree_sort_proxy::refilter() {
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
	beginFilterChange();
	endFilterChange();
#else
	invalidateFilter();
#endif
}

void tree_sort_proxy::set_shown(shown which) {
	if (which == m_shown)
		return;
	m_shown = which;
	refilter();
}

void tree_sort_proxy::set_search_text(const QString &text) {
	m_search = text.trimmed();
	// `invalidateFilter()` is deprecated from 6.9 in favour of a begin/end pair,
	// and the pair does not exist before it, so both spellings are here.
	//
	// **Measured before changed**: the deprecated call still filters correctly on
	// 6.11 -- `test_model`'s twenty-four checks pass there -- so this is
	// forward-compatibility rather than a repair. That distinction is worth
	// making because the *other* deprecation this project met, the WebEngine
	// permission API, was documented as functional and was not: geolocation
	// silently stopped arriving. A deprecation warning says nothing about
	// whether the thing still works; only running it does.
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
	beginFilterChange();
	endFilterChange();
#else
	invalidateFilter();
#endif
}

bool tree_sort_proxy::lessThan(const QModelIndex &left, const QModelIndex &right) const {
	node *l = static_cast<node *>(left.internalPointer());
	node *r = static_cast<node *>(right.internalPointer());
	// Folders grouped first in a sorted view, **and not in tree order**,
	// where the order is the person's own: a tab dragged in between two
	// folders was put there by the model and drawn after every folder
	// instead, so the drop seemed to go somewhere else (Xvfb, 2026-12-12).
	if (l && r && l->is_folder() != r->is_folder() && !in_tree_order())
		return l->is_folder();

	const QVariant lv = sourceModel()->data(left, sortRole());
	const QVariant rv = sourceModel()->data(right, sortRole());

	if (lv.typeId() == QMetaType::QDateTime)
		return lv.toDateTime() < rv.toDateTime();
	if (lv.typeId() == QMetaType::Int)
		return lv.toInt() < rv.toInt();
	return QString::localeAwareCompare(lv.toString(), rv.toString()) < 0;
}

bool tree_sort_proxy::node_matches(const QModelIndex &source_index) const {
	if (m_search.isEmpty() && m_shown == shown::all)
		return true;
	node *n = static_cast<node *>(source_index.internalPointer());
	if (!n)
		return false;
	// A folder is never a kind of tab, so with a kind chosen it stays only
	// for what it holds; a tab must be the kind, and then match the search.
	const bool kind = m_shown == shown::all ||
	                  (!n->is_folder() &&
	                   tab_shown(m_shown, int(n->type), n->url, m_site_test));
	// Its descendants are Qt's to ask (`setRecursiveFilteringEnabled`).
	return kind && (m_search.isEmpty() || text_matches(n->title, n->url, n->tags, m_search));
}

bool tree_sort_proxy::filterAcceptsRow(int row, const QModelIndex &parent) const {
	if (m_search.isEmpty() && m_shown == shown::all)
		return true;
	return node_matches(sourceModel()->index(row, 0, parent));
}
