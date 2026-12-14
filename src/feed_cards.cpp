#include "feed_cards.h"

#include "remote_images.h"

#include <QRegularExpression>
#include <QApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLocale>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QVBoxLayout>

namespace feed_cards {

namespace {

const int k_pad = 10;
const int k_gap = 6;
const int k_link_image = 72;
const int k_picture_h = 180;
const int k_single_h_max = 360;
const int k_video_h = 220;

// **A link card only for a link somewhere** (2026-12-14): stories kept before
// the reader learned better carry their own photo's page on Facebook as a
// link with no title or picture, and drew an empty box over the photo.
bool shown_link(const QJsonObject &link) {
	if (link.isEmpty())
		return false;
	if (!link.value(QLatin1String("title")).toString().isEmpty() ||
	    !link.value(QLatin1String("image")).toString().isEmpty())
		return true;
	const QUrl url(link.value(QLatin1String("url")).toString());
	const QString host = url.host().toLower();
	const bool facebook = host == QLatin1String("facebook.com") || host.endsWith(QLatin1String(".facebook.com"));
	static const QRegularExpression own(QStringLiteral("^/(photo(\\.php)?|photos|videos|watch|reel)\\b"));
	return !(facebook && own.match(url.path()).hasMatch());
}

QString count_text(const QJsonObject &x) {
	QStringList parts;
	const QLocale here;
	auto add = [&](const char *key, const char *one, const char *many) {
		const int n = x.value(QLatin1String(key)).toInt(-1);
		if (n > 0)
			parts << (n == 1 ? QString::fromLatin1(one)
			                 : QString::fromLatin1(many).arg(here.toString(n)));
	};
	add("reactions", "1 reaction", "%1 reactions");
	add("comments", "1 comment", "%1 comments");
	add("shares", "1 share", "%1 shares");
	return parts.join(QStringLiteral(" · "));
}

QString head_text(const QModelIndex &index) {
	const QJsonObject x = index.data(extra_role).toJsonObject();
	QString author = index.data(author_role).toString();
	if (author.isEmpty())
		author = QStringLiteral("Someone");
	QString out = (index.data(star_role).toBool() ? QStringLiteral("★ ") : QString()) + author;
	const QString to = x.value(QLatin1String("to")).toString();
	if (!to.isEmpty())
		out += QStringLiteral(" ▸ ") + to;
	const QString kind = x.value(QLatin1String("kind")).toString();
	if (kind == QLatin1String("reel"))
		out += QStringLiteral(" · reel");
	else if (kind == QLatin1String("event"))
		out += QStringLiteral(" · event");
	return out + QStringLiteral(" · ") + index.data(when_role).toString();
}

int text_height(const QFont &font, int width, const QString &text, int lines_max) {
	if (text.isEmpty() || width <= 0)
		return 0;
	const QFontMetrics fm(font);
	const int h = fm.boundingRect(QRect(0, 0, width, 1 << 20), Qt::TextWordWrap, text).height();
	return qMin(h, fm.lineSpacing() * lines_max);
}

}  // namespace

delegate::delegate(remote_images *images, QObject *parent)
  : QStyledItemDelegate(parent), m_images(images) {}

layout delegate::lay_out(const QRect &rect, const QFont &font, const QModelIndex &index) const {
	layout l;
	const QJsonObject x = index.data(extra_role).toJsonObject();
	const int w = rect.width() - 2 * k_pad;
	int y = rect.top() + k_pad;
	const int left = rect.left() + k_pad;
	QFont bold = font;
	bold.setBold(true);
	const QFontMetrics bm(bold);
	l.head = QRect(left, y, w, bm.lineSpacing());
	y += l.head.height() + k_gap;

	const int body = text_height(font, w, index.data(text_role).toString(), k_text_lines_max);
	if (body) {
		l.body = QRect(left, y, w, body);
		y += body + k_gap;
	}
	const QJsonObject link = x.value(QLatin1String("link")).toObject();
	if (shown_link(link)) {
		const bool pic = !link.value(QLatin1String("image")).toString().isEmpty();
		const QFontMetrics fm(font);
		const int h = qMax(pic ? k_link_image : 0, fm.lineSpacing() * 3 + 2 * k_gap);
		l.link = QRect(left, y, w, h);
		if (pic)
			l.link_image = QRect(left, y, k_link_image, k_link_image);
		y += h + k_gap;
	}
	const QJsonArray pics = x.value(QLatin1String("pics")).toArray();
	const QJsonObject video = x.value(QLatin1String("video")).toObject();
	if (!pics.isEmpty()) {
		const int shown = qMin(int(pics.size()), k_pictures_shown);
		l.more = int(pics.size()) - shown;
		if (shown == 1) {
			// One picture at its own shape, as wide as the card allows.
			const QJsonObject p = pics.at(0).toObject();
			const int pw = p.value(QLatin1String("w")).toInt(), ph = p.value(QLatin1String("h")).toInt();
			int h = k_picture_h * 3 / 2;
			if (pw > 0 && ph > 0)
				h = qBound(80, w * ph / pw, k_single_h_max);
			const int width = pw > 0 && ph > 0 ? qMin(w, h * pw / ph) : w;
			l.pictures << QRect(left, y, width, h);
			y += h + k_gap;
		} else {
			const int each = (w - (shown - 1) * k_gap) / shown;
			for (int i = 0; i < shown; ++i)
				l.pictures << QRect(left + i * (each + k_gap), y, each, k_picture_h);
			y += k_picture_h + k_gap;
		}
	} else if (!video.isEmpty()) {
		l.video = QRect(left, y, qMin(w, k_video_h * 16 / 9), k_video_h);
		y += k_video_h + k_gap;
	}
	const QString top = x.value(QLatin1String("top")).toString();
	if (!top.isEmpty()) {
		QFont italic = font;
		italic.setItalic(true);
		const int h = text_height(italic, w, top, 3);
		l.comment = QRect(left, y, w, h);
		y += h + k_gap;
	}
	const QString counts = count_text(x);
	if (!counts.isEmpty()) {
		l.footer = QRect(left, y, w, QFontMetrics(font).lineSpacing());
		y += l.footer.height() + k_gap;
	}
	const QString why = index.data(why_role).toString();
	if (!why.isEmpty()) {
		const int h = text_height(font, w, why, 3);
		l.why = QRect(left, y, w, h);
		y += h + k_gap;
	}
	l.height = y - rect.top() + k_pad - k_gap;
	return l;
}

QSize delegate::sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const {
	int width = option.rect.width();
	if (const auto *view = qobject_cast<const QWidget *>(option.widget))
		width = qMax(width, view->width() - 32);
	if (width <= 0)
		width = 600;
	return QSize(width, lay_out(QRect(0, 0, width, 0), option.font, index).height);
}

void delegate::paint(QPainter *p, const QStyleOptionViewItem &option,
                     const QModelIndex &index) const {
	p->save();
	const QPalette &pal = option.palette;
	const bool selected = option.state & QStyle::State_Selected;
	const QRect card = option.rect.adjusted(2, 2, -2, -2);
	QPainterPath frame;
	frame.addRoundedRect(card, 6, 6);
	p->setRenderHint(QPainter::Antialiasing);
	// **Selected: a quarter of the highlight over the base**, the text in
	// its own colour. It was the highlight made lighter, which on a dark
	// desktop put the light text on a light blue (2026-12-11, the same
	// fault the holder could not read in Messenger's own lines).
	const QColor base = pal.color(QPalette::Base), accent = pal.color(QPalette::Highlight);
	const QColor chosen = QColor::fromRgbF(base.redF() * 0.75f + accent.redF() * 0.25f,
	                                       base.greenF() * 0.75f + accent.greenF() * 0.25f,
	                                       base.blueF() * 0.75f + accent.blueF() * 0.25f);
	p->fillPath(frame, selected ? chosen : base);
	p->setPen(pal.color(QPalette::Mid));
	p->drawPath(frame);

	const layout l = lay_out(option.rect, option.font, index);
	const QJsonObject x = index.data(extra_role).toJsonObject();
	QFont bold = option.font;
	bold.setBold(true);
	p->setPen(pal.color(QPalette::Text));
	p->setFont(index.data(fresh_role).toBool() ? bold : option.font);
	if (!index.data(fresh_role).toBool()) {
		QFont semi = option.font;
		semi.setWeight(QFont::DemiBold);
		p->setFont(semi);
	}
	p->drawText(l.head, Qt::AlignLeft | Qt::AlignVCenter,
	            QFontMetrics(p->font()).elidedText(head_text(index), Qt::ElideRight, l.head.width()));
	p->setFont(option.font);
	if (!l.body.isEmpty())
		p->drawText(l.body, Qt::TextWordWrap, index.data(text_role).toString());

	auto picture = [&](const QRect &r, const QString &url) {
		const QPixmap pix = m_images ? m_images->get(QUrl(url)) : QPixmap();
		p->fillRect(r, pal.color(QPalette::AlternateBase));
		if (pix.isNull()) {
			p->setPen(pal.color(QPalette::PlaceholderText));
			const bool gone = m_images && m_images->failed(QUrl(url));
			p->drawText(r, Qt::AlignCenter, gone ? QStringLiteral("no picture") : QStringLiteral("…"));
			p->setPen(pal.color(QPalette::Text));
			return;
		}
		// Cropped to fill, as a feed does, centred.
		const QPixmap scaled = pix.scaled(r.size(), Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
		const QRect src((scaled.width() - r.width()) / 2, (scaled.height() - r.height()) / 2,
		                r.width(), r.height());
		p->drawPixmap(r, scaled, src);
	};

	const QJsonObject link = x.value(QLatin1String("link")).toObject();
	if (!l.link.isEmpty()) {
		p->setPen(pal.color(QPalette::Mid));
		p->drawRect(l.link.adjusted(0, 0, -1, -1));
		QRect text = l.link.adjusted(k_gap, k_gap, -k_gap, -k_gap);
		if (!l.link_image.isEmpty()) {
			picture(l.link_image, link.value(QLatin1String("image")).toString());
			text.setLeft(l.link_image.right() + k_gap);
		}
		const QString title = link.value(QLatin1String("title")).toString();
		QString domain = link.value(QLatin1String("domain")).toString();
		if (domain.isEmpty())
			domain = QUrl(link.value(QLatin1String("url")).toString()).host();
		p->setPen(pal.color(QPalette::Link));
		p->setFont(bold);
		const QFontMetrics bm(bold);
		p->drawText(QRect(text.left(), text.top(), text.width(), bm.lineSpacing() * 2),
		            Qt::TextWordWrap, title.isEmpty() ? link.value(QLatin1String("url")).toString() : title);
		p->setFont(option.font);
		p->setPen(pal.color(QPalette::PlaceholderText));
		p->drawText(QRect(text.left(), text.bottom() - QFontMetrics(option.font).lineSpacing(),
		                  text.width(), QFontMetrics(option.font).lineSpacing()),
		            Qt::AlignLeft, domain);
		p->setPen(pal.color(QPalette::Text));
	}
	const QJsonArray pics = x.value(QLatin1String("pics")).toArray();
	for (int i = 0; i < l.pictures.size(); ++i) {
		picture(l.pictures.at(i), pics.at(i).toObject().value(QLatin1String("t")).toString());
		if (i == l.pictures.size() - 1 && l.more > 0) {
			p->fillRect(l.pictures.at(i), QColor(0, 0, 0, 110));
			p->setPen(Qt::white);
			p->setFont(bold);
			p->drawText(l.pictures.at(i), Qt::AlignCenter, QStringLiteral("+%1").arg(l.more));
			p->setFont(option.font);
			p->setPen(pal.color(QPalette::Text));
		}
	}
	if (!l.video.isEmpty()) {
		const QJsonObject video = x.value(QLatin1String("video")).toObject();
		picture(l.video, video.value(QLatin1String("thumb")).toString());
		// A play mark: what clicking does.
		const int d = 56;
		const QRect c(l.video.center().x() - d / 2, l.video.center().y() - d / 2, d, d);
		p->setBrush(QColor(0, 0, 0, 140));
		p->setPen(Qt::NoPen);
		p->drawEllipse(c);
		QPolygon tri;
		tri << QPoint(c.left() + 21, c.top() + 16) << QPoint(c.left() + 21, c.bottom() - 16)
		    << QPoint(c.right() - 15, c.center().y());
		p->setBrush(Qt::white);
		p->drawPolygon(tri);
		p->setBrush(Qt::NoBrush);
		p->setPen(pal.color(QPalette::Text));
	}
	if (!l.comment.isEmpty()) {
		QFont italic = option.font;
		italic.setItalic(true);
		p->setFont(italic);
		p->setPen(pal.color(QPalette::PlaceholderText));
		p->drawText(l.comment, Qt::TextWordWrap, x.value(QLatin1String("top")).toString());
		p->setFont(option.font);
		p->setPen(pal.color(QPalette::Text));
	}
	if (!l.footer.isEmpty()) {
		p->setPen(pal.color(QPalette::PlaceholderText));
		p->drawText(l.footer, Qt::AlignLeft | Qt::AlignVCenter, count_text(x));
		p->setPen(pal.color(QPalette::Text));
	}
	if (!l.why.isEmpty()) {
		p->setPen(pal.color(QPalette::PlaceholderText));
		p->drawText(l.why, Qt::TextWordWrap, index.data(why_role).toString());
	}
	p->restore();
}

hit hit_test(const layout &l, const QPoint &pos) {
	hit h;
	for (int i = 0; i < l.pictures.size(); ++i)
		if (l.pictures.at(i).contains(pos)) {
			h.what = hit::picture;
			h.index = i;
			return h;
		}
	if (l.video.contains(pos))
		h.what = hit::video;
	else if (l.link.contains(pos))
		h.what = hit::link;
	else if (l.footer.contains(pos))
		h.what = hit::comments;
	return h;
}

picture_viewer::picture_viewer(remote_images *images, const QJsonArray &pictures, int first,
                               QWidget *parent)
  : QDialog(parent), m_images(images), m_pictures(pictures) {
	setWindowTitle(QStringLiteral("Photos"));
	resize(1000, 760);
	auto *v = new QVBoxLayout(this);
	m_picture = new QLabel(this);
	m_picture->setAlignment(Qt::AlignCenter);
	m_picture->setMinimumSize(200, 150);
	m_picture->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
	v->addWidget(m_picture, 1);
	auto *row = new QHBoxLayout;
	auto *prev = new QPushButton(QStringLiteral("◀ &Previous"), this);
	auto *next = new QPushButton(QStringLiteral("&Next ▶"), this);
	m_count = new QLabel(this);
	m_count->setAlignment(Qt::AlignCenter);
	row->addWidget(prev);
	row->addWidget(m_count, 1);
	row->addWidget(next);
	v->addLayout(row);
	connect(prev, &QPushButton::clicked, this, [this] { show_at(m_at - 1); });
	connect(next, &QPushButton::clicked, this, [this] { show_at(m_at + 1); });
	connect(m_images, &remote_images::ready, this, [this](const QUrl &) { show_at(m_at); });
	prev->setVisible(m_pictures.size() > 1);
	next->setVisible(m_pictures.size() > 1);
	show_at(first);
}

void picture_viewer::show_at(int i) {
	if (m_pictures.isEmpty())
		return;
	m_at = (i + int(m_pictures.size())) % int(m_pictures.size());
	const QJsonObject p = m_pictures.at(m_at).toObject();
	QPixmap pix = m_images->get(QUrl(p.value(QLatin1String("b")).toString()));
	// The larger one may still be on its way; the feed's size meanwhile.
	if (pix.isNull())
		pix = m_images->get(QUrl(p.value(QLatin1String("t")).toString()));
	if (pix.isNull())
		m_picture->setText(QStringLiteral("…"));
	else
		m_picture->setPixmap(pix.scaled(m_picture->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
	m_count->setText(QStringLiteral("%1 of %2").arg(m_at + 1).arg(m_pictures.size()));
}

void picture_viewer::keyPressEvent(QKeyEvent *e) {
	if (e->key() == Qt::Key_Left) {
		show_at(m_at - 1);
		return;
	}
	if (e->key() == Qt::Key_Right) {
		show_at(m_at + 1);
		return;
	}
	QDialog::keyPressEvent(e);
}

void picture_viewer::resizeEvent(QResizeEvent *e) {
	QDialog::resizeEvent(e);
	show_at(m_at);
}

}  // namespace feed_cards
