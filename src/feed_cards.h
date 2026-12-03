#pragma once

#include <QDialog>
#include <QJsonArray>
#include <QJsonObject>
#include <QRect>
#include <QStyledItemDelegate>
#include <QUrl>

class QLabel;
class remote_images;

// A feed story drawn whole (project.md, #site-app-feed-whole): who, where,
// when, the words, the comment the page picked, a link's headline and
// picture, the photos or a video's still, and the counts under it. One
// delegate draws every story, so a list of 1500 costs what is on screen.
//
// The story's parts are item data under the roles below, `extra` being
// the store line's own (feed_app::extra_of). A story stored before the
// extras existed has none and is drawn as its words, as it was.
namespace feed_cards {

enum role {
	link_role = Qt::UserRole + 2,   // the story on Facebook
	author_role,
	when_role,                      // already a display string
	text_role,
	extra_role,                     // QJsonObject
	fresh_role,                     // arrived since the last look: bold
	star_role,                      // a favourite's, met elsewhere
	why_role,                       // shown under a filtered story: why
};

// Where each part of a card lands, for drawing and for a click.
struct layout {
	QRect head, body, comment, link, link_image, footer, why;
	QList<QRect> pictures;          // one per thumbnail drawn
	QRect video;
	int   more = 0;                 // pictures beyond those drawn
	int   height = 0;
};

class delegate : public QStyledItemDelegate {
	Q_OBJECT
public:
	delegate(remote_images *images, QObject *parent = nullptr);

	void paint(QPainter *p, const QStyleOptionViewItem &option,
	           const QModelIndex &index) const override;
	QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override;

	layout lay_out(const QRect &rect, const QFont &font, const QModelIndex &index) const;

	static constexpr int k_pictures_shown = 4;
	static constexpr int k_text_lines_max = 14;

private:
	remote_images *m_images;
};

// The story's pictures, large, one at a time: Left and Right step, Escape
// closes.
class picture_viewer : public QDialog {
	Q_OBJECT
public:
	picture_viewer(remote_images *images, const QJsonArray &pictures, int first,
	               QWidget *parent = nullptr);

	int current() const { return m_at; }

protected:
	void keyPressEvent(QKeyEvent *e) override;
	void resizeEvent(QResizeEvent *e) override;

private:
	void show_at(int i);

	remote_images *m_images;
	QJsonArray     m_pictures;
	int            m_at = 0;
	QLabel        *m_picture = nullptr;
	QLabel        *m_count = nullptr;
};

// What a click at `pos` in a card means.
struct hit {
	enum kind { none, picture, video, link, comments } what = none;
	int index = 0;   // which picture
};
hit hit_test(const layout &l, const QPoint &pos);

}  // namespace feed_cards
