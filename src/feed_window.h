#pragma once

#include "feed_filter.h"
#include "site_app.h"

class feed_lists;

#include <QDateTime>
#include <QWidget>

class QDialog;
class QLabel;
class QListWidget;
class QPushButton;
class QTimer;
class feed_app;
class message_store;
class ai_provider;
class feed_judge;
class remote_images;

// Facebook's feed, drawn by Qt from what the hidden page fetched (project.md,
// *Site apps*). Sources on the left -- Favorites first, then Friends, then
// Everything -- and the chosen one on the right, newest first, with what
// arrived since the last look in bold. No ads, no suggested pages, no
// reels, no autoplay: only stories, and only the ones the page's own data
// does not mark as paid for.
//
// **Read-only.** A like, a comment or a share is the real page's, through
// Open in a Tab; the hidden page only ever loads and scrolls.
class feed_window : public QWidget {
	Q_OBJECT
public:
	feed_window(site_app_host *host, feed_app *app, message_store *store,
	            QWidget *parent = nullptr);
	~feed_window() override;

	QString current_source() const { return m_source; }
	// The pictures' fetcher, for the shell to give it the engine's user
	// agent and a suite its own host.
	remote_images *images() const { return m_images; }

	// How many times the window asks for more by itself once a source's
	// page is up: the first screen is a handful of stories.
	static constexpr int k_auto_more = 3;
	static constexpr int k_more_ms   = 3000;

	// The list of what the filters left out, beside the sources.
	static constexpr const char *k_filtered = "filtered";
	// The filters as they stand, and a way for a suite to set them.
	const feed_filter &filter() const { return m_filter; }
	void set_rules(const feed_rules &rules);
	void teach(const QString &story, bool less);
	// The model the person's own words are read by; only a local one is
	// used (feed_judge).
	void set_ai(ai_provider *ai);
	// Whether a story may be liked or commented on from here
	// (#site-app-feed-act). Off by default and until tried.
	void set_acting(bool on) { m_acting = on; }
	// Like a story, or comment on it, through the hidden page; one at a
	// time. False when off or one is already on its way.
	bool act(const QString &story_link, const QString &what, const QString &text = QString());
	QString act_status() const { return m_act_status; }
	// A story's comments, in a pane of their own (#site-app-feed-comments):
	// the hidden page goes to the story and shows them, and they are read
	// from its answers as they come. Returns the pane, owned by the window.
	QDialog *open_comments(const QString &story_id, const QString &story_link, const QString &title);
	feed_judge *judge() const { return m_judge; }
	feed_lists *lists() const { return m_lists; }
	// One-by-one ids kept past this are let go, oldest stories' first.
	static constexpr int k_ids_max = 5000;

signals:
	void open_in_tab(const QUrl &url);
	// A story's video, by the player the person chose: the file the page
	// was given, and the video's own page for the player's context.
	void play_video(const QUrl &file, const QUrl &page);

protected:
	bool eventFilter(QObject *watched, QEvent *e) override;
	void changeEvent(QEvent *e) override;

private:
	void choose(const QString &source);
	void refresh_sources();
	void refresh_stories();
	void show_state(site_app_host::state s);
	void mark_seen();
	QDateTime seen_until(const QString &source) const;
	QList<feed_item> items_of(const QString &source) const;
	QHash<QString, feed_verdict> judged(const QString &source);
	void save_filter();
	void story_menu(const QPoint &at);
	void edit_filters();
	void apply_lists();   // the lists turned on, as grown, into the filter
	QList<feed_item> for_judge(const QString &source);
	void teach_from_lists(const QString &source, const QHash<QString, feed_verdict> &verdicts);

	site_app_host *m_host;
	feed_app      *m_app;
	message_store *m_store;
	QString        m_source;
	QString        m_page_source;   // where the hidden page says it is
	QDateTime      m_since;      // the last look at this source, for bold
	int            m_more_left = 0;

	QLabel      *m_status  = nullptr;
	QListWidget *m_sources = nullptr;
	QLabel      *m_title   = nullptr;
	QListWidget *m_stories = nullptr;
	QPushButton *m_more    = nullptr;
	QPushButton *m_open    = nullptr;
	QLabel      *m_note    = nullptr;
	QTimer      *m_auto    = nullptr;
	remote_images *m_images = nullptr;
	QPushButton *m_filters = nullptr;
	feed_filter  m_filter;
	feed_judge  *m_judge = nullptr;
	feed_lists  *m_lists = nullptr;
	bool         m_acting = false;
	QString      m_act_nonce;
	QString      m_act_status;
};
