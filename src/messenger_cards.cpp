#include "messenger_cards.h"

#include "messenger_lines.h"

#include <QAbstractItemView>
#include <QFontMetrics>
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

call_reading call_of(const QString &text) {
	call_reading c;
	const QString t = text.simplified();
	if (t.isEmpty() || t.size() > 90)
		return c;
	// What it says, then a clock or a length glued on: the page's own parts.
	static const QRegularExpression glued(
	  QStringLiteral("^(.{0,60}?\\b(?:call|called|calling))"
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
	p->drawText(line, Qt::AlignLeft | Qt::AlignVCenter,
	            QFontMetrics(said).elidedText(index.data(snippet_role).toString().simplified(),
	                                          Qt::ElideRight, line.width()));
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
		l.height = sm.lineSpacing() + 2 * k_pad + k_run_gap;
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
	const bool is_call = index.data(call_role).toBool();
	const QString text = index.data(text_role).toString();
	QRect text_r;
	if (is_call) {
		// A call: its icon in a circle, what it was beside it in bold, and
		// its clock or length under that (#messenger-calls).
		const call_reading c = call_of(text);
		QFont bold = font;
		bold.setBold(true);
		const int w = k_call_icon + k_pad +
		              qMax(QFontMetrics(bold).horizontalAdvance(c.what), sm.horizontalAdvance(c.detail));
		text_r = QRect(0, 0, qMin(w, inner_max), qMax(k_call_icon, fm.lineSpacing() + sm.lineSpacing()));
		inner_w = qMax(inner_w, text_r.width());
		inner_h += text_r.height();
	} else if (!text.isEmpty()) {
		text_r = fm.boundingRect(QRect(0, 0, inner_max, 1 << 20), Qt::TextWordWrap, text);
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
		const int pw = sm.horizontalAdvance(reactions) + 2 * k_pad, ph = sm.lineSpacing() + 4;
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
		const int w = sm.horizontalAdvance(day) + 3 * k_pad;
		const QRect pill(option.rect.center().x() - w / 2, option.rect.top() + k_run_gap / 2 + k_pad / 2,
		                 w, sm.lineSpacing() + k_pad);
		QPainterPath path;
		path.addRoundedRect(pill, pill.height() / 2.0, pill.height() / 2.0);
		p->fillPath(path, their_bubble(pal));
		p->setFont(small);
		p->setPen(soft);
		p->drawText(pill, Qt::AlignCenter, day);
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
	if (!index.data(bare_role).toBool())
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
		p->drawText(l.text, Qt::TextWordWrap | Qt::AlignLeft, index.data(text_role).toString());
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
		p->drawText(l.reactions, Qt::AlignCenter, index.data(reactions_role).toString());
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
