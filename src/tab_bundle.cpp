#include "tab_bundle.h"

#include "node.h"
#include "tab_tree_model.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUrl>

#include <algorithm>

namespace tab_bundle {

namespace {

constexpr int k_text_max    = 4000;
constexpr int k_url_max     = 100000;   // a data: address is a tab's as well
constexpr int k_history_max = 200;
constexpr int k_nodes_max   = 200000;

const QString k_tag = QStringLiteral("tabs-from:");

// Another Hydra's, brought here: not this one's to send on. Sent, each would
// get its own back inside the other's, and more at every turn.
bool is_brought(const node *n) {
	return n->is_folder() && std::any_of(n->tags.cbegin(), n->tags.cend(), [](const QString &t) { return t.startsWith(k_tag); });
}

// A new tab nobody has gone anywhere in. It has nothing to be known by the
// second time, and nothing to lose.
bool is_blank(const node *n) {
	return !n->is_folder() && n->children.isEmpty() && (n->url.isEmpty() || n->url == QLatin1String("about:blank"));
}

QJsonObject object_of(const node *n, int *tabs) {
	QJsonObject o{ { "kind", n->is_folder() ? "folder" : "tab" }, { "title", n->title } };
	if (!n->url.isEmpty())
		o.insert("url", n->url);
	if (n->created.isValid())
		o.insert("created", n->created.toUTC().toString(Qt::ISODate));
	if (n->last_seen.isValid())
		o.insert("seen", n->last_seen.toUTC().toString(Qt::ISODate));
	if (!n->tags.isEmpty())
		o.insert("tags", QJsonArray::fromStringList(n->tags));
	if (n->renamed)
		o.insert("named", true);
	if (n->locked)
		o.insert("locked", true);
	if (!n->history.is_empty()) {
		QJsonArray past;
		for (const history_entry &h : n->history.entries)
			past.append(QJsonArray{ h.url, h.title });
		o.insert("history", past);
		o.insert("at", n->history.index);
	}
	QJsonArray under;
	for (const node *k : n->children)
		if (k->mirror.isEmpty() && !is_brought(k) && !is_blank(k))
			under.append(object_of(k, tabs));
	if (!under.isEmpty())
		o.insert("children", under);
	*tabs += !n->is_folder();
	return o;
}

node *node_of(const QJsonObject &o, int depth, int *made, int *tabs) {
	if (++*made > k_nodes_max)
		return nullptr;
	auto *n  = new node;
	n->type  = o.value("kind").toString() == QLatin1String("folder") ? node_type::folder : node_type::unopened_tab;
	n->title = o.value("title").toString().left(k_text_max);
	n->url   = o.value("url").toString().left(k_url_max);
	n->created   = QDateTime::fromString(o.value("created").toString(), Qt::ISODate).toLocalTime();
	n->last_seen = QDateTime::fromString(o.value("seen").toString(), Qt::ISODate).toLocalTime();
	if (!n->created.isValid())
		n->created = QDateTime::currentDateTime();
	if (!n->last_seen.isValid())
		n->last_seen = n->created;
	for (const QJsonValue &t : o.value("tags").toArray())
		if (n->tags.size() < 100 && !t.toString().trimmed().isEmpty() && !t.toString().trimmed().startsWith(k_tag))
			n->tags << t.toString().trimmed().left(200);
	n->renamed = o.value("named").toBool();
	n->locked  = o.value("locked").toBool();
	for (const QJsonValue &h : o.value("history").toArray()) {
		const QJsonArray pair = h.toArray();
		if (n->history.entries.size() < k_history_max && !pair.at(0).toString().isEmpty())
			n->history.entries << history_entry{ pair.at(0).toString().left(k_url_max), pair.at(1).toString().left(k_text_max) };
	}
	const int at = o.value("at").toInt(-1);
	n->history.index = at >= 0 && at < n->history.entries.size() ? at : -1;
	*tabs += !n->is_folder();
	for (const QJsonValue &k : o.value("children").toArray()) {
		// Deeper than a tree may be: beside this one and not under it, its
		// nesting lost and no tab.
		node *kid = node_of(k.toObject(), depth + 1, made, tabs);
		if (!kid)
			break;
		if (is_blank(kid)) {
			--*tabs;
			delete kid;
			continue;
		}
		node *in   = n;
		kid->parent = in;
		kid->order  = int(in->children.size());
		in->children << kid;
	}
	return n;
}

// Past the tree's own limit, what is nested goes up beside its parent.
void flatten(node *n, int depth) {
	for (qsizetype i = 0; i < n->children.size(); ++i) {
		node *k = n->children.at(i);
		if (depth + 1 >= tree_limits::max_depth - 2 && !k->children.isEmpty()) {
			const QList<node *> up = k->children;
			k->children.clear();
			for (qsizetype j = 0; j < up.size(); ++j) {
				up[j]->parent = n;
				n->children.insert(i + 1 + j, up[j]);
			}
		}
		k->order = int(i);
		flatten(k, depth + 1);
	}
}

bool is_tab(const node *n) { return !n->is_folder(); }

void gather(node *under, QHash<QString, QList<node *>> *by_url) {
	for (node *k : under->children) {
		if (is_tab(k) && !k->url.isEmpty())
			(*by_url)[k->url] << k;
		gather(k, by_url);
	}
}

void bring_up_to_date(tab_tree_model *model, node *have, const node *now) {
	have->last_seen = std::max(have->last_seen, now->last_seen);
	if (now->renamed && !have->renamed) {
		have->title   = now->title;
		have->renamed = true;
	} else if (!have->renamed && !now->title.isEmpty()) {
		have->title = now->title;
	}
	for (const QString &t : now->tags)
		if (!have->tags.contains(t))
			have->tags << t;
	if (now->history.entries.size() > have->history.entries.size())
		have->history = now->history;
	model->refresh_node(have);
}

node *copied(const node *from, int *tabs) {
	auto *n = new node(*from);
	n->children.clear();
	n->parent = nullptr;
	*tabs += is_tab(n);
	for (const node *k : from->children) {
		node *kid   = copied(k, tabs);
		kid->parent = n;
		kid->order  = int(n->children.size());
		n->children << kid;
	}
	return n;
}

bool any_known(const node *n, const QHash<QString, QList<node *>> &by_url) {
	if (is_tab(n) && !by_url.value(n->url).isEmpty())
		return true;
	return std::any_of(n->children.cbegin(), n->children.cend(), [&](const node *k) { return any_known(k, by_url); });
}

void merge_under(tab_tree_model *model, node *into, const node *from, QHash<QString, QList<node *>> *by_url, merged *out) {
	for (const node *k : from->children) {
		node *there = nullptr;
		if (k->is_folder()) {
			for (node *e : into->children)
				if (e->is_folder() && e->title == k->title) {
					there = e;
					break;
				}
		} else if (auto at = by_url->find(k->url); at != by_url->end() && !at->isEmpty()) {
			there = at->takeFirst();
			bring_up_to_date(model, there, k);
			++out->known;
		}
		if (!there && !any_known(k, *by_url)) {
			// All of it new: in one go, since each addition looks over the
			// whole tree.
			model->adopt_subtree(copied(k, &out->added), into);
			continue;
		}
		if (!there) {
			auto *n = new node(*k);
			n->children.clear();
			n->parent = nullptr;
			there = model->adopt_subtree(n, into);
			out->added += is_tab(k);
		}
		merge_under(model, there, k, by_url, out);
	}
}

node *tagged(node *under, const QString &tag) {
	for (node *k : under->children) {
		if (k->is_folder() && k->mirror.isEmpty() && k->tags.contains(tag))
			return k;
		if (node *in = tagged(k, tag))
			return in;
	}
	return nullptr;
}

}  // namespace

QString tag_for(const QString &from) { return k_tag + from; }

QByteArray write(const node *root, const QString &from, int *tabs) {
	int        count = 0;
	QJsonArray all;
	for (const node *n : root ? root->children : QList<node *>())
		if (n->mirror.isEmpty() && !is_brought(n) && !is_blank(n))
			all.append(object_of(n, &count));
	if (tabs)
		*tabs = count;
	return QJsonDocument(QJsonObject{ { "hydra_tabs", 1 }, { "from", from },
	                                  { "written", QDateTime::currentDateTimeUtc().toString(Qt::ISODate) },
	                                  { "nodes", all } }).toJson(QJsonDocument::Compact);
}

contents read(const QByteArray &bytes) {
	contents          out;
	QJsonParseError   parsed;
	const QJsonObject o = QJsonDocument::fromJson(bytes, &parsed).object();
	if (parsed.error != QJsonParseError::NoError || !o.contains("hydra_tabs")) {
		out.error = QStringLiteral("That is not a file of Hydra's tabs.");
		return out;
	}
	if (o.value("hydra_tabs").toInt() != 1) {
		out.error = QStringLiteral("That file was written by a newer Hydra than this one.");
		return out;
	}
	out.from = o.value("from").toString().simplified().remove(QLatin1Char('|')).remove(QLatin1Char(',')).left(60);
	if (out.from.isEmpty())
		out.from = QStringLiteral("another Hydra");
	out.written    = QDateTime::fromString(o.value("written").toString(), Qt::ISODate).toLocalTime();
	out.top        = new node;
	out.top->type  = node_type::folder;
	int made = 0;
	for (const QJsonValue &v : o.value("nodes").toArray()) {
		node *n = node_of(v.toObject(), 1, &made, &out.tabs);
		if (n && is_blank(n)) {
			--out.tabs;
			delete n;
			continue;
		}
		if (!n) {
			qWarning("tabs: the file holds more than %d; the rest is left out", k_nodes_max);
			break;
		}
		n->parent = out.top;
		n->order  = int(out.top->children.size());
		out.top->children << n;
	}
	flatten(out.top, 0);
	if (out.top->children.isEmpty()) {
		delete out.top;
		out.top   = nullptr;
		out.error = QStringLiteral("That file has no tabs in it.");
	}
	return out;
}

merged merge(tab_tree_model *model, const contents &c) {
	merged out;
	if (!model || !c.top)
		return out;
	const QString tag = tag_for(c.from);
	out.folder = tagged(model->root(), tag);
	if (!out.folder) {
		auto *f      = new node;
		f->type      = node_type::folder;
		f->title     = QStringLiteral("Tabs from %1").arg(c.from);
		f->tags      = QStringList{ tag };
		f->created   = QDateTime::currentDateTime();
		f->last_seen = f->created;
		// Nothing to compare with: all of it at once.
		for (const node *k : c.top->children) {
			node *kid   = copied(k, &out.added);
			kid->parent = f;
			kid->order  = int(f->children.size());
			f->children << kid;
		}
		out.folder = model->adopt_subtree(f);
		qInfo("tabs: those of another Hydra are here for the first time: %d", out.added);
		return out;
	}
	QHash<QString, QList<node *>> by_url;
	gather(out.folder, &by_url);
	merge_under(model, out.folder, c.top, &by_url, &out);
	qInfo("tabs: merged those of another Hydra: %d new, %d known", out.added, out.known);
	return out;
}

}  // namespace tab_bundle
