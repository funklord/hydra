#include "feed_ties.h"

#include "feed_filter.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>

#include <algorithm>

namespace {

QStringList strings_of(const QJsonValue &v) {
	QStringList out;
	for (const QJsonValue &x : v.toArray())
		if (!x.toString().trimmed().isEmpty())
			out << x.toString().trimmed();
	return out;
}

QJsonArray array_of(const QStringList &l) {
	QJsonArray a;
	for (const QString &s : l)
		a.append(s);
	return a;
}

const QRegularExpression &qid_shape() {
	static const QRegularExpression re(QStringLiteral("^Q[1-9][0-9]{0,11}$"));
	return re;
}

QString qid_of(const QString &uri) {
	const int at = uri.lastIndexOf(QLatin1Char('/'));
	const QString q = at < 0 ? uri : uri.mid(at + 1);
	return qid_shape().match(q).hasMatch() ? q : QString();
}

// Hosts where an organisation's own address is a path, not the host: a
// Page on facebook.com is not facebook.com.
bool platform(const QString &host) {
	static const QSet<QString> hosts = {
		"facebook.com", "fb.com", "twitter.com", "x.com", "instagram.com", "youtube.com", "youtu.be",
		"linkedin.com", "tiktok.com", "medium.com", "t.me", "github.com", "sites.google.com",
		"google.com", "wordpress.com", "blogspot.com", "wikipedia.org", "wikidata.org", "vk.com",
		"threads.net", "bsky.app", "substack.com", "linktr.ee",
	};
	return hosts.contains(host);
}

// A stake as a fraction: Wikidata's proportion is 0..1, but a share
// written as a percentage (7.2 for 7.2 %) is common -- measured on the
// funds' holdings 2026-12-05, which put 96 of 290 stakes at "50 % or
// more" -- so a value over 1 is read as one.
double share_of(const QString &v) {
	bool ok = false;
	double s = v.toDouble(&ok);
	if (!ok || s < 0)
		return -1;
	if (s > 1)
		s /= 100;
	return s > 1 ? -1 : s;
}

QJsonArray bindings_of(const QByteArray &body, bool *ok) {
	const QJsonDocument doc = QJsonDocument::fromJson(body);
	const QJsonValue b = doc.object().value(QLatin1String("results")).toObject().value(QLatin1String("bindings"));
	*ok = b.isArray();
	return b.toArray();
}

QString value(const QJsonObject &row, const char *name) {
	return row.value(QLatin1String(name)).toObject().value(QLatin1String("value")).toString();
}

QString values_of(const QStringList &qids) {
	QStringList v;
	for (const QString &q : qids)
		v << QStringLiteral("wd:") + q;
	return v.join(QLatin1Char(' '));
}

} // namespace

// --- the list ---------------------------------------------------------------

feed_list feed_list::read(const QByteArray &json, const QString &id, QString *error) {
	feed_list l;
	l.id = id;
	QJsonParseError pe;
	const QJsonDocument doc = QJsonDocument::fromJson(json, &pe);
	if (!doc.isObject()) {
		if (error)
			*error = QStringLiteral("not a list: %1").arg(pe.errorString());
		return l;
	}
	const QJsonObject o = doc.object();
	l.name = o.value("name").toString().trimmed().left(120);
	l.description = o.value("description").toString().trimmed().left(2000);
	l.author = o.value("author").toString().trimmed().left(200);
	for (const QString &q : strings_of(o.value("roots")))
		if (qid_shape().match(q).hasMatch() && !l.roots.contains(q))
			l.roots << q;
	l.people = strings_of(o.value("people"));
	l.places = strings_of(o.value("places"));
	l.sites  = strings_of(o.value("sites"));
	const QJsonObject follow = o.value("follow").toObject();
	l.depth = qBound(0, follow.value("depth").toInt(3), 6);
	l.min_share = qBound(0.0, follow.value("min_share").toDouble(0), 1.0);
	l.boards = follow.value("boards").toBool(true);
	if (l.name.isEmpty()) {
		if (error)
			*error = QStringLiteral("a list needs a name");
		return feed_list{};
	}
	if (l.roots.isEmpty() && l.people.isEmpty() && l.places.isEmpty() && l.sites.isEmpty()) {
		if (error)
			*error = QStringLiteral("the list names nothing");
		return feed_list{};
	}
	return l;
}

