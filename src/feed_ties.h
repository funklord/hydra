#pragma once

#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>

#include <functional>
#include <memory>

struct feed_item;

// **Lists of organisations, and what they own, fund or sit on the boards
// of, from the public record** (project.md, #feed-ties).
//
// A list is a file somebody wrote -- a name, a description, its author,
// and the Wikidata items it starts from -- and is off until the person
// turns it on. Turned on, it grows from those items along what Wikidata
// records: who owns what (with the stake, where said), parent companies
// and subsidiaries, funders and sponsors, and companies sharing a board
// member. Each organisation reached brings its official website and its
// Facebook Page, so a story is matched by its link, its poster or the
// group or page it is in, and the reason gives the chain back to the
// list, every step one a person can look up.
//
// The list speaks for itself: Hydra quotes its name and nothing more.
struct feed_list {
	QString id;                 // the file's base name
	QString name, description, author;
	QStringList roots;          // Wikidata items, "Q219635"
	QStringList people, places, sites;   // named directly
	int    depth = 3;           // steps followed out from the roots
	double min_share = 0;       // a stake under this (0..1) is no tie; 0, any stake
	bool   boards = true;       // a shared board member is a tie

	static feed_list read(const QByteArray &json, const QString &id, QString *error = nullptr);
};

struct feed_tie {
	QString qid, label;
	QString via;          // the organisation it was reached from; empty for a root
	QString how;          // owned, subsidiary, funded, sponsored, board
	double  share = -1;   // the stake, 0..1, where recorded
	QString person;       // for board: who sits on both
	int     depth = 0;
	QStringList names;    // folded: its labels and aliases
	QStringList sites;    // official websites' hosts, www. off
	QStringList pages;    // Facebook usernames, folded
};

// What one list grew into, and the lookups a story is matched with.
class feed_tie_index {
public:
	feed_list list;
	QHash<QString, feed_tie> ties;       // qid ->
	QHash<QString, QString> person_names;   // qid -> label, for board steps
	QDateTime fetched;
	QString note;                        // what the fetch could not do, said once

	// The lookups, after `ties` changes. A host claimed by three or more
	// organisations, or a platform's (facebook.com/x), is no one's site.
	void build();
	// Why `item` is tied, as said to the person; empty when it is not.
	// `off`: organisations the person untied. `qid`: the one matched.
	QString match(const feed_item &item, const QSet<QString> &off, QString *qid = nullptr) const;
	// "CNN, owned by Warner Bros. Discovery, 8 % owned by The Vanguard Group"
	QString chain(const QString &qid) const;
	int sites_count() const { return int(m_site.size()); }
	int pages_count() const { return int(m_page.size()); }

	QJsonObject to_json() const;
	static feed_tie_index from_json(const QJsonObject &o);

	// A Facebook address's username or numeric id, folded; empty when it
	// names none.
	static QString facebook_name(const QString &url);
	static QString host_of(const QString &url);   // www. off, lower case

private:
	QHash<QString, QString> m_site, m_name, m_page;   // -> qid
	QHash<QString, QString> m_direct_people, m_direct_places, m_direct_sites;
};

// **Growing a list from Wikidata's query service**, one request at a
// time and slowly: the service is shared, and was measured on 2026-12-05
// allowing one request a minute during an outage. A refusal (429, 503)
// is waited out as the answer says, up to a few times; what could not be
// fetched is said in the index's note, and what was fetched is kept.
class feed_ties_fetch : public QObject {
	Q_OBJECT
public:
	explicit feed_ties_fetch(QObject *parent = nullptr);
	~feed_ties_fetch() override;

	void start(const feed_list &list);
	void cancel();
	bool busy() const { return m_busy; }

	QString endpoint = QStringLiteral("https://query.wikidata.org/sparql");
	int chunk = 100;                  // items per query
	static constexpr int k_ties_max = 20000;
	static constexpr int k_retries = 4;

	// The queries, public for a suite.
	static QString edges_query(const QStringList &qids, bool boards);
	static QString details_query(const QStringList &qids);

signals:
	void progress(const QString &line);
	void finished(std::shared_ptr<const feed_tie_index> index);

protected:
	// Asks the service; `answer` gets the body, or an error. A test
	// answers from canned bodies. `retry_after`: seconds the service asked
	// to be left alone, -1 when it did not refuse.
	virtual void ask(const QString &query,
	                 std::function<void(const QByteArray &body, const QString &error, int retry_after)> answer);

private:
	void next();
	void take_edges(const QByteArray &body);
	void take_details(const QByteArray &body);
	void send(const QString &query, std::function<void(const QByteArray &)> take, int tries = 0);
	void finish();

	struct impl;
	std::unique_ptr<impl> d;
	bool m_busy = false;
};

// **The lists a person can turn on, and what each grew into.** Lists are
// read from the person's own folder and from the one installed beside
// Hydra; what a list grew into is kept beside the person's own lists and
// grown again after a week, one list at a time.
class feed_lists : public QObject {
	Q_OBJECT
public:
	// `dirs`: where lists are read from, the person's own first; `grown`:
	// where what they grew into is kept.
	feed_lists(const QStringList &dirs, const QString &grown, QObject *parent = nullptr);

	// The installed folder and the person's own, as Hydra uses them.
	static QStringList default_dirs();
	static QString default_grown();

	QList<feed_list> available() const;
	std::shared_ptr<const feed_tie_index> index(const QString &id) const;
	// Grow each of `ids` that has not been, or not for a week; `force`,
	// all of them now.
	void want(const QStringList &ids, bool force = false);
	// One line for the Filters window: what a list grew into, or how far.
	QString state(const QString &id) const;
	// Copies a list file into the person's own folder.
	bool add_file(const QString &path, QString *error);
	feed_ties_fetch *fetcher() const { return m_fetch; }
	// Another fetcher in its place, taken over (a suite's, answering from
	// canned bodies).
	void set_fetcher(feed_ties_fetch *f);

	static constexpr int k_stale_days = 7;

signals:
	void changed();
	void progress(const QString &line);

private:
	void next();
	QString grown_path(const QString &id) const;

	QStringList m_dirs;
	QString m_grown;
	QHash<QString, std::shared_ptr<const feed_tie_index>> m_index;
	QStringList m_queue;
	QString m_growing, m_growing_line;
	feed_ties_fetch *m_fetch = nullptr;
};
