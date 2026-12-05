#pragma once

#include "site_app.h"

#include <QJsonObject>
#include <QList>

struct site_line;

// Facebook's feed, read from the data its page fetches (project.md, *Site
// apps*, #site-app-feed-live).
//
// **The page's data, not its DOM.** The feed's markup is obfuscated, its
// "Sponsored" label is split into scattered letters, and its stories are
// built from GraphQL answers anyway; so a hook in the page's world hands
// each answer (`CometNewsFeedPaginationQuery`) to the capture script, and
// the first screen is read from the JSON the page was served inline. What
// the measured run found, and what this relies on:
//
//   - a story is an edge: an object with a `cursor` and a `node` whose
//     `__typename` is `Story`, whole in one chunk of the streamed answer;
//   - its `post_id`, `creation_time` and `permalink_url` sit on the node;
//     the author is `actors[0].name`, the text
//     `comet_sections.content.story.message.text`;
//   - **an ad carries `sponsored_data`**, set, and nothing else does (one
//     for one with `pso_tad_rens.ad_id`, 40 of 237 stories) -- dropped here,
//     before anything is kept. **And an ad has no `creation_time`**: all 40
//     null, all 197 others set. A story with no time is not kept either, so
//     an ad that lost its marker would still be left out;
//   - `?filter=favorites|friends|all&sk=h_chr` are newest first; Favorites
//     carried no ads at all.
//
// So the feed is kept per source -- Favorites, Friends, All -- each a
// conversation of the store whose lines are stories, and the window shows
// each newest first, Favorites by default: what the holder asked for is
// that important stuff is not missed and unimportant stuff never comes
// first, and Favorites is the list the person chose themselves.
struct feed_story {
	QString id;          // post_id, else the node's id
	QString author;
	QString author_url;  // the poster's address on Facebook, where sent (#feed-ties)
	QString text;        // the post's own words
	QString shared;      // a shared post: "author: text"
	QString link;        // the post on Facebook, http(s) only
	QString outside;     // a link the post carries, unwrapped from l.php
	int     photos = 0;
	int     videos = 0;
	qint64  created = 0; // seconds since the epoch
	bool    sponsored = false;

	// What makes a story whole, beyond its words (#site-app-feed-whole).
	QString to;          // the group or page it was posted in
	QString to_kind;     // its __typename: Group, Page, User, Event
	struct picture {
		QString thumb;   // the feed's own size
		QString big;     // the largest the story names; else thumb
		int     width = 0, height = 0;
	};
	QList<picture> pictures;   // at most k_pictures_max
	QString video_thumb, video_play, video_page;
	QString link_title, link_domain, link_image;
	int     reactions = -1, comments = -1, shares = -1;   // -1: not said
	QString kind;        // "reel", "event", or empty for a post
	QString top_comment; // "author: words", where the page sent one
};

// A story's comment, as its own page's answer carries it after its "View
// comments" (CommentListComponentsRootQuery, measured 2026-12-03): an edge
// whose node is a `Comment` -- `id`, `author.name`, `body.text`,
// `created_time`, `depth` (0 a comment, 1 a reply),
// `feedback.replies_fields.total_count`.
struct feed_comment {
	QString id, author, text;
	QString parent;   // the comment a reply answers, when it says

	qint64  created = 0;
	int     depth = 0;
	int     replies = 0;
};

class feed_app : public site_app {
	Q_OBJECT
public:
	explicit feed_app(message_store *store,
	                  const QUrl &base = QUrl(QStringLiteral("https://www.facebook.com/")),
	                  QObject *parent = nullptr);

	QString id() const override { return QStringLiteral("feed"); }
	QString title() const override { return QStringLiteral("Feed"); }
	QUrl start_url() const override { return source_url(QStringLiteral("favorites")); }
	bool owns(const QUrl &url) const override;
	QString capture_source() const override;
	QString page_hook_source() const override;
	int diet() const override;
	int record_max() const override { return 8 << 20; }
	// **The page goes when the reading is done.** What it read is in the
	// store, and nothing arrives on a feed by itself: a minute after the
	// last command its page is thrown away -- 1.4 GB of renderer, measured
	// (project.md, #site-app-memory) -- and the next Load More or change of
	// source loads it again, in about three seconds. A minute, so that a
	// person paging through with Load More keeps one page and reads ever
	// further back; one that comes back later starts again from the newest,
	// which is what a feed is for.
	int discard_after_ms() const override { return k_discard_ms; }
	static constexpr int k_discard_ms = 60000;
	void take(const QJsonObject &record, const QDateTime &read_at) override;

	// The sources, in the order a person should meet them.
	static QStringList sources();
	static QString source_title(const QString &source);
	QUrl source_url(const QString &source) const;

	// Every story edge in one answer: streamed JSON, one document per line,
	// or the page's inline JSON. Pure, for a suite.
	static QList<feed_story> stories_in(const QString &text);
	// What one story becomes in the store: its words, and the rest as the
	// line's `extra` -- pictures, video, link, counts, group.
	static QString line_text(const feed_story &s);
	// Every comment edge in one answer; pure, for a suite.
	static QList<feed_comment> comments_in(const QString &text);
	// Where a story's comments are kept: a conversation of their own.
	static QString comments_of(const QString &story_id) { return QStringLiteral("comments:") + story_id; }
	static constexpr int k_comments_keep = 500;
	// A story's comments as they are read: each followed by its replies,
	// found by the parent a reply names, the rest in the order kept. A reply
	// whose comment is not among them stays where it is. Pure, for a suite.
	static QList<site_line> threaded(const QList<site_line> &lines);
	static QJsonObject extra_of(const feed_story &s);
	static constexpr int k_pictures_max = 12;

	// Stories kept per source, newest first; older ones are let go.
	static constexpr int k_keep = 1500;

	int ads_dropped() const { return m_ads; }

signals:
	// A source's page is being read; the window follows the page.
	void source_changed(const QString &source);
	// A like or a comment the window asked for (#site-app-feed-act): `ok`
	// when the page's own request for it went and was not refused.
	void acted(const QString &nonce, const QString &what, bool ok, const QString &why);
	// The page pressed what shows a story's comments, or found nothing to.
	void comments_asked(const QString &story_id, bool pressed);

private:
	QUrl m_base;
	int  m_ads = 0;
};