// --- the index --------------------------------------------------------------

QString feed_tie_index::host_of(const QString &url) {
	QString u = url.trimmed();
	if (!u.contains(QLatin1String("://")))
		u.prepend(QLatin1String("https://"));
	QString host = QUrl(u).host().toLower();
	if (host.startsWith(QLatin1String("www.")))
		host = host.mid(4);
	return host;
}

QString feed_tie_index::facebook_name(const QString &url) {
	const QUrl u(url);
	const QString host = host_of(url);
	if (host != QLatin1String("facebook.com") && !host.endsWith(QLatin1String(".facebook.com")))
		return QString();
	const QStringList parts = u.path().split(QLatin1Char('/'), Qt::SkipEmptyParts);
	if (parts.isEmpty())
		return QString();
	if (parts.first() == QLatin1String("profile.php"))
		return QUrlQuery(u).queryItemValue(QStringLiteral("id"));
	if (parts.first() == QLatin1String("people") && parts.size() >= 3)
		return parts.at(2);
	static const QSet<QString> not_names = { "groups", "watch", "reel", "events", "photo", "photo.php",
		                                     "story.php", "permalink.php", "share", "hashtag", "pages" };
	if (not_names.contains(parts.first()))
		return QString();
	return feed_filter::fold(parts.first());
}

void feed_tie_index::build() {
	m_site.clear();
	m_name.clear();
	m_page.clear();
	QHash<QString, QSet<QString>> claimed;   // host -> organisations naming it
	for (const feed_tie &t : std::as_const(ties))
		for (const QString &s : t.sites)
			claimed[s].insert(t.qid);
	// Nearest the roots first, so a name two organisations share goes to
	// the one the list is most about.
	QList<const feed_tie *> order;
	for (const feed_tie &t : std::as_const(ties))
		order << &t;
	std::sort(order.begin(), order.end(), [](const feed_tie *a, const feed_tie *b) {
		return a->depth != b->depth ? a->depth < b->depth : a->qid < b->qid;
	});
	for (const feed_tie *t : std::as_const(order)) {
		for (const QString &s : t->sites)
			if (claimed.value(s).size() < 3 && !m_site.contains(s))
				m_site.insert(s, t->qid);
		for (const QString &n : t->names)
			if (n.size() >= 3 && !m_name.contains(n))
				m_name.insert(n, t->qid);
		for (const QString &p : t->pages)
			if (!m_page.contains(p))
				m_page.insert(p, t->qid);
	}
	m_direct_people.clear();
	m_direct_places.clear();
	m_direct_sites.clear();
	for (const QString &p : list.people)
		m_direct_people.insert(feed_filter::fold(p), p);
	for (const QString &p : list.places)
		m_direct_places.insert(feed_filter::fold(p), p);
	for (const QString &s : list.sites)
		m_direct_sites.insert(host_of(s), s);
}

