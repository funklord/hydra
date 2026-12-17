#include "messenger_cards.h"

#include "messenger_lines.h"

#include <QAbstractItemView>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QTextLayout>
#include <cmath>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QRegularExpression>

namespace messenger_cards {

namespace {

const int k_pad = 8;          // around a row, around a bubble's text
const int k_badge = 36;       // the initials' circle
const int k_gap = 4;          // between lines of one sender
const int k_run_gap = 10;     // after a sender's run
const int k_radius = 12;      // a bubble's corners
const int k_call_icon = 32;   // a call's round icon
const int k_face = 28;        // a person's picture beside their run

QColor mix(const QColor &a, const QColor &b, double t) {
	return QColor::fromRgbF(float(a.redF() * (1 - t) + b.redF() * t),
	                        float(a.greenF() * (1 - t) + b.greenF() * t),
	                        float(a.blueF() * (1 - t) + b.blueF() * t));
}

bool dark(const QPalette &pal) {
	return pal.color(QPalette::Base).lightness() < 128;
}

// Not sent: a red that reads on the bubble, light or dark.
QColor alarm(const QPalette &pal) {
	return dark(pal) ? QColor(240, 110, 110) : QColor(190, 30, 30);
}

QFont smaller(const QFont &f) {
	QFont s = f;
	if (s.pointSizeF() > 0)
		s.setPointSizeF(s.pointSizeF() * 0.85);
	else if (s.pixelSize() > 0)
		s.setPixelSize(qMax(8, s.pixelSize() * 85 / 100));
	return s;
}

// The width a bubble may take: most of the list, never all of it, so the
// side a line sits on still says whose it is.
int bubble_max(const QRect &rect) {
	return qMax(120, rect.width() * 7 / 10);
}

// **Emoji in colour** (holder, 2026-12-12). Qt 6.8 takes a character's
// glyph from the text's font when that font has one, emoji selector or not,
// so a heart with U+FE0F after it -- the commonest reaction -- was drawn as
// a black text heart (DejaVu has one). The runs that are emoji are drawn in
// the desktop's colour emoji font instead: a character followed by U+FE0F,
// or one from the planes' pictographic blocks, with what joins it.
QString emoji_family() {
	static const QString family = [] {
		for (const QString &f : QFontDatabase::families())
			if (f.contains(QLatin1String("Color Emoji"), Qt::CaseInsensitive) ||
			    f.compare(QLatin1String("Twemoji"), Qt::CaseInsensitive) == 0 ||
			    f.contains(QLatin1String("Apple Color Emoji")))
				return f;
		return QString();
	}();
	return family;
}

bool pictographic(char32_t c) {
	return (c >= 0x1F000 && c <= 0x1FAFF) || (c >= 0x2600 && c <= 0x27BF) || (c >= 0x2B00 && c <= 0x2BFF) ||
	       c == 0x2764 || c == 0x2122 || c == 0x2139 || (c >= 0x2194 && c <= 0x21AA) ||
	       (c >= 0x231A && c <= 0x23FF) || c == 0x3030 || c == 0x303D;
}

// The big like's size: four times the text's.
QFont big_font(const QFont &font) {
	QFont f = font;
	if (f.pointSizeF() > 0)
		f.setPointSizeF(f.pointSizeF() * 4);
	else
		f.setPixelSize(qMax(1, f.pixelSize()) * 4);
	return f;
}

// The emoji runs in `text`, as ranges in a layout's terms.
QList<QTextLayout::FormatRange> emoji_runs(const QString &text, const QFont &font) {
	QList<QTextLayout::FormatRange> runs;
	const QString family = emoji_family();
	if (family.isEmpty())
		return runs;
	QTextCharFormat colour;
	colour.setFontFamilies(QStringList{ family });
	colour.setFontPointSize(font.pointSizeF() > 0 ? font.pointSizeF() : 10);
	for (const QPair<int, int> &span : emoji_spans(text))
		runs.append({ span.first, span.second, colour });
	return runs;
}

// Wrapped text with its emoji runs in colour: laid out to `width`, its
// height said, and drawn at `at` when a painter is given.
int emoji_text(QPainter *p, const QPoint &at, const QString &text, const QFont &font, int width,
               const QColor &ink = QColor()) {
	// A kept line break is a line break: QTextLayout breaks at U+2028, and
	// draws a '\n' as nothing. Same length, so the emoji spans still fit.
	QTextLayout layout(QString(text).replace(QLatin1Char('\n'), QChar::LineSeparator), font);
	QTextOption option;
	option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
	layout.setTextOption(option);
	// **A link looks like one** (holder, 2026-12-15: "video links I sent
	// that look like messages"): underlined, so the address and the
	// preview's title under it read as a link a click opens.
	QList<QTextLayout::FormatRange> runs = emoji_runs(text, font);
	static const QRegularExpression address(QStringLiteral("https?://\\S+"));
	for (auto it = address.globalMatch(text); it.hasNext();) {
		const QRegularExpressionMatch m = it.next();
		QTextCharFormat link;
		link.setFontUnderline(true);
		runs.append({ int(m.capturedStart()), int(m.capturedLength()), link });
	}
	layout.setFormats(runs);
	layout.beginLayout();
	qreal y = 0;
	const qreal leading = QFontMetricsF(font).leading();
	for (;;) {
		QTextLine line = layout.createLine();
		if (!line.isValid())
			break;
		line.setLineWidth(width);
		line.setPosition(QPointF(0, y));
		y += line.height() + leading;
	}
	layout.endLayout();
	if (p) {
		p->save();
		if (ink.isValid())
			p->setPen(ink);
		layout.draw(p, at);
		p->restore();
	}
	return int(std::ceil(y));
}

// The width the widest line takes, for a bubble that fits its words.
int emoji_text_width(const QString &text, const QFont &font, int width) {
	// A kept line break is a line break: QTextLayout breaks at U+2028, and
	// draws a '\n' as nothing. Same length, so the emoji spans still fit.
	QTextLayout layout(QString(text).replace(QLatin1Char('\n'), QChar::LineSeparator), font);
	QTextOption option;
	option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
	layout.setTextOption(option);
	layout.setFormats(emoji_runs(text, font));
	layout.beginLayout();
	qreal widest = 0;
	for (;;) {
		QTextLine line = layout.createLine();
		if (!line.isValid())
			break;
		line.setLineWidth(width);
		widest = qMax(widest, line.naturalTextWidth());
	}
	layout.endLayout();
	return int(std::ceil(widest));
}

// A handset, or a camera for a video call, drawn rather than taken from a
// font, so it is there on every desktop.
void draw_call_glyph(QPainter *p, const QRectF &r, bool video, const QColor &c) {
	p->save();
	p->setPen(Qt::NoPen);
	p->setBrush(c);
	if (video) {
		const QRectF body(r.left(), r.top() + r.height() * 0.2, r.width() * 0.68, r.height() * 0.6);
		p->drawRoundedRect(body, 2.5, 2.5);
		QPolygonF lens;
		lens << QPointF(body.right() + 1, r.center().y())
		     << QPointF(r.right(), r.top() + r.height() * 0.22)
		     << QPointF(r.right(), r.bottom() - r.height() * 0.22);
		p->drawPolygon(lens);
	} else {
		// A handset: two ear pieces joined by an arc.
		QPainterPath path;
		const qreal w = r.width(), h = r.height();
		path.moveTo(r.left() + w * 0.08, r.top() + h * 0.30);
		path.cubicTo(r.left() + w * 0.10, r.top() + h * 0.75, r.left() + w * 0.25, r.top() + h * 0.90,
		             r.left() + w * 0.70, r.top() + h * 0.92);
		path.lineTo(r.left() + w * 0.92, r.top() + h * 0.70);
		path.lineTo(r.left() + w * 0.72, r.top() + h * 0.52);
		path.lineTo(r.left() + w * 0.58, r.top() + h * 0.66);
		path.cubicTo(r.left() + w * 0.45, r.top() + h * 0.60, r.left() + w * 0.38, r.top() + h * 0.52,
		             r.left() + w * 0.33, r.top() + h * 0.42);
		path.lineTo(r.left() + w * 0.47, r.top() + h * 0.28);
		path.lineTo(r.left() + w * 0.30, r.top() + h * 0.08);
		path.closeSubpath();
		p->drawPath(path);
	}
	p->restore();
}

}  // namespace

QList<QPair<int, int>> emoji_spans(const QString &text) {
	QList<QPair<int, int>> spans;
	const auto codes = text.toUcs4();
	int at = 0;   // UTF-16 position of codes[i]
	int start = -1;
	for (qsizetype i = 0; i < codes.size(); ++i) {
		const char32_t c = codes[i];
		const int width = c > 0xFFFF ? 2 : 1;
		const bool next_vs = i + 1 < codes.size() && codes[i + 1] == 0xFE0F;
		const bool joins = c == 0xFE0F || c == 0x200D || (c >= 0x1F3FB && c <= 0x1F3FF) ||
		                   (c >= 0xE0020 && c <= 0xE007F) || c == 0x20E3;
		const bool emoji = joins ? start >= 0 : (next_vs || (c >= 0x1F000 && pictographic(c)));
		if (emoji && start < 0)
			start = at;
		if (!emoji && start >= 0) {
			spans.append({ start, at - start });
			start = -1;
		}
		at += width;
	}
	if (start >= 0)
		spans.append({ start, at - start });
	return spans;
}

call_reading call_of(const QString &text) {
	call_reading c;
	const QString t = text.simplified();
	if (t.isEmpty() || t.size() > 90)
		return c;
	// What it says, then a clock or a length, glued on or, since the walk
	// keeps the page's line breaks (2026-12-14), on a line of its own.
	static const QRegularExpression glued(
	  QStringLiteral("^(.{0,60}?\\b(?:call|called|calling))\\s*"
	                 "(\\d{1,2}[:.]\\d{2}(?:\\s*[AaPp]\\.?[Mm]\\.?)?(?:\\s.{0,20})?"
	                 "|\\d+\\s*(?:s|sec|secs|seconds?|m|min|mins|minutes?|h|hr|hrs|hours?)\\b.{0,20})$"),
	  QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
	// Or one of the lines it prints with neither.
	static const QRegularExpression bare(
	  QStringLiteral("^(?:missed (?:video |audio |voice )?call|(?:video |audio |voice )?call ended|"
	                 "the (?:video |audio )?call ended|you missed (?:a |an )?(?:video |audio )?call.{0,60}|"
	                 ".{1,60} missed your (?:video |audio )?call|.{1,60} started (?:a |an )?(?:video |audio )?call)$"),
	  QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
	const QRegularExpressionMatch m = glued.match(t);
	if (m.hasMatch()) {
		c.what = m.captured(1).trimmed();
		c.detail = m.captured(2).trimmed();
		// The card's button, run into the clock: "5:36 PMCall again"
		// (2026-12-14, the holder's kept lines through a masked window).
		static const QRegularExpression button(
		  QStringLiteral("\\s*(?:call again|call back|join|rejoin)$"), QRegularExpression::CaseInsensitiveOption);
		c.detail.remove(button);
	} else if (bare.match(t).hasMatch()) {
		c.what = t;
	} else {
		return c;
	}
	c.is = true;
	c.missed = c.what.contains(QStringLiteral("missed"), Qt::CaseInsensitive);
	c.video = c.what.contains(QStringLiteral("video"), Qt::CaseInsensitive);
	return c;
}

QList<QUrl> links_in(const QString &text) {
	static const QRegularExpression address(
	  QStringLiteral("\\b(?:https?://|www\\.)[^\\s<>\"\u201c\u201d]+"),
	  QRegularExpression::CaseInsensitiveOption);
	QList<QUrl> out;
	auto it = address.globalMatch(text);
	while (it.hasNext() && out.size() < 20) {
		QString a = it.next().captured(0);
		while (!a.isEmpty() && QStringLiteral(".,;:!?)]}'\u2019").contains(a.back()))
			a.chop(1);
		const QUrl url = QUrl::fromUserInput(a);
		if (url.isValid() && (url.scheme() == QLatin1String("http") || url.scheme() == QLatin1String("https")) &&
		    !out.contains(url))
			out << url;
	}
	return out;
}

bool facebook_video(const QUrl &url) {
	const QString host = url.host().toLower();
	if (host == QLatin1String("fb.watch"))
		return true;
	if (host != QLatin1String("facebook.com") && !host.endsWith(QLatin1String(".facebook.com")))
		return false;
	static const QRegularExpression page(
	  QStringLiteral("^/(?:watch/?$|reel/|share/[vr]/|[^/]+/videos/|video\\.php)"));
	return page.match(url.path()).hasMatch() ||
	       (url.path().startsWith(QLatin1String("/watch")) && url.query().contains(QLatin1String("v=")));
}

int call_seconds(const QString &detail) {
	static const QRegularExpression part(
	  QStringLiteral("(\\d+)\\s*(h|hr|hrs|hours?|m|min|mins|minutes?|s|sec|secs|seconds?)\\b"),
	  QRegularExpression::CaseInsensitiveOption);
	if (detail.contains(QLatin1Char(':')))
		return 0;   // a clock, when it was; not how long
	int total = 0;
	auto it = part.globalMatch(detail);
	while (it.hasNext()) {
		const QRegularExpressionMatch m = it.next();
		const int n = m.captured(1).toInt();
		const QChar unit = m.captured(2).at(0).toLower();
		total += unit == QLatin1Char('h') ? n * 3600 : unit == QLatin1Char('m') ? n * 60 : n;
	}
	return total;
}

QString full_name(const QString &sender, const QStringList &others, const QString &title) {
	if (sender.isEmpty())
		return sender;
	QString best = sender;
	const auto consider = [&](const QString &longer) {
		if (longer.size() > best.size() && longer.startsWith(sender + QLatin1Char(' ')))
			best = longer;
	};
	for (const QString &o : others)
		consider(o);
	consider(title);
	return best;
}

QString split_reply(const QString &text, QString *context) {
	static const QRegularExpression shape(
	  QStringLiteral("^(.{1,120}? replied to .{1,80}?)\\s*Original message:\\s*(.+)$"),
	  QRegularExpression::DotMatchesEverythingOption);
	const QRegularExpressionMatch m = shape.match(text);
	if (!m.hasMatch())
		return text;
	const QString head = m.captured(1).trimmed();
	const QString rest = m.captured(2);
	// Where the quote ends: after an ellipsis that something follows, or
	// after a sentence's end (or an emoji) with a capital straight after it.
	int cut = -1;
	const int dots = int(rest.indexOf(QChar(0x2026)));
	if (dots > 0 && dots + 1 < rest.size())
		cut = dots + 1;
	if (cut < 0) {
		static const QRegularExpression end_then_capital(
		  QStringLiteral("(?:[.!?)]|[\\x{1F300}-\\x{1FAFF}\\x{2600}-\\x{27BF}]\\x{FE0F}?)(?=\\p{Lu})"));
		const QRegularExpressionMatch e = end_then_capital.match(rest);
		if (e.hasMatch())
			cut = int(e.capturedEnd());
	}
	if (cut < 0) {
		// Last: a word run straight into a capitalised one, "goodWe" --
		// a reply is known to be here, so this is the likeliest seam.
		static const QRegularExpression camel(QStringLiteral("\\p{Ll}(?=\\p{Lu}\\p{Ll})"));
		const QRegularExpressionMatch e = camel.match(rest);
		if (e.hasMatch())
			cut = int(e.capturedEnd());
	}
	if (context)
		*context = cut > 0 ? head + QStringLiteral(": ") + rest.left(cut).trimmed() : head;
	return cut > 0 ? rest.mid(cut).trimmed() : rest.trimmed();
}

QString without_receipt(const QString &text) {
	static const QRegularExpression receipt(
	  QStringLiteral("\\s*(?:Sent|Seen|Delivered) (?:\\d+\\s?[a-z]{1,7} ago|just now)$"));
	// An older one with no age, run straight onto the last word: "thanksSent".
	static const QRegularExpression bare(
	  QStringLiteral("(?<=[\\p{Ll}\\p{P}])(?:Sent|Seen|Delivered)$"));
	QString t = text;
	t.remove(receipt);
	t.remove(bare);
	return t.isEmpty() ? text : t;
}

QString without_edited(const QString &text, bool *edited) {
	static const QLatin1String mark("Edited");
	if (!text.startsWith(mark) || text.size() == mark.size())
		return text;
	const QChar next = text.at(mark.size());
	if (!(next.isUpper() || next.isDigit() || (!next.isLetterOrNumber() && !next.isSpace())))
		return text;
	if (edited)
		*edited = true;
	return text.mid(mark.size()).trimmed();
}

// **The page's buttons over a message's photos** (the 0.72-018 trial: 9
// lines read "Open photo" once or four times, under "<name> sent 7
// photos"): each a line of its own in the kept text, and no word of the
// message. Taken out wherever they are.
//
// **The big like, by its name** (holder, 2026-12-15: "it says 'Thumbs up
// sign'"): Messenger's thumbs-up sent on its own is a picture whose alt is
// the character's Unicode name, kept as words; a line that is only that
// name is the thumbs-up emoji it shows.
QString without_buttons(const QString &text) {
	static const QRegularExpression button(
	  QStringLiteral("^(?:Open (?:photo|video|attachment|GIF|sticker))$"),
	  QRegularExpression::CaseInsensitiveOption);
	static const QRegularExpression like(QStringLiteral("^thumbs up sign$"), QRegularExpression::CaseInsensitiveOption);
	const bool buttons = text.contains(QLatin1String("Open "), Qt::CaseInsensitive);
	const bool likes = text.contains(QLatin1String("humbs up"), Qt::CaseInsensitive);
	if (!buttons && !likes)
		return text;
	QStringList kept;
	for (const QString &part : text.split(QLatin1Char('\n'))) {
		if (button.match(part.trimmed()).hasMatch())
			continue;
		kept << (like.match(part.trimmed()).hasMatch() ? QStringLiteral("\U0001F44D") : part);
	}
	return kept.join(QLatin1Char('\n')).trimmed();
}

// **A name heading on a line of its own** (the trial: ~13 lines read
// "<name>\n<words>" or "<name>\nAudio call..."): the page prints the
// sender's name over the first of a run, and the walk that keeps line
// breaks keeps it as the first line. Taken off when that line is the
// sender's name, their full name, or their first name.
QString without_heading(const QString &text, const QString &sender, const QString &full) {
	const QString given = sender.section(QLatin1Char(' '), 0, 0);
	// The heading alone (the 0.72-022 trial: 28 lines whose whole text was a
	// name): a message whose photos were not read, its name left as words.
	const QString whole = text.trimmed();
	if (!whole.isEmpty() && (whole == sender || whole == full || whole == given))
		return QString();
	const int nl = int(text.indexOf(QLatin1Char('\n')));
	if (nl <= 0)
		return text;
	const QString first = text.left(nl).trimmed();
	if (first.isEmpty() || (first != sender && first != full && first != given))
		return text;
	return text.mid(nl + 1).trimmed();
}

QString drawn_text(const site_thread &head, const QList<site_line> &lines, const site_line &raw,
                   QString *context, bool *edited) {
	site_line line = raw;
	line.text = without_buttons(raw.text);
	if (line.outgoing || line.sender.isEmpty()) {
		const QString text = line.outgoing ? without_receipt(line.text) : line.text;
		return line.extra.contains(QLatin1String("context")) ? text : split_reply(text, context);
	}
	QStringList senders;
	for (const site_line &l : lines)
		if (!l.outgoing && !l.sender.isEmpty() && !senders.contains(l.sender))
			senders << l.sender;
	const QString full = full_name(line.sender, senders, head.title);
	QString text = without_name(without_heading(line.text, line.sender, full), line.sender, {}, full);
	bool was = false;
	text = without_edited(text, &was);
	if (was) {
		text = without_name(text, line.sender, {}, full);
		if (edited)
			*edited = true;
	}
	if (line.extra.contains(QLatin1String("context")))
		return text;
	// The reply's own words may open with the name again, printed under
	// the quote: "...quote<emoji>Anna AnderssonThanks".
	return without_name(split_reply(text, context), line.sender, {}, full);
}

QString exported_text(const site_thread &head, const QList<site_line> &lines, const site_line &line,
                      QJsonObject *extra) {
	QString context;
	bool edited = false;
	QString text = drawn_text(head, lines, line, &context, &edited);
	// **A call as fields** (the trial: "Missed audio call\n10:42 AM\nCall
	// again" as words): its kind, missed or how long, and the page's clock
	// and button out of the text.
	const call_reading call = call_of(text);
	if (call.is && extra) {
		QJsonObject c{ { QStringLiteral("kind"), call.video ? QStringLiteral("video") : QStringLiteral("audio") },
		               { QStringLiteral("missed"), call.missed } };
		const int length = call_seconds(call.detail);
		if (length > 0)
			c.insert(QStringLiteral("seconds"), length);
		extra->insert(QStringLiteral("call"), c);
		// What was said is nothing: the fields have it (the third trial).
		text.clear();
	}
	// "<name> sent 7 photos": how many the message holds, which the page
	// may draw fewer of.
	static const QRegularExpression sent_photos(QStringLiteral("\\bsent (\\d{1,3}) (?:photos|videos|attachments)\\b"));
	const QRegularExpressionMatch n = sent_photos.match(text);
	if (n.hasMatch() && extra)
		extra->insert(QStringLiteral("photo_count"), n.captured(1).toInt());
	// Nor is the page's own heading over them anybody's words.
	static const QRegularExpression heading(
	  QStringLiteral("^.{1,80} sent (?:\\d{1,3}|an?) (?:photos?|videos?|attachments?|pictures?)\\.?$"));
	if (extra && !text.contains(QLatin1Char('\n')) && heading.match(text).hasMatch() &&
	    (n.hasMatch() || line.extra.contains(QLatin1String("photos")) || line.extra.contains(QLatin1String("videos"))))
		text.clear();
	if (extra && !context.isEmpty())
		extra->insert(QStringLiteral("context"), context);
	if (extra && edited)
		extra->insert(QStringLiteral("edited"), true);
	return text;
}

QString initials(const QString &name) {
	static const QRegularExpression words(QStringLiteral("[\\s\\-]+"));
	QString out;
	for (const QString &w : name.split(words, Qt::SkipEmptyParts)) {
		for (const QChar c : w)
			if (c.isLetterOrNumber()) {
				out += c.toUpper();
				break;
			}
		if (out.size() == 2)
			break;
	}
	return out.isEmpty() ? QStringLiteral("?") : out;
}

QColor badge_colour(const QString &name) {
	// A hue of the name's own; saturation and lightness fixed where white
	// letters read, whatever the desktop.
	// FNV-1a over the name's UTF-16, not qHash: Qt seeds its string hash
	// per process, so a person's colour changed between runs (measured).
	quint32 h = 2166136261u;
	for (const QChar c : name) {
		h ^= c.unicode();
		h *= 16777619u;
	}
	const int hue = int(h % 360);
	return QColor::fromHsl(hue, 120, 95);
}

QColor own_bubble(const QPalette &pal) {
	return mix(pal.color(QPalette::Base), pal.color(QPalette::Highlight), 0.25);
}

QColor their_bubble(const QPalette &pal) {
	return mix(pal.color(QPalette::Base), pal.color(QPalette::Text), dark(pal) ? 0.12 : 0.07);
}

void draw_avatar(QPainter *p, const QRect &circle, const QString &name, const QImage &picture,
                 bool active, const QPalette &pal) {
	p->save();
	p->setRenderHint(QPainter::Antialiasing);
	p->setRenderHint(QPainter::SmoothPixmapTransform);
	QPainterPath round;
	round.addEllipse(QRectF(circle));
	if (!picture.isNull()) {
		p->setClipPath(round);
		// Filled, centred: a picture not square is cut, not squeezed.
		const QSize s = picture.size().scaled(circle.size(), Qt::KeepAspectRatioByExpanding);
		p->drawImage(QRect(QPoint(circle.center().x() - s.width() / 2 + 1, circle.center().y() - s.height() / 2 + 1), s),
		             picture);
		p->setClipping(false);
	} else {
		p->setPen(Qt::NoPen);
		p->setBrush(badge_colour(name));
		p->drawEllipse(circle);
		QFont letters = p->font();
		letters.setBold(true);
		if (circle.height() < 30 && letters.pointSizeF() > 0)
			letters.setPointSizeF(letters.pointSizeF() * circle.height() / 36.0 + 1);
		p->setFont(letters);
		p->setPen(Qt::white);
		p->drawText(circle, Qt::AlignCenter, initials(name));
	}
	if (active) {
		// The app's green, ringed in the list's own background.
		const int d = qMax(8, circle.width() * 3 / 10);
		const QRect dot(circle.right() - d + 2, circle.bottom() - d + 2, d, d);
		p->setPen(QPen(pal.color(QPalette::Base), 2));
		p->setBrush(QColor(0x31, 0xa2, 0x4c));
		p->drawEllipse(dot);
	}
	p->restore();
}

// --- the conversation list ---------------------------------------------------

QSize thread_delegate::sizeHint(const QStyleOptionViewItem &option, const QModelIndex &) const {
	const QFontMetrics fm(option.font);
	return QSize(200, qMax(k_badge, 2 * fm.lineSpacing() + 2) + 2 * k_pad);
}

void thread_delegate::paint(QPainter *p, const QStyleOptionViewItem &option,
                            const QModelIndex &index) const {
	p->save();
	p->setRenderHint(QPainter::Antialiasing);
	const QPalette &pal = option.palette;
	const bool selected = option.state & QStyle::State_Selected;
	const bool hovered = option.state & QStyle::State_MouseOver;
	const bool unread = index.data(unread_role).toBool();
	// **The chosen row on a tint, in the text's own colour**, with the
	// highlight as a bar at its edge. The style's selection is the
	// highlight under its highlighted text -- on the holder's desktop white
	// on a light blue, which they could not read (2026-12-11).
	if (selected || hovered) {
		const QRect row = option.rect.adjusted(2, 1, -2, -1);
		QPainterPath path;
		path.addRoundedRect(row, 6, 6);
		p->fillPath(path, selected ? own_bubble(pal) : their_bubble(pal));
		if (selected)
			p->fillRect(QRect(row.left(), row.top() + 6, 3, row.height() - 12),
			            pal.color(QPalette::Highlight));
	}
	const QColor ink = pal.color(QPalette::Text);
	const QColor soft = pal.color(QPalette::PlaceholderText);

	const QRect r = option.rect.adjusted(k_pad, k_pad, -k_pad, -k_pad);
	const QString title = index.data(title_role).toString();
	const QRect badge(r.left(), r.center().y() - k_badge / 2, k_badge, k_badge);
	p->setFont(option.font);
	draw_avatar(p, badge, title, index.data(picture_role).value<QImage>(),
	            index.data(active_role).toBool(), pal);

	const int left = badge.right() + k_pad;
	const QFontMetrics fm(option.font);
	const QFont small = smaller(option.font);
	const QFontMetrics sm(small);
	const QString when = index.data(when_role).toString();
	const int when_w = when.isEmpty() ? 0 : sm.horizontalAdvance(when) + k_pad;
	const int top = r.center().y() - fm.lineSpacing();
	QFont name = option.font;
	name.setWeight(unread ? QFont::Bold : QFont::DemiBold);
	p->setFont(name);
	p->setPen(ink);
	const QRect name_r(left, top, r.right() - left - when_w, fm.lineSpacing());
	p->drawText(name_r, Qt::AlignLeft | Qt::AlignVCenter,
	            QFontMetrics(name).elidedText(title, Qt::ElideRight, name_r.width()));
	if (!when.isEmpty()) {
		p->setFont(small);
		p->setPen(unread ? pal.color(QPalette::Highlight) : soft);
		p->drawText(QRect(r.right() - when_w, top, when_w, fm.lineSpacing()),
		            Qt::AlignRight | Qt::AlignVCenter, when);
	}
	const int dot = unread ? sm.height() / 2 + 2 : 0;
	const QRect line(left, top + fm.lineSpacing(), r.right() - left - (dot ? dot + k_pad : 0), fm.lineSpacing());
	QFont said = option.font;
	said.setBold(unread);
	p->setFont(said);
	p->setPen(unread ? ink : soft);
	{
		// Its emoji in colour too (#messenger-emoji): cut to the line by the
		// text font, a little short, since a colour emoji is the wider.
		const QString cut = QFontMetrics(said).elidedText(index.data(snippet_role).toString().simplified(),
		                                                  Qt::ElideRight, line.width() * 9 / 10);
		const int h = emoji_text(nullptr, {}, cut, said, 1 << 16);
		p->save();
		p->setClipRect(line);
		emoji_text(p, QPoint(line.left(), line.center().y() - h / 2), cut, said, 1 << 16,
		           unread ? ink : soft);
		p->restore();
	}
	if (unread) {
		p->setPen(Qt::NoPen);
		p->setBrush(pal.color(QPalette::Highlight));
		p->drawEllipse(QRect(r.right() - dot, line.center().y() - dot / 2, dot, dot));
	}
	p->restore();
}

// --- the messages ------------------------------------------------------------

line_delegate::layout line_delegate::lay_out(const QRect &rect, const QFont &font,
                                             const QModelIndex &index) {
	layout l;
	const QFontMetrics fm(font);
	const QFontMetrics sm(smaller(font));
	if (index.data(day_role).toBool()) {
		// A heading of more than one line: the conversation's opening card.
		const int n = int(index.data(Qt::DisplayRole).toString().count(QLatin1Char('\n'))) + 1;
		l.height = n * sm.lineSpacing() + 2 * k_pad + k_run_gap;
		return l;
	}
	const bool own = index.data(outgoing_role).toBool();
	const bool start = index.data(run_start_role).toBool();
	const int max = bubble_max(rect);
	int y = rect.top() + (start ? k_run_gap / 2 : 0);
	const QString sender = index.data(sender_role).toString();
	if (start && !own && !sender.isEmpty() && index.data(name_shown_role).toBool()) {
		l.name = QRect(rect.left() + k_pad + k_face + k_pad / 2 + k_radius / 2, y, max, sm.lineSpacing());
		y += l.name.height() + 2;
	}
	const int inner_max = max - 2 * k_pad;
	int inner_w = 0, inner_h = 0;
	const QPixmap photos = index.data(photos_role).value<QPixmap>();
	QSize photo_size;
	if (!photos.isNull()) {
		photo_size = photos.size();
		if (photo_size.width() > inner_max)
			photo_size.scale(inner_max, photo_size.height(), Qt::KeepAspectRatio);
		inner_w = photo_size.width();
		inner_h += photo_size.height();
	}
	// Stickers and pictures from the site's servers, side by side at the
	// size the page drew them, scaled down together if wider than the bubble.
	QSize art_size;
	{
		const QVariantList sizes = index.data(art_sizes_role).toList();
		int w = 0, h = 0;
		for (const QVariant &v : sizes) {
			const QSize z = v.toSize();
			w += z.width() + (w ? k_gap : 0);
			h = qMax(h, z.height());
		}
		if (w > 0) {
			art_size = QSize(w, h);
			if (w > inner_max)
				art_size.scale(inner_max, h, Qt::KeepAspectRatio);
			inner_w = qMax(inner_w, art_size.width());
			if (inner_h)
				inner_h += k_gap;
			inner_h += art_size.height();
		}
	}
	// A reply's heading and what it quotes, small and set off, over the
	// message (#messenger-calls).
	const QString context = index.data(context_role).toString();
	QRect context_r;
	if (!context.isEmpty()) {
		// Laid out as it is drawn: italic, and with its emoji in colour --
		// it was measured upright and drawn with a font that has no emoji,
		// a box where the quote had a smile (2026-12-14).
		QFont quoted = smaller(font);
		quoted.setItalic(true);
		context_r = QRect(0, 0, emoji_text_width(context, quoted, inner_max - 6) + 6,
		                  emoji_text(nullptr, {}, context, quoted, inner_max - 6));
		inner_w = qMax(inner_w, context_r.width());
		if (inner_h)
			inner_h += k_gap;
		context_r.moveTop(inner_h);
		inner_h += context_r.height() + k_gap;
	}
	const bool is_call = index.data(call_role).toBool();
	const QString text = index.data(text_role).toString();
	QRect text_r;
	if (is_call) {
		// A call: its icon in a circle, what it was beside it in bold, and
		// its clock or length under that (#messenger-calls).
		const call_reading c = call_of(text);
		QFont bold = font;
		bold.setBold(true);
		// Rounded up from the fractional advance: the integer one rounds
		// down, and elidedText measures the true width, so a title a
		// fraction wider than its rounded width was cut to "Missed video c..."
		// (2026-12-14).
		const int w = k_call_icon + k_pad +
		              int(std::ceil(qMax(QFontMetricsF(bold).horizontalAdvance(c.what),
		                                 QFontMetricsF(smaller(font)).horizontalAdvance(c.detail)))) + 1;
		text_r = QRect(0, 0, qMin(w, inner_max), qMax(k_call_icon, fm.lineSpacing() + sm.lineSpacing()));
		inner_w = qMax(inner_w, text_r.width());
		inner_h += text_r.height();
	} else if (!text.isEmpty()) {
		const QFont &tf = index.data(big_role).toBool() ? big_font(font) : font;
		text_r = QRect(0, 0, emoji_text_width(text, tf, inner_max), emoji_text(nullptr, {}, text, tf, inner_max));
		inner_w = qMax(inner_w, text_r.width());
		if (inner_h)
			inner_h += k_gap;
		text_r.moveTop(inner_h);
		inner_h += text_r.height();
	}
	const QString earlier = index.data(earlier_role).toString();
	QRect earlier_r;
	if (!earlier.isEmpty()) {
		earlier_r = sm.boundingRect(QRect(0, 0, inner_max, 1 << 20), Qt::TextWordWrap, earlier);
		inner_w = qMax(inner_w, earlier_r.width());
		inner_h += k_gap;
		earlier_r.moveTop(inner_h);
		inner_h += earlier_r.height();
	}
	QString foot = index.data(time_role).toString();
	if (index.data(failed_role).toBool())
		foot = foot.isEmpty() ? QStringLiteral("Not sent") : QStringLiteral("Not sent · ") + foot;
	QRect foot_r;
	if (!foot.isEmpty()) {
		const int fw = sm.horizontalAdvance(foot);
		inner_w = qMax(inner_w, fw);
		inner_h += 2;
		foot_r = QRect(0, inner_h, fw, sm.lineSpacing());
		inner_h += foot_r.height();
	}
	inner_w = qMax(inner_w, 2 * k_radius);
	const int bw = inner_w + 2 * k_pad, bh = inner_h + k_pad + k_pad / 2;
	// Another's bubbles leave room on the left for their picture, drawn
	// beside the last of their run, as the app does.
	const int bx = own ? rect.right() - k_pad - bw : rect.left() + k_pad + k_face + k_pad / 2;
	l.bubble = QRect(bx, y, bw, bh);
	const QPoint in(bx + k_pad, y + k_pad / 2 + 2);
	if (!photos.isNull())
		l.photos = QRect(in, photo_size);
	if (art_size.isValid())
		l.art = QRect(QPoint(in.x(), in.y() + (photos.isNull() ? 0 : photo_size.height() + k_gap)), art_size);
	if (!context_r.isNull())
		l.context = QRect(in.x(), in.y() + context_r.top(), inner_w, context_r.height());
	if (!text_r.isNull())
		l.text = QRect(in.x(), in.y() + text_r.top(), inner_w, text_r.height());
	if (!earlier_r.isNull())
		l.earlier = QRect(in.x(), in.y() + earlier_r.top(), inner_w, earlier_r.height());
	if (!foot_r.isNull())
		l.foot = QRect(in.x(), in.y() + foot_r.top(), inner_w, foot_r.height());
	// Reactions: a small pill on the bubble's lower edge, half over it, at
	// the side toward the middle, as the app draws them.
	const QString reactions = index.data(reactions_role).toString();
	int below = 0;
	if (!reactions.isEmpty()) {
		const QFont small_font = smaller(font);
		const int pw = emoji_text_width(reactions, small_font, 1 << 16) + 2 * k_pad,
		          ph = qMax(sm.lineSpacing(), emoji_text(nullptr, {}, reactions, small_font, 1 << 16)) + 4;
		const int px = own ? l.bubble.left() + k_pad / 2 : l.bubble.right() - pw - k_pad / 2;
		l.reactions = QRect(qMax(rect.left(), px), y + bh - ph / 2, pw, ph);
		below = ph / 2 + 2;
	}
	y += bh + below + (index.data(run_end_role).toBool() ? k_run_gap / 2 : k_gap / 2);
	l.height = y - rect.top();
	return l;
}

// **The width a line is laid out at: the view's, less a scrollbar whether one
// shows or not.** Measured 2026-12-12: the view's own width moves by the
// scrollbar's while it lays a long conversation out -- shown, hidden, shown
// -- and a height kept for one width was measured again at the other, every
// row, for each new line (6657 of 6667 rows in test_messenger_view).
static int line_width(const QStyleOptionViewItem &option) {
	int width = option.rect.width();
	if (const auto *view = qobject_cast<const QAbstractItemView *>(option.widget)) {
		width = view->maximumViewportSize().width();
		if (view->verticalScrollBarPolicy() != Qt::ScrollBarAlwaysOff)
			width -= view->style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, view);
	}
	return width > 0 ? width : 600;
}

QSize line_delegate::sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const {
	const int width = line_width(option);
	// **Measured once per width** (#messenger-history): a long conversation
	// is laid out whole by the view, and measuring wrapped text is most of
	// what that costs.
	const auto *lines = qobject_cast<const messenger_lines *>(index.model());
	if (lines) {
		const int known = lines->cached_height(index.row(), width);
		if (known >= 0)
			return QSize(width, known);
	}
	const int height = lay_out(QRect(0, 0, width, 0), option.font, index).height;
	if (lines)
		lines->cache_height(index.row(), width, height);
	return QSize(width, height);
}

void line_delegate::paint(QPainter *p, const QStyleOptionViewItem &option,
                          const QModelIndex &index) const {
	p->save();
	p->setRenderHint(QPainter::Antialiasing);
	const QPalette &pal = option.palette;
	const QFont small = smaller(option.font);
	const QColor soft = pal.color(QPalette::PlaceholderText);
	if (index.data(day_role).toBool()) {
		// A day: a small label in the middle, as the site's own breaks are.
		const QString day = index.data(Qt::DisplayRole).toString();
		const QFontMetrics sm(small);
		const QStringList rows = day.split(QLatin1Char('\n'));
		int widest = 0;
		for (const QString &r : rows)
			widest = qMax(widest, sm.horizontalAdvance(r));
		const int w = qMin(widest + 3 * k_pad, option.rect.width() - 2 * k_pad);
		const QRect pill(option.rect.center().x() - w / 2, option.rect.top() + k_run_gap / 2 + k_pad / 2,
		                 w, int(rows.size()) * sm.lineSpacing() + k_pad);
		QPainterPath path;
		path.addRoundedRect(pill, pill.height() / 2.0, pill.height() / 2.0);
		p->fillPath(path, their_bubble(pal));
		p->setFont(small);
		p->setPen(soft);
		p->drawText(pill, Qt::AlignCenter | Qt::TextWordWrap, day);
		p->restore();
		return;
	}
	// Laid out at the width it was measured at (line_width), from the left.
	const QRect at(option.rect.topLeft(), QSize(line_width(option), option.rect.height()));
	const layout l = lay_out(at, option.font, index);
	const bool own = index.data(outgoing_role).toBool();
	if (!l.name.isEmpty()) {
		const QString sender = index.data(sender_role).toString();
		QFont name = small;
		name.setBold(true);
		p->setFont(name);
		// The name in its badge's hue, lifted on a dark desktop to read.
		QColor c = badge_colour(sender);
		if (dark(pal))
			c = c.lighter(180);
		p->setPen(c);
		p->drawText(l.name, Qt::AlignLeft | Qt::AlignVCenter,
		            QFontMetrics(name).elidedText(sender, Qt::ElideRight, l.name.width()));
	}
	if (!own && index.data(run_end_role).toBool()) {
		const QRect face(option.rect.left() + k_pad, l.bubble.bottom() - k_face + 1, k_face, k_face);
		draw_avatar(p, face, index.data(sender_role).toString(), index.data(avatar_role).value<QImage>(),
		            false, pal);
	}
	QPainterPath bubble;
	bubble.addRoundedRect(l.bubble, k_radius, k_radius);
	// A sticker alone stands on the page, as the app draws it.
	if (!index.data(bare_role).toBool() && !index.data(big_role).toBool())
		p->fillPath(bubble, own ? own_bubble(pal) : their_bubble(pal));
	if (index.data(failed_role).toBool()) {
		p->setPen(QPen(alarm(pal), 1.5));
		p->drawPath(bubble);
	}
	if (!l.photos.isEmpty())
		p->drawPixmap(l.photos, index.data(photos_role).value<QPixmap>());
	if (!l.art.isEmpty()) {
		const QVariantList sizes = index.data(art_sizes_role).toList();
		const QVariantList images = index.data(art_role).toList();
		int natural = 0;
		for (const QVariant &v : sizes)
			natural += v.toSize().width();
		const double k = natural > 0 ? qMin(1.0, double(l.art.width() - k_gap * (sizes.size() - 1)) / natural) : 1.0;
		int x = l.art.left();
		for (int i = 0; i < sizes.size(); ++i) {
			const QSize z = sizes[i].toSize() * k;
			const QRect slot(x, l.art.top(), z.width(), z.height());
			const QImage img = images.value(i).value<QImage>();
			if (img.isNull()) {
				// Not come yet: a faint place for it.
				QPainterPath ph;
				ph.addRoundedRect(slot, 8, 8);
				p->fillPath(ph, their_bubble(pal));
			} else {
				p->setRenderHint(QPainter::SmoothPixmapTransform);
				const QSize fit = img.size().scaled(slot.size(), Qt::KeepAspectRatio);
				p->drawImage(QRect(slot.left() + (slot.width() - fit.width()) / 2,
				                   slot.top() + (slot.height() - fit.height()) / 2, fit.width(), fit.height()),
				             img);
			}
			x += z.width() + k_gap;
		}
	}
	const QColor ink = pal.color(QPalette::Text);
	p->setPen(ink);
	p->setFont(option.font);
	if (!l.context.isEmpty()) {
		p->setPen(QPen(soft, 2));
		p->drawLine(l.context.topLeft() + QPoint(0, 1), l.context.bottomLeft() - QPoint(0, 1));
		QFont quoted = small;
		quoted.setItalic(true);
		emoji_text(p, l.context.topLeft() + QPoint(6, 0), index.data(context_role).toString(), quoted,
		           l.context.width() - 6, soft);
		p->setFont(option.font);
		p->setPen(ink);
	}
	if (!l.text.isEmpty() && index.data(call_role).toBool()) {
		const call_reading c = call_of(index.data(text_role).toString());
		const QRect icon(l.text.left(), l.text.center().y() - k_call_icon / 2, k_call_icon, k_call_icon);
		p->setPen(Qt::NoPen);
		p->setBrush(c.missed ? alarm(pal) : pal.color(QPalette::Highlight));
		p->drawEllipse(icon);
		draw_call_glyph(p, icon.adjusted(8, 8, -8, -8), c.video, Qt::white);
		QFont bold = option.font;
		bold.setBold(true);
		const QFontMetrics fm(option.font);
		const int x = icon.right() + k_pad;
		const int top = l.text.center().y() - (fm.lineSpacing() + QFontMetrics(small).lineSpacing()) / 2;
		const QRect what(x, top, l.text.right() - x, fm.lineSpacing());
		p->setFont(bold);
		p->setPen(c.missed ? alarm(pal) : ink);
		p->drawText(what, Qt::AlignLeft | Qt::AlignVCenter,
		            QFontMetrics(bold).elidedText(c.what, Qt::ElideRight, what.width()));
		p->setFont(small);
		p->setPen(soft);
		p->drawText(QRect(x, what.bottom() + 1, what.width(), QFontMetrics(small).lineSpacing()),
		            Qt::AlignLeft | Qt::AlignVCenter, c.detail);
		p->setFont(option.font);
		p->setPen(ink);
	} else if (!l.text.isEmpty()) {
		emoji_text(p, l.text.topLeft(), index.data(text_role).toString(),
		           index.data(big_role).toBool() ? big_font(option.font) : option.font, l.text.width(), ink);
	}
	if (!l.earlier.isEmpty()) {
		QFont was = small;
		was.setItalic(true);
		p->setFont(was);
		p->setPen(soft);
		p->drawText(l.earlier, Qt::TextWordWrap | Qt::AlignLeft, index.data(earlier_role).toString());
	}
	if (!l.reactions.isEmpty()) {
		QPainterPath pill;
		pill.addRoundedRect(l.reactions, l.reactions.height() / 2.0, l.reactions.height() / 2.0);
		p->fillPath(pill, pal.color(QPalette::Base));
		p->setPen(QPen(their_bubble(pal).darker(dark(pal) ? 70 : 115), 1));
		p->drawPath(pill);
		p->setFont(small);
		p->setPen(pal.color(QPalette::Text));
		const QString said = index.data(reactions_role).toString();
		const int tw = emoji_text_width(said, small, 1 << 16);
		const int th = emoji_text(nullptr, {}, said, small, 1 << 16);
		emoji_text(p, QPoint(l.reactions.center().x() - tw / 2, l.reactions.center().y() - th / 2), said, small,
		           1 << 16, pal.color(QPalette::Text));
		p->setFont(option.font);
	}
	if (!l.foot.isEmpty()) {
		p->setFont(small);
		const bool failed = index.data(failed_role).toBool();
		p->setPen(failed ? alarm(pal) : soft);
		QString foot = index.data(time_role).toString();
		if (failed)
			foot = foot.isEmpty() ? QStringLiteral("Not sent") : QStringLiteral("Not sent · ") + foot;
		p->drawText(l.foot, Qt::AlignRight | Qt::AlignVCenter, foot);
	}
	p->restore();
}

}  // namespace messenger_cards
