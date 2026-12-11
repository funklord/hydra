#include "messenger_cards.h"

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

}  // namespace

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
	p->setPen(Qt::NoPen);
	p->setBrush(badge_colour(title));
	p->drawEllipse(badge);
	QFont letters = option.font;
	letters.setBold(true);
	p->setFont(letters);
	p->setPen(Qt::white);
	p->drawText(badge, Qt::AlignCenter, initials(title));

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
	if (start && !own && !sender.isEmpty()) {
		l.name = QRect(rect.left() + k_pad + k_radius / 2, y, max, sm.lineSpacing());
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
	const QString text = index.data(text_role).toString();
	QRect text_r;
	if (!text.isEmpty()) {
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
	const int bx = own ? rect.right() - k_pad - bw : rect.left() + k_pad;
	l.bubble = QRect(bx, y, bw, bh);
	const QPoint in(bx + k_pad, y + k_pad / 2 + 2);
	if (!photos.isNull())
		l.photos = QRect(in, photo_size);
	if (!text_r.isNull())
		l.text = QRect(in.x(), in.y() + text_r.top(), inner_w, text_r.height());
	if (!earlier_r.isNull())
		l.earlier = QRect(in.x(), in.y() + earlier_r.top(), inner_w, earlier_r.height());
	if (!foot_r.isNull())
		l.foot = QRect(in.x(), in.y() + foot_r.top(), inner_w, foot_r.height());
	y += bh + (index.data(run_end_role).toBool() ? k_run_gap / 2 : k_gap / 2);
	l.height = y - rect.top();
	return l;
}

QSize line_delegate::sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const {
	int width = option.rect.width();
	if (const auto *view = qobject_cast<const QAbstractItemView *>(option.widget))
		width = view->viewport()->width();
	if (width <= 0)
		width = 600;
	return QSize(width, lay_out(QRect(0, 0, width, 0), option.font, index).height);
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
	const layout l = lay_out(option.rect, option.font, index);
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
	QPainterPath bubble;
	bubble.addRoundedRect(l.bubble, k_radius, k_radius);
	p->fillPath(bubble, own ? own_bubble(pal) : their_bubble(pal));
	if (index.data(failed_role).toBool()) {
		p->setPen(QPen(alarm(pal), 1.5));
		p->drawPath(bubble);
	}
	if (!l.photos.isEmpty())
		p->drawPixmap(l.photos, index.data(photos_role).value<QPixmap>());
	const QColor ink = pal.color(QPalette::Text);
	p->setPen(ink);
	p->setFont(option.font);
	if (!l.text.isEmpty())
		p->drawText(l.text, Qt::TextWordWrap | Qt::AlignLeft, index.data(text_role).toString());
	if (!l.earlier.isEmpty()) {
		QFont was = small;
		was.setItalic(true);
		p->setFont(was);
		p->setPen(soft);
		p->drawText(l.earlier, Qt::TextWordWrap | Qt::AlignLeft, index.data(earlier_role).toString());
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