QString feed_tie_index::chain(const QString &qid) const {
	QStringList steps;
	QString at = qid;
	QSet<QString> seen;
	while (!at.isEmpty() && !seen.contains(at)) {
		seen.insert(at);
		const auto t = ties.constFind(at);
		if (t == ties.cend())
			break;
		const QString label = t->label.isEmpty() ? t->qid : t->label;
		if (steps.isEmpty())
			steps << label;
		if (t->via.isEmpty())
			break;
		const auto v = ties.constFind(t->via);
		const QString to = v == ties.cend() || v->label.isEmpty() ? t->via : v->label;
		QString how;
		if (t->how == QLatin1String("owned"))
			how = t->share >= 0 ? QStringLiteral("%1 % owned by %2").arg(QLocale::c().toString(t->share * 100, 'g', 3), to)
			                    : QStringLiteral("owned by %1").arg(to);
		else if (t->how == QLatin1String("subsidiary"))
			how = QStringLiteral("a subsidiary of %1").arg(to);
		else if (t->how == QLatin1String("funded"))
			how = QStringLiteral("funded by %1").arg(to);
		else if (t->how == QLatin1String("sponsored"))
			how = QStringLiteral("sponsored by %1").arg(to);
		else if (t->how == QLatin1String("board"))
			how = QStringLiteral("sharing a board member, %1, with %2")
			        .arg(person_names.value(t->person, t->person), to);
		else
			how = QStringLiteral("tied to %1").arg(to);
		steps << how;
		at = t->via;
	}
	return steps.join(QStringLiteral(", "));
}

QString feed_tie_index::match(const feed_item &item, const QSet<QString> &off, QString *qid) const {
	auto on_list = [&](const QString &what) {
		return QStringLiteral("%1 — on the list “%2”.").arg(what, list.name);
	};
	// Untied anywhere along its chain, it is not tied: what was reached
	// through an organisation the person does not count is not counted.
	auto tied = [&](const QString &how, const QString &q) -> QString {
		if (q.isEmpty())
			return QString();
		QSet<QString> seen;
		for (QString at = q; !at.isEmpty() && !seen.contains(at); at = ties.value(at).via) {
			if (off.contains(at))
				return QString();
			seen.insert(at);
		}
		if (qid)
			*qid = q;
		return QStringLiteral("%1: %2 — on the list “%3” (Wikidata).").arg(how, chain(q), list.name);
	};
	const QString author = feed_filter::fold(item.author);
	const QString to = feed_filter::fold(item.extra.value(QLatin1String("to")).toString());
	if (m_direct_people.contains(author))
		return on_list(QStringLiteral("From %1").arg(item.author));
	if (!to.isEmpty() && m_direct_places.contains(to))
		return on_list(QStringLiteral("In %1").arg(item.extra.value(QLatin1String("to")).toString()));
	// The poster: its Facebook address, else its name.
	const QString page = facebook_name(item.extra.value(QLatin1String("from_url")).toString());
	QString r;
	if (!page.isEmpty())
		r = tied(QStringLiteral("From %1").arg(item.author), m_page.value(page));
	if (r.isEmpty() && !author.isEmpty())
		r = tied(QStringLiteral("From %1").arg(item.author), m_name.value(author));
	if (r.isEmpty() && !to.isEmpty())
		r = tied(QStringLiteral("In %1").arg(item.extra.value(QLatin1String("to")).toString()), m_name.value(to));
	if (!r.isEmpty())
		return r;
	// The link, and each domain above it: news.example.com is example.com's.
	QString host = feed_filter::domain_of(item);
	const QString link = QStringLiteral("A link to %1").arg(host);
	while (host.contains(QLatin1Char('.'))) {
		if (m_direct_sites.contains(host))
			return on_list(link);
		r = tied(link, m_site.value(host));
		if (!r.isEmpty())
			return r;
		host = host.section(QLatin1Char('.'), 1);
	}
	return QString();
}

QJsonObject feed_tie_index::to_json() const {
	QJsonArray a;
	for (const feed_tie &t : ties) {
		QJsonObject o{ { "q", t.qid }, { "l", t.label }, { "d", t.depth } };
		if (!t.via.isEmpty()) {
			o.insert("v", t.via);
			o.insert("h", t.how);
		}
		if (t.share >= 0)
			o.insert("s", t.share);
		if (!t.person.isEmpty())
			o.insert("p", t.person);
		if (!t.names.isEmpty())
			o.insert("n", array_of(t.names));
		if (!t.sites.isEmpty())
			o.insert("w", array_of(t.sites));
		if (!t.pages.isEmpty())
			o.insert("f", array_of(t.pages));
		a.append(o);
	}
	QJsonObject people;
	for (auto p = person_names.cbegin(); p != person_names.cend(); ++p)
		people.insert(p.key(), p.value());
	return QJsonObject{ { "list", list.id }, { "fetched", fetched.toString(Qt::ISODate) },
		                { "note", note }, { "ties", a }, { "people", people } };
}

