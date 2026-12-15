#pragma once

#include <QUrl>
#include <QColor>
#include <QList>
#include <QPair>
#include <QPalette>
#include <QString>
#include <QStringList>
#include <QStyledItemDelegate>

#include "message_store.h"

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
	line_key_role,              // the line's id in the store
	photo_files_role,           // QStringList: its photos at full size, under messenger_app::photo_dir()
	video_files_role,           // QStringList: its videos, the same
	big_role,                   // Messenger's big like: its thumb drawn large, no bubble
	links_role,                 // QStringList: the links the page held in the message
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
// The page's buttons over a message's photos ("Open photo") out of its
// words, and a first line that is only the sender's name; the window and
// the export both clean a line with these.
QString without_buttons(const QString &text);
QString without_heading(const QString &text, const QString &sender, const QString &full);
// **The links in a message's words** (holder, 2026-12-14: a Facebook video
// linked in a message could not be watched -- no link in a line could be
// opened at all): each http(s) or www. address, in order, without the
// punctuation a sentence puts after it.
QList<QUrl> links_in(const QString &text);
// A video's page on Facebook: /watch, /reel/, /videos/, fb.watch, a shared
// video or reel. Opened with Find Media, where it can be watched.
bool facebook_video(const QUrl &url);
// A call's length from its detail, "1 hr 29 mins" -> 5340; 0 for a clock
// ("10:42 AM") or none.
int call_seconds(const QString &detail);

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
//
// **`full`, and taken off as often as it is there**: the label names the
// sender by first name, and the page printed the short name over the run
// and the whole name for a screen reader, both before the words --
// "Anna" "Anna Andersson" "Hello" as "AnnaAnna AnderssonHello". Measured
// on the holder's kept lines, masked, 2026-12-14: 94 of 115 incoming lines
// began with a name, 35 with both. `full` is the whole name as the
// conversation knows it (full_name()), and is tried first.
inline QString without_name(const QString &text, const QString &sender, const QString &said = {},
                            const QString &full = {}) {
	if (sender.isEmpty() || sender.compare(QLatin1String("You"), Qt::CaseInsensitive) == 0)
		return text;
	QStringList names;
	if (full.size() > sender.size() && full.startsWith(sender))
		names << full;
	names << sender;
	const QString first = sender.section(QLatin1Char(' '), 0, 0);
	if (first != sender && !first.isEmpty())
		names << first;
	if (said.isEmpty()) {
		// No label: a name run straight into a capital, a digit or a
		// symbol, which no sentence starts with -- as often as it repeats.
		QString t = text;
		for (int round = 0; round < 3; ++round) {
			bool took = false;
			for (const QString &name : std::as_const(names)) {
				if (!t.startsWith(name) || t.size() == name.size())
					continue;
				const QChar next = t.at(name.size());
				// Or into a letter of a script with no capitals (Arabic, as
				// measured), or into a link: neither continues a name.
				const bool caseless = next.isLetter() && !next.isLower() && !next.isUpper();
				const bool link = QStringView(t).mid(name.size()).startsWith(QLatin1String("http"));
				// Or into an opening quote: a name is not followed by one
				// without a space, a quoted message's first word is.
				const bool quote = next == QLatin1Char('"') || next == QChar(0x201C) ||
				                   next == QChar(0x201E) || next == QChar(0x00AB);
				if (next.isUpper() || next.isDigit() || caseless || link || quote ||
				    (!next.isLetterOrNumber() && !next.isSpace() && !next.isPunct())) {
					t = t.mid(name.size()).trimmed();
					took = true;
					break;
				}
				// "Anna Andersson Hello": the whole name, a space, a capital
				// -- only for the whole name, which a message rarely opens with.
				if (name == full && next.isSpace() && t.size() > name.size() + 1 &&
				    t.at(name.size() + 1).isUpper() && round > 0) {
					t = t.mid(name.size()).trimmed();
					took = true;
					break;
				}
			}
			if (!took)
				break;
		}
		return t;
	}
	for (const QString &name : names) {
		if (!text.startsWith(name) || text.size() == name.size())
			continue;
		const QString rest = text.mid(name.size()).trimmed();
		{
			// The label quotes the message: the name in front of it is the
			// page's heading over the run, unless the message itself begins
			// with it. A label may be cut short, so its start is compared.
			const int n = int(qMin<qsizetype>(40, qMin(rest.size(), said.size())));
			if (n > 0 && !said.startsWith(name) && rest.left(n) == said.left(n))
				return rest;
		}
	}
	return text;
}


// **One name per person in a conversation** (holder, 2026-12-12: "the
// names are weird"). The page labels one person's lines with the first name
// in some places and the whole name in others; a name that is the first
// word or words of another sender's, or of the conversation's title, is
// that longer name. Returns the name to show for `sender`.
QString full_name(const QString &sender, const QStringList &others, const QString &title);

// **A kept line's words as the window draws them**: an incoming line with
// its sender's names taken off the front, the whole name found among the
// conversation's senders and its title. For `hydra --messages`, which
// printed what the store kept (#site-app-export, finding 4).
QString drawn_text(const site_thread &head, const QList<site_line> &lines, const site_line &line,
                   QString *context = nullptr, bool *edited = nullptr);

// **A reply read before the label split it** (2026-12-14, the holder's kept
// lines through a masked window): "Anna replied to you", "Original
// message:", the quoted line and the reply, run together. Returns the reply
// and puts the heading and the quote in `context`, as a new reading keeps
// them; the text unchanged and `context` untouched when it is not one. The
// quote ends at an ellipsis the page cut it with, or where a sentence's end
// runs straight into a capital with no space -- the glue, not a sentence.
// With neither, the quote and the reply stay together as the text.
QString split_reply(const QString &text, QString *context);

// drawn_text for the export: what it took out of the words as extra
// fields ("context", "edited").
QString exported_text(const site_thread &head, const QList<site_line> &lines, const site_line &line,
                      QJsonObject *extra);

// An outgoing line read before the capture knew its receipt: "...see
// youSent 4h ago". The receipt off the end, run in or not.
QString without_receipt(const QString &text);

// **"Edited", the page's mark, run into a kept line's heading** (finding 7,
// 2026-12-14): "Anna" "Edited" "Anna Andersson" "Hey", as one run. Taken
// off the front where a capital, a digit or a symbol follows it, and said
// in `edited`; the text unchanged otherwise.
QString without_edited(const QString &text, bool *edited);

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
