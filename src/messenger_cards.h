#pragma once

#include <QColor>
#include <QPalette>
#include <QString>
#include <QStyledItemDelegate>

// The Messenger window drawn as a chat is (project.md, #messenger-design):
// conversations as rows with a person's initials, name, time and last line;
// messages as bubbles, one's own on the right, a name once per run of one
// sender's lines, days as small centred labels. The items keep their whole
// text as DisplayRole, which is what a screen reader and the drivers read;
// these delegates only draw it.
namespace messenger_cards {

enum role {
	// The conversation list.
	title_role = Qt::UserRole + 10,
	snippet_role,
	when_role,                  // already a display string
	unread_role,
	// The messages.
	day_role,                   // a day label, not a message
	sender_role,
	text_role,
	time_role,                  // already a display string
	outgoing_role,
	failed_role,
	earlier_role,               // earlier wordings, one per line
	run_start_role,             // first of a run of one sender's lines: name shown
	run_end_role,               // last of the run: the space after it is wider
	photos_role,                // QPixmap: the message's photos side by side
};

// Up to two letters for a person or a group: "Ana Lind" -> "AL".
QString initials(const QString &name);
// A colour of the name's own, the same every time, dark enough for white
// letters on either kind of desktop.
QColor badge_colour(const QString &name);
// One's own bubble and another's: tints of the base, so the text's colour
// reads on both, on a light desktop and a dark one (2026-12-11).
QColor own_bubble(const QPalette &pal);
QColor their_bubble(const QPalette &pal);

class thread_delegate : public QStyledItemDelegate {
	Q_OBJECT
public:
	using QStyledItemDelegate::QStyledItemDelegate;
	void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override;
	QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override;
};

class line_delegate : public QStyledItemDelegate {
	Q_OBJECT
public:
	using QStyledItemDelegate::QStyledItemDelegate;
	void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override;
	QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override;

	// Where a message's parts land, for drawing and for its height.
	struct layout {
		QRect name, bubble, photos, text, earlier, foot;
		int height = 0;
	};
	static layout lay_out(const QRect &rect, const QFont &font, const QModelIndex &index);
};

}  // namespace messenger_cards