feed_tie_index feed_tie_index::from_json(const QJsonObject &o) {
	feed_tie_index x;
	x.fetched = QDateTime::fromString(o.value("fetched").toString(), Qt::ISODate);
	x.note = o.value("note").toString();
	for (const QJsonValue &v : o.value("ties").toArray()) {
		const QJsonObject t = v.toObject();
		feed_tie tie;
		tie.qid = t.value("q").toString();
		if (!qid_shape().match(tie.qid).hasMatch())
			continue;
		tie.label = t.value("l").toString();
		tie.depth = t.value("d").toInt();
		tie.via = t.value("v").toString();
		tie.how = t.value("h").toString();
		tie.share = t.value("s").toDouble(-1);
		tie.person = t.value("p").toString();
		tie.names = strings_of(t.value("n"));
		tie.sites = strings_of(t.value("w"));
		tie.pages = strings_of(t.value("f"));
		x.ties.insert(tie.qid, tie);
	}
	const QJsonObject people = o.value("people").toObject();
	for (auto p = people.begin(); p != people.end(); ++p)
		x.person_names.insert(p.key(), p.value().toString());
	return x;
}

// --- fetching ---------------------------------------------------------------

struct feed_ties_fetch::impl {
	feed_list list;
	std::shared_ptr<feed_tie_index> index;
	QStringList frontier;     // the items whose ties are asked for next
	QStringList fresh;        // reached at this depth
	QStringList undetailed;   // ties whose names and sites are not yet asked
	QSet<QString> people_wanted;
	int depth = 0, at = 0;
	bool details = false;
	QNetworkAccessManager *net = nullptr;
	QPointer<QNetworkReply> reply;
	QTimer *wait = nullptr;
	QStringList notes;
};

feed_ties_fetch::feed_ties_fetch(QObject *parent) : QObject(parent), d(new impl) {
	d->wait = new QTimer(this);
	d->wait->setSingleShot(true);
}

feed_ties_fetch::~feed_ties_fetch() {
	if (d->reply)
		d->reply->abort();
}

QString feed_ties_fetch::edges_query(const QStringList &qids, bool boards) {
	// Current ownership only: a statement with an end time is history, and
	// a deprecated one was judged wrong by Wikidata's own editors.
	QString q = QStringLiteral(
	  "SELECT ?parent ?item ?how ?share ?person WHERE { VALUES ?parent { %1 }\n"
	  "{ ?item p:P127 ?s . ?s ps:P127 ?parent . FILTER NOT EXISTS { ?s pq:P582 ?end }"
	  " FILTER NOT EXISTS { ?s wikibase:rank wikibase:DeprecatedRank } OPTIONAL { ?s pq:P1107 ?share }"
	  " BIND(\"owned\" AS ?how) }\n"
	  "UNION { ?parent wdt:P1830 ?item . BIND(\"owned\" AS ?how) }\n"
	  "UNION { ?item wdt:P749 ?parent . BIND(\"subsidiary\" AS ?how) }\n"
	  "UNION { ?parent wdt:P355 ?item . BIND(\"subsidiary\" AS ?how) }\n"
	  "UNION { ?item wdt:P8324 ?parent . BIND(\"funded\" AS ?how) }\n"
	  "UNION { ?item wdt:P859 ?parent . BIND(\"sponsored\" AS ?how) }\n").arg(values_of(qids));
	if (boards)
		q += QStringLiteral("UNION { ?parent wdt:P3320 ?person . ?item wdt:P3320 ?person ."
		                    " FILTER(?item != ?parent) BIND(\"board\" AS ?how) }\n");
	// Only what can be met in a feed or leads further: not a person (a
	// sponsored athlete), and something with a site, a Page, or ties of
	// its own -- "owned by" also covers ships, buildings and paintings,
	// 5,671 of the 7,739 reached two steps from the funds (2026-12-05).
	return q + QStringLiteral("FILTER NOT EXISTS { ?item wdt:P31 wd:Q5 }\n"
	                          "FILTER EXISTS { ?item wdt:P856|wdt:P2013|wdt:P355|wdt:P1830|wdt:P3320|^wdt:P749|^wdt:P127 ?any }\n"
	                          "}");
}

