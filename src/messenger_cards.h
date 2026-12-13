#pragma once

#include <QColor>
#include <QList>
#include <QPair>
#include <QPalette>
#include <QString>
#include <QStringList>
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
	name_shown_role,            // a group: the sender's name over their run
	call_role,                  // a call, drawn as one (call_of)
	picture_role,               // QImage: the person's picture, when it has come
	active_role,                // the list: active now
	avatar_role,                // a line: QImage beside the last of their run
	art_sizes_role,             // QVariantList of QSize: stickers and pictures, as drawn
	art_role,                   // QVariantList of QImage, null where not come yet
	bare_role,                  // art and nothing else: drawn with no bubble behind it
	context_role,               // a reply's heading and the message it quotes
	reactions_role,             // "<emoji> 2 <emoji>": the reactions, drawn on the bubble's edge
};

// A person's picture in a circle of `size`, or their initials on their
// colour while there is none; a green dot at its edge when active.
void draw_avatar(QPainter *p, const QRect &circle, const QString &name, const QImage &picture,
                 bool active, const QPalette &pal);

// **A call, out of the line the page printed for it** (holder, 2026-12-12:
// "phonecalls look like ordinary text"). The page writes a call as a line
// of its own whose parts run together -- "Missed video call9:57 PM",
// "Ana called9 mins" -- so a call is a short line ending in "call" or
// "called" with a time or a length glued to it, or one of the few phrases
// it prints with neither.
struct call_reading {
	bool is = false;
	bool missed = false;
	bool video = false;
	QString what;     // "Missed video call"
	QString detail;   // "9:57 PM", "9 mins"; empty when none
};
call_reading call_of(const QString &text);

// **The emoji in a text**, as UTF-16 (start, length) spans: a character
// followed by U+FE0F, or a pictograph from the supplementary planes, with
// the selectors, joiners and skin tones that join it. Drawn in the
// desktop's colour emoji font (#messenger-emoji).
QList<QPair<int, int>> emoji_spans(const QString &text);

// **A message's words without the name over them** (holder, 2026-12-13:
// "there is a name in the text, where there shouldn't be"). In a group the
// page prints the sender's name inside the message element, and it was read
// as the first words: "AnnaHello". Taken off where `said` -- the message as
// the page's own label quotes it -- does not begin with it; with no label,
// only where it runs straight into a capital, a digit or a symbol.
// Inline: the capture (messenger_app) and the drawing (messenger_lines) both
// call it, and neither links the other.
inline QString without_name(const QString &text, const QString &sender, const QString &said = {}) {
	if (sender.isEmpty() || sender.compare(QLatin1String("You"), Qt::CaseInsensitive) == 0)
		return text;
	QStringList names{ sender };
	const QString first = sender.section(QLatin1Char(' '), 0, 0);
	if (first != sender && !first.isEmpty())
		names << first;
	for (const QString &name : names) {
		if (!text.startsWith(name) || text.size() == name.size())
			continue;
		const QString rest = text.mid(name.size()).trimmed();
		if (!said.isEmpty()) {
			// The label quotes the message: the name in front of it is the
			// page's heading over the run, unless the message itself begins
			// with it. A label may be cut short, so its start is compared.
			const int n = int(qMin<qsizetype>(40, qMin(rest.size(), said.size())));
			if (n > 0 && !said.startsWith(name) && rest.left(n) == said.left(n))
				return rest;
			continue;
		}
		// No label to go by: only a name run straight into a capital, a
		// digit or a symbol, which no sentence starts with.
		const QChar next = text.at(name.size());
		if (next.isUpper() || next.isDigit() || (!next.isLetterOrNumber() && !next.isSpace() && !next.isPunct()))
			return rest;
	}
	return text;
}


// **One name per person in a conversation** (holder, 2026-12-12: "the
// names are weird"). The page labels one person's lines with the first name
// in some places and the whole name in others; a name that is the first
// word or words of another sender's, or of the conversation's title, is
// that longer name. Returns the name to show for `sender`.
QString full_name(const QString &sender, const QStringList &others, const QString &title);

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
		QRect name, bubble, photos, art, context, text, earlier, foot, reactions;
		int height = 0;
	};
	static layout lay_out(const QRect &rect, const QFont &font, const QModelIndex &index);
};

}  // namespace messenger_cards
