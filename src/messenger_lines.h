#pragma once

#include "message_store.h"
#include "messenger_cards.h"

#include <QAbstractListModel>
#include <QDateTime>
#include <QImage>
#include <QList>
#include <QPixmap>
#include <QUrl>
#include <functional>

// A conversation's lines as the Messenger window draws them: day labels and
// messages, with the roles `messenger_cards::line_delegate` reads.
//
// **Built for thousands of lines** (holder, 2026-12-12: "view thousands of
// messages in the history and fast"). The window used to clear its list and
// make every item again whenever a screenful arrived, and the list then
// measured every bubble again. Here a new set of lines is compared with the
// rows already shown and only what changed is inserted, removed or redrawn --
// older lines arriving above, a new one below, a text edited -- and each
// row's height is kept for the width it was measured at, so the view's
// layout of a long conversation measures nothing it measured before.
class messenger_lines : public QAbstractListModel {
	Q_OBJECT
public:
	explicit messenger_lines(QObject *parent = nullptr);

	// A message's photos, by its line id (#messenger-photos).
	using photo_lookup = std::function<QList<QImage>(const QString &line_id)>;
	// The photos' height in the bubble.
	static constexpr int k_photo_h = 160;

	// Show these lines, in the store's order. Returns how many rows were
	// inserted, removed or changed: zero when nothing did.
	// `title` is the conversation's, which names its people (full_name).
	// **What stands above the first line** (holder, 2026-12-14: tell the
	// start of the history as Facebook does): the conversation's opening, or
	// that older lines are not loaded. Drawn as a day heading is; none when
	// empty. Takes effect at the next set_lines.
	void set_top(const QString &text) { m_top = text; }
	int set_lines(const QList<site_line> &lines, const photo_lookup &photos = {},
	              const QString &title = {});
	void clear();
	// A person's picture by the name a line shows, for the face beside the
	// last of their run; asked for when drawn, so one arriving later shows
	// at the next paint.
	using face_lookup = std::function<QImage(const QString &sender)>;
	void set_faces(const face_lookup &faces) { m_faces = faces; }
	// A sticker's or a picture's image by its address (#messenger-art).
	using art_lookup = std::function<QImage(const QUrl &url)>;
	void set_art(const art_lookup &art) { m_art = art; }
	// The tallest a sticker or picture is drawn.
	static constexpr int k_art_h = 160;

	int rowCount(const QModelIndex &parent = {}) const override;
	QVariant data(const QModelIndex &index, int role) const override;
	Qt::ItemFlags flags(const QModelIndex &index) const override;

	// A row's identity across updates: a line's id, or "day:" and the date's
	// Julian day.
	QString key(int row) const;
	int row_of(const QString &key) const;

	// The delegate's measured heights, kept per row for one width: -1 when
	// that width has not been measured.
	int cached_height(int row, int width) const;
	void cache_height(int row, int width, int height) const;

	// For a suite: how many rows have been measured since the last call.
	int take_measured() const {
		const int n = m_measured;
		m_measured = 0;
		return n;
	}

private:
	struct row {
		QString key;
		QString display;     // the whole line as text, for a reader
		QString sender, text, time, earlier;
		QDateTime at;               // its time, said in full as the tooltip
		bool day = false, outgoing = false, failed = false;
		bool run_start = false, run_end = false;
		bool name_shown = false;
		messenger_cards::call_reading call;
		QList<QImage> photos;
		QList<qint64> photo_keys;   // to tell a row's photos changed
		QStringList photo_files;    // full size, on disk, relative to the photo folder
		QStringList video_files;
		QStringList links;          // as the page held them
		QList<QUrl> art;
		QList<QSize> art_sizes;
		bool bare = false;          // art only: no words of its own
		bool big = false;           // the big like, alone
		QString reactions;          // "<emoji> 2 <emoji>"
		QString context;            // "Anna replied to you", and what it quotes
		QUrl face;                  // the sender's own picture, from their lines
		mutable QPixmap strip;
		mutable int measured_w = -1, measured_h = 0;

		bool same(const row &o) const;
	};
	static QList<row> rows_of(const QList<site_line> &lines, const photo_lookup &photos,
	                          const QString &title);
	static QPixmap strip_of(const QList<QImage> &photos);

	QString m_top;   // set_top
	QList<row> m_rows;
	face_lookup m_faces;
	art_lookup m_art;
	QHash<QString, int> m_index;
	mutable int m_measured = 0;
	void reindex();
};