QString feed_ties_fetch::details_query(const QStringList &qids) {
	return QStringLiteral(
	  "SELECT ?item (SAMPLE(?en) AS ?label) (GROUP_CONCAT(DISTINCT ?n; separator=\"\\t\") AS ?names)"
	  " (GROUP_CONCAT(DISTINCT STR(?w); separator=\"\\t\") AS ?sites)"
	  " (GROUP_CONCAT(DISTINCT ?f; separator=\"\\t\") AS ?pages) WHERE { VALUES ?item { %1 }\n"
	  "OPTIONAL { ?item rdfs:label ?en FILTER(LANG(?en) = \"en\") }\n"
	  "OPTIONAL { { ?item rdfs:label ?n } UNION { ?item skos:altLabel ?n } FILTER(LANG(?n) IN (\"en\", \"sv\", \"mul\")) }\n"
	  "OPTIONAL { ?item wdt:P856 ?w }\n"
	  "OPTIONAL { ?item wdt:P2013 ?f }\n"
	  "} GROUP BY ?item").arg(values_of(qids));
}

void feed_ties_fetch::start(const feed_list &list) {
	cancel();
	d->list = list;
	d->index = std::make_shared<feed_tie_index>();
	d->index->list = list;
	d->frontier.clear();
	d->fresh.clear();
	d->undetailed.clear();
	d->people_wanted.clear();
	d->notes.clear();
	for (const QString &q : list.roots) {
		feed_tie t;
		t.qid = q;
		d->index->ties.insert(q, t);
		d->frontier << q;
		d->undetailed << q;
	}
	d->depth = 0;
	d->at = 0;
	d->details = false;
	m_busy = true;
	next();
}

void feed_ties_fetch::cancel() {
	d->wait->stop();
	disconnect(d->wait, nullptr, this, nullptr);
	if (d->reply)
		d->reply->abort();
	m_busy = false;
}

void feed_ties_fetch::next() {
	if (!m_busy)
		return;
	if (!d->details) {
		if (d->depth < d->list.depth && d->at < d->frontier.size()) {
			const QStringList part = d->frontier.mid(d->at, chunk);
			d->at += int(part.size());
			emit progress(QStringLiteral("“%1”: asking what %2 organisations own, fund or share a board with (step %3 of %4)")
			                .arg(d->list.name).arg(part.size()).arg(d->depth + 1).arg(d->list.depth));
			send(edges_query(part, d->list.boards), [this](const QByteArray &b) { take_edges(b); });
			return;
		}
		if (d->depth < d->list.depth && !d->fresh.isEmpty()) {
			d->frontier = d->fresh;
			d->fresh.clear();
			d->at = 0;
			++d->depth;
			next();
			return;
		}
		d->details = true;
		for (const QString &p : std::as_const(d->people_wanted))
			d->undetailed << p;
		d->at = 0;
	}
	if (d->at < d->undetailed.size()) {
		const QStringList part = d->undetailed.mid(d->at, chunk);
		d->at += int(part.size());
		emit progress(QStringLiteral("“%1”: asking names and addresses, %2 of %3")
		                .arg(d->list.name).arg(d->at).arg(d->undetailed.size()));
		send(details_query(part), [this](const QByteArray &b) { take_details(b); });
		return;
	}
	finish();
}

void feed_ties_fetch::take_edges(const QByteArray &body) {
	bool ok = false;
	const QJsonArray rows = bindings_of(body, &ok);
	if (!ok) {
		d->notes << QStringLiteral("an answer about ties could not be read");
		next();
		return;
	}
	for (const QJsonValue &v : rows) {
		const QJsonObject row = v.toObject();
		const QString parent = qid_of(value(row, "parent")), item = qid_of(value(row, "item"));
		if (parent.isEmpty() || item.isEmpty() || d->index->ties.contains(item))
			continue;
		const QString how = value(row, "how");
		const double share = share_of(value(row, "share"));
		if (how == QLatin1String("owned") && share >= 0 && share < d->list.min_share)
			continue;
		if (d->index->ties.size() >= k_ties_max) {
			if (!d->notes.contains(QStringLiteral("stopped at %1 organisations").arg(k_ties_max)))
				d->notes << QStringLiteral("stopped at %1 organisations").arg(k_ties_max);
			break;
		}
		feed_tie t;
		t.qid = item;
		t.via = parent;
		t.how = how;
		t.share = how == QLatin1String("owned") ? share : -1;
		t.depth = d->depth + 1;
		if (how == QLatin1String("board")) {
			t.person = qid_of(value(row, "person"));
			if (!t.person.isEmpty())
				d->people_wanted.insert(t.person);
		}
		d->index->ties.insert(item, t);
		d->fresh << item;
		d->undetailed << item;
	}
	next();
}

void feed_ties_fetch::take_details(const QByteArray &body) {
	bool ok = false;
	const QJsonArray rows = bindings_of(body, &ok);
	if (!ok) {
		d->notes << QStringLiteral("an answer about names could not be read");
		next();
		return;
	}
	for (const QJsonValue &v : rows) {
		const QJsonObject row = v.toObject();
		const QString q = qid_of(value(row, "item"));
		if (q.isEmpty())
			continue;
		const QString label = value(row, "label");
		if (d->people_wanted.contains(q) && !d->index->ties.contains(q)) {
			d->index->person_names.insert(q, label.isEmpty() ? q : label);
			continue;
		}
		auto t = d->index->ties.find(q);
		if (t == d->index->ties.end())
			continue;
		t->label = label;
		if (d->people_wanted.contains(q))
			d->index->person_names.insert(q, label);
		QSet<QString> names;
		for (const QString &n : value(row, "names").split(QLatin1Char('\t'), Qt::SkipEmptyParts))
			names.insert(feed_filter::fold(n));
		if (!label.isEmpty())
			names.insert(feed_filter::fold(label));
		t->names = QStringList(names.cbegin(), names.cend());
		t->names.sort();
		for (const QString &w : value(row, "sites").split(QLatin1Char('\t'), Qt::SkipEmptyParts)) {
			const QString host = feed_tie_index::host_of(w);
			const QStringList path = QUrl(w).path().split(QLatin1Char('/'), Qt::SkipEmptyParts);
			// facebook.com/somepage is a Page, not the site.
			if (host.isEmpty() || (platform(host) && !path.isEmpty()) || t->sites.contains(host))
				continue;
			t->sites << host;
		}
		for (const QString &f : value(row, "pages").split(QLatin1Char('\t'), Qt::SkipEmptyParts))
			t->pages << feed_filter::fold(f);
	}
	next();
}

void feed_ties_fetch::send(const QString &query, std::function<void(const QByteArray &)> take, int tries) {
	ask(query, [this, query, take, tries](const QByteArray &body, const QString &error, int retry_after) {
		if (!m_busy)
			return;
		if (retry_after >= 0 && tries < k_retries) {
			const int s = qBound(5, retry_after, 600);
			emit progress(QStringLiteral("“%1”: Wikidata asked to wait %2 s").arg(d->list.name).arg(s));
			// The wait is the service's to set; a minimum keeps a zero from spinning.
			disconnect(d->wait, nullptr, this, nullptr);
			connect(d->wait, &QTimer::timeout, this, [this, query, take, tries] { send(query, take, tries + 1); });
			d->wait->start(s * 1000);
			return;
		}
		if (!error.isEmpty()) {
			d->notes << error;
			next();
			return;
		}
		take(body);
	});
}

void feed_ties_fetch::ask(const QString &query,
                          std::function<void(const QByteArray &, const QString &, int)> answer) {
	if (!d->net) {
		d->net = new QNetworkAccessManager(this);
		d->net->setTransferTimeout(120000);   // a bound on silence; Qt sets none
	}
	QNetworkRequest req{ QUrl(endpoint) };
	req.setTransferTimeout(120000);
	req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/x-www-form-urlencoded"));
	req.setRawHeader("Accept", "application/sparql-results+json");
	// Identified as what it is, as Wikimedia asks of every client.
	req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("hydra/feed-lists"));
	QUrlQuery form;
	form.addQueryItem(QStringLiteral("query"), query);
	QNetworkReply *r = d->net->post(req, form.toString(QUrl::FullyEncoded).toUtf8());
	d->reply = r;
	connect(r, &QNetworkReply::downloadProgress, r, [r](qint64 got, qint64) {
		if (got > 64 * 1024 * 1024)
			r->abort();
	});
	connect(r, &QNetworkReply::finished, this, [r, answer] {
		r->deleteLater();
		const int code = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
		// Refused, or the service's own gateway failing (502 and 504 were
		// met growing two steps out): waited out and asked again.
		if (code == 429 || code == 503 || code == 502 || code == 504 || code == 500) {
			bool ok = false;
			const int after = r->rawHeader("Retry-After").toInt(&ok);
			answer({}, {}, ok ? after : (code == 429 ? 65 : 30));
			return;
		}
		if (r->error() != QNetworkReply::NoError || code != 200) {
			answer({}, r->error() == QNetworkReply::OperationCanceledError
			              ? QStringLiteral("a query took over two minutes")
			              : QStringLiteral("Wikidata answered %1 (%2)").arg(code).arg(r->errorString()), -1);
			return;
		}
		answer(r->readAll(), {}, -1);
	});
}

void feed_ties_fetch::finish() {
	m_busy = false;
	d->index->fetched = QDateTime::currentDateTimeUtc();
	d->index->note = d->notes.join(QStringLiteral("; "));
	d->index->build();
	emit progress(QStringLiteral("“%1”: %2 organisations, %3 sites, %4 Facebook Pages")
	                .arg(d->list.name).arg(d->index->ties.size()).arg(d->index->sites_count())
	                .arg(d->index->pages_count()));
	emit finished(d->index);
}

// --- the lists --------------------------------------------------------------

feed_lists::feed_lists(const QStringList &dirs, const QString &grown, QObject *parent)
    : QObject(parent), m_dirs(dirs), m_grown(grown) {
	set_fetcher(new feed_ties_fetch(this));
}

void feed_lists::set_fetcher(feed_ties_fetch *f) {
	if (m_fetch) {
		m_fetch->cancel();
		m_fetch->deleteLater();
	}
	m_fetch = f;
	f->setParent(this);
	connect(m_fetch, &feed_ties_fetch::progress, this, [this](const QString &line) {
		m_growing_line = line;
		emit progress(line);
	});
	connect(m_fetch, &feed_ties_fetch::finished, this, [this](std::shared_ptr<const feed_tie_index> index) {
		if (index) {
			m_index.insert(index->list.id, index);
			QDir().mkpath(m_grown);
			QSaveFile f(grown_path(index->list.id));
			if (f.open(QIODevice::WriteOnly)) {
				f.write(QJsonDocument(index->to_json()).toJson(QJsonDocument::Compact));
				f.commit();
			}
		}
		m_growing.clear();
		m_growing_line.clear();
		emit changed();
		next();
	});
}

QStringList feed_lists::default_dirs() {
	return { QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
	           .filePath(QStringLiteral("feed-lists")),
		     QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("../share/hydra/feed-lists")) };
}

QString feed_lists::default_grown() {
	return QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
	  .filePath(QStringLiteral("feed-lists/grown"));
}

QString feed_lists::grown_path(const QString &id) const {
	return QDir(m_grown).filePath(id + QStringLiteral(".json"));
}

QList<feed_list> feed_lists::available() const {
	QList<feed_list> out;
	QSet<QString> seen;
	for (const QString &dir : m_dirs) {
		const QDir d(dir);
		for (const QString &name : d.entryList({ QStringLiteral("*.json") }, QDir::Files, QDir::Name)) {
			const QString id = name.chopped(5);
			if (seen.contains(id))
				continue;   // the person's own copy wins over the installed one
			QFile f(d.filePath(name));
			if (f.size() > 4 * 1024 * 1024 || !f.open(QIODevice::ReadOnly))
				continue;
			const feed_list l = feed_list::read(f.readAll(), id);
			if (l.name.isEmpty())
				continue;
			seen.insert(id);
			out << l;
		}
	}
	return out;
}

std::shared_ptr<const feed_tie_index> feed_lists::index(const QString &id) const {
	return m_index.value(id);
}

void feed_lists::want(const QStringList &ids, bool force) {
	for (const feed_list &l : available()) {
		if (!ids.contains(l.id))
			continue;
		if (!m_index.contains(l.id)) {
			QFile f(grown_path(l.id));
			if (f.open(QIODevice::ReadOnly)) {
				auto x = std::make_shared<feed_tie_index>(
				  feed_tie_index::from_json(QJsonDocument::fromJson(f.readAll()).object()));
				x->list = l;   // the list as it reads now; its ties as last grown
				x->build();
				m_index.insert(l.id, x);
			}
		}
		const auto x = m_index.value(l.id);
		const bool stale = !x || !x->fetched.isValid() ||
		                   x->fetched.daysTo(QDateTime::currentDateTimeUtc()) >= k_stale_days;
		if ((force || stale) && !m_queue.contains(l.id) && m_growing != l.id)
			m_queue << l.id;
	}
	emit changed();
	next();
}

void feed_lists::next() {
	if (!m_growing.isEmpty() || m_queue.isEmpty())
		return;
	const QString id = m_queue.takeFirst();
	for (const feed_list &l : available())
		if (l.id == id) {
			m_growing = id;
			m_fetch->start(l);
			return;
		}
	next();
}

QString feed_lists::state(const QString &id) const {
	if (m_growing == id)
		return m_growing_line.isEmpty() ? QStringLiteral("Growing from Wikidata…") : m_growing_line;
	if (m_queue.contains(id))
		return QStringLiteral("Waiting to grow from Wikidata.");
	const auto x = m_index.value(id);
	if (!x)
		return QStringLiteral("Not grown yet.");
	QString s = QStringLiteral("%1 organisations, %2 sites, %3 Facebook Pages; from Wikidata %4.")
	              .arg(x->ties.size()).arg(x->sites_count()).arg(x->pages_count())
	              .arg(QLocale().toString(x->fetched.toLocalTime().date(), QLocale::ShortFormat));
	if (!x->note.isEmpty())
		s += QStringLiteral(" Not all of it: %1.").arg(x->note);
	return s;
}

bool feed_lists::add_file(const QString &path, QString *error) {
	QFile f(path);
	if (f.size() > 4 * 1024 * 1024 || !f.open(QIODevice::ReadOnly)) {
		*error = QStringLiteral("cannot read it");
		return false;
	}
	const QByteArray body = f.readAll();
	const QString id = QFileInfo(path).completeBaseName().toLower()
	                     .replace(QRegularExpression(QStringLiteral("[^a-z0-9_-]+")), QStringLiteral("-"));
	QString why;
	if (feed_list::read(body, id, &why).name.isEmpty()) {
		*error = why;
		return false;
	}
	const QDir own(m_dirs.value(0));
	QDir().mkpath(own.path());
	QSaveFile out(own.filePath(id + QStringLiteral(".json")));
	if (!out.open(QIODevice::WriteOnly) || out.write(body) != body.size() || !out.commit()) {
		*error = QStringLiteral("cannot write it");
		return false;
	}
	emit changed();
	return true;
}
