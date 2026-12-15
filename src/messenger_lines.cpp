#include "messenger_lines.h"

#include "messenger_cards.h"

#include <QIcon>
#include <QJsonArray>
#include <QJsonObject>
#include <QLocale>
#include <QPainter>
#include <QStringMatcher>

messenger_lines::messenger_lines(QObject *parent) : QAbstractListModel(parent) {}

bool messenger_lines::row::same(const row &o) const {
	return key == o.key && display == o.display && sender == o.sender && text == o.text &&
	       time == o.time && earlier == o.earlier && day == o.day &&
	       outgoing == o.outgoing && failed == o.failed && run_start == o.run_start &&
	       run_end == o.run_end && name_shown == o.name_shown && call.is == o.call.is &&
	       photo_keys == o.photo_keys && art == o.art && art_sizes == o.art_sizes &&
	       reactions == o.reactions && face == o.face && context == o.context &&
	       photo_files == o.photo_files && video_files == o.video_files && big == o.big &&
	       links == o.links;
}

QList<messenger_lines::row> messenger_lines::rows_of(const QList<site_line> &lines,
                                                     const photo_lookup &photos,
                                                     const QString &title) {
	QList<row> out;
	// **One name per person, and names only where there is more than one
	// other person** (holder, 2026-12-12: "the names are weird"): the page
	// says "Ana" on some lines and "Ana Lind" on others, and a one-to-one
	// conversation in the app names nobody over the bubbles.
	QStringList others;
	for (const site_line &l : lines)
		if (!l.outgoing && !l.sender.isEmpty() && !others.contains(l.sender))
			others << l.sender;
	QHash<QString, QString> name;
	QStringList people;
	for (const QString &o : others) {
		const QString full = messenger_cards::full_name(o, others, title);
		name.insert(o, full);
		if (!people.contains(full))
			people << full;
	}
	const bool group = people.size() > 1;
	// Each person's picture as their own lines carry it, the newest kept.
	QHash<QString, QUrl> faces;
	for (const site_line &l : lines) {
		const QString at = l.extra.value(QLatin1String("face")).toString();
		if (!at.isEmpty() && !l.outgoing)
			faces.insert(name.value(l.sender, l.sender), QUrl(at));
	}
	out.reserve(lines.size() + lines.size() / 8 + 1);
	const QLocale here;
	QHash<qint64, QString> clocks;
	QDate day;
	// The last message, so a run of one sender's lines shows the name once
	// and closes with a wider gap (#messenger-design).
	int last = -1;
	QString last_who;
	bool last_own = false;
	const auto close_run = [&] {
		if (last >= 0)
			out[last].run_end = true;
		last = -1;
	};
	for (const site_line &l : lines) {
		// Its date and clock, each converted from the time zone once: that
		// conversion, repeated, was most of a long conversation's cost.
		const bool dated = l.when.valid();
		const QDateTime local = dated ? l.when.when.toLocalTime() : QDateTime();
		const QDate on = dated ? local.date() : QDate();
		const QTime clock = dated ? local.time() : QTime();
		// A day label where the day changes, as the site's own breaks are.
		if (dated && l.when.how != site_time::precision::rough && on != day) {
			day = on;
			close_run();
			row d;
			d.day = true;
			d.key = QStringLiteral("day:") + QString::number(day.toJulianDay());
			d.display = here.toString(day, QLocale::LongFormat);
			out << d;
		}
		row r;
		r.key = l.id;
		// A rough time is a line whose day break never shared a screenful
		// with it: its clock, from its own label, is right, and only its day
		// is unsure -- so the clock is shown and the line gets no heading.
		if (l.when.how == site_time::precision::minute || l.when.how == site_time::precision::rough) {
			// **Formatted once per minute of the day**: a locale's clock is
			// most of what making thousands of rows cost (measured
			// 2026-12-12, test_messenger_view).
			// The full date before the clock (holder, 2026-12-14), so the
			// key is the day's minute, and whether the day is sure.
			const qint64 minute = (on.toJulianDay() * 1440 + clock.hour() * 60 + clock.minute()) * 2 +
			                      (l.when.how == site_time::precision::rough ? 1 : 0);
			auto it = clocks.constFind(minute);
			if (it == clocks.constEnd()) {
				const QString clock_text = here.toString(QTime(clock.hour(), clock.minute()), QLocale::ShortFormat);
				it = clocks.insert(minute, (l.when.how == site_time::precision::rough ? QStringLiteral("~") : QString()) +
				                             on.toString(Qt::ISODate) + QLatin1Char(' ') + clock_text);
			}
			r.time = it.value();
		}
		const QString shown_name = l.outgoing ? QString() : name.value(l.sender, l.sender);
		const QString who = shown_name.isEmpty() ? QString() : shown_name + QLatin1Char('\n');
		r.failed = l.extra.value(QLatin1String("failed")).toBool();
		// Earlier wording kept when the message was unsent or edited
		// (#site-app-unsent): shown under it, oldest first.
		QString earlier;
		QStringList earlier_lines;
		for (const QJsonValue &pv : l.extra.value(QLatin1String("prior")).toArray()) {
			const QString was = pv.toObject().value(QLatin1String("text")).toString();
			if (!was.isEmpty()) {
				earlier += QStringLiteral("\n— earlier: ") + was;
				earlier_lines << QStringLiteral("earlier: ") + was;
			}
		}
		r.earlier = earlier_lines.join(QLatin1Char('\n'));
		// Its art (#messenger-art), at the size the page drew it, no taller
		// than k_art_h. A line whose words are only the art's own alt texts
		// -- the capture keeps them as text -- is the art alone.
		QString rest = l.text;
		for (const QJsonValue &av : l.extra.value(QLatin1String("art")).toArray()) {
			const QJsonObject a = av.toObject();
			const QUrl at(a.value(QLatin1String("src")).toString());
			QSize size(a.value(QLatin1String("w")).toInt(), a.value(QLatin1String("h")).toInt());
			if (!at.isValid() || size.isEmpty())
				continue;
			if (size.height() > k_art_h)
				size = size.scaled(QSize(4 * k_art_h, k_art_h), Qt::KeepAspectRatio);
			r.art << at;
			r.art_sizes << size;
			const QString alt = a.value(QLatin1String("alt")).toString();
			if (!alt.isEmpty())
				rest.remove(alt);
		}
		r.bare = !r.art.isEmpty() && rest.trimmed().isEmpty() && l.extra.value(QLatin1String("prior")).toArray().isEmpty();
		r.sender = l.outgoing ? l.sender : name.value(l.sender, l.sender);
		if (!l.outgoing)
			r.face = faces.value(r.sender);
		{
			QStringList said;
			for (const QJsonValue &rv : l.extra.value(QLatin1String("reactions")).toArray()) {
				const QJsonObject rx = rv.toObject();
				const int n = rx.value(QLatin1String("n")).toInt();
				said << rx.value(QLatin1String("e")).toString() + (n > 1 ? QStringLiteral(" %1").arg(n) : QString());
			}
			r.reactions = said.join(QLatin1Char(' '));
		}
		r.name_shown = group;
		// **The same words the export gives** (holder, 2026-12-14: "weird
		// 'Open photo' rows" -- the window cleaned its text apart from the
		// export, and only the export had learned the photo buttons and the
		// name over a run on a line of its own).
		QString words = messenger_cards::without_buttons(l.text);
		if (!l.outgoing)
			words = messenger_cards::without_heading(words, l.sender, r.sender);
		static const QStringMatcher call_word(QStringLiteral("call"), Qt::CaseInsensitive);
		if (call_word.indexIn(words) >= 0)
			r.call = messenger_cards::call_of(words);
		// Lines read before the name over a group's messages was left out
		// still carry it run into their first word (#messenger-calls).
		r.text = l.outgoing ? messenger_cards::without_receipt(words)
		                    : messenger_cards::without_name(words, l.sender, {}, r.sender);
		// "Edited" as the app shows it, by the time: the capture's mark, or
		// the page's word run into a kept line's heading (finding 7).
		bool edited = l.extra.value(QLatin1String("edited")).toBool();
		if (!l.outgoing) {
			bool was = false;
			r.text = messenger_cards::without_edited(r.text, &was);
			if (was)
				r.text = messenger_cards::without_name(r.text, l.sender, {}, r.sender);
			edited = edited || was;
		}
		if (edited)
			r.time = r.time.isEmpty() ? QStringLiteral("Edited") : r.time + QStringLiteral(" \u00b7 Edited");
		r.context = l.extra.value(QLatin1String("context")).toString();
		// A reply read before the label split it: its heading and quote
		// out of the words, as a new reading keeps them.
		if (r.context.isEmpty() && !l.outgoing)
			r.text = messenger_cards::without_name(messenger_cards::split_reply(r.text, &r.context),
			                                       l.sender, {}, r.sender);
		else if (r.context.isEmpty())
			r.text = messenger_cards::split_reply(r.text, &r.context);
		// **The big like** (holder, 2026-12-15: "it was a special big one"):
		// Messenger's thumbs-up sent on its own is drawn large and with no
		// bubble, not as an emoji in one; the line's words are that alone.
		r.big = r.text.trimmed() == QStringLiteral("\U0001F44D") && r.photos.isEmpty() && r.art.isEmpty();
		r.outgoing = l.outgoing;
		// A call stands on its own, as the app draws it.
		const bool starts = last < 0 || last_own != l.outgoing || last_who != r.sender ||
		                    r.call.is || out[last].call.is;
		if (starts)
			close_run();
		r.run_start = starts;
		if (photos)
			for (const QImage &p : photos(l.id))
				if (!p.isNull()) {
					r.photos << p;
					r.photo_keys << p.cacheKey();
				}
		// What is on disk at full size: photos to look at, videos to play
		// (holder, 2026-12-15: "we can't click on photos to see full size,
		// nor on videos to watch them").
		for (const char *key : { "photos", "videos" })
			for (const QJsonValue &v : l.extra.value(QLatin1String(key)).toArray()) {
				const QString file = v.toObject().value(QLatin1String("file")).toString();
				if (!file.isEmpty())
					(key[0] == 'v' ? r.video_files : r.photo_files) << file;
			}
		for (const QJsonValue &v : l.extra.value(QLatin1String("links")).toArray())
			r.links << v.toString();
		// A shared video's card says what it is: its picture alone looks
		// like a photo (holder: "video links I sent that look like messages").
		for (const QString &u : std::as_const(r.links))
			if (messenger_cards::facebook_video(QUrl(u)) && !r.text.contains(u)) {
				const QString watch = tr("\u25B6 A shared video, click to watch");
				r.text = r.text.trimmed().isEmpty() ? watch : r.text + QLatin1Char('\n') + watch;
				break;
			}
		if (!r.video_files.isEmpty()) {
			const QString play = tr("\u25B6 %n video(s), click to play", nullptr, int(r.video_files.size()));
			r.text = r.text.trimmed().isEmpty() ? play : r.text + QLatin1Char('\n') + play;
			r.bare = false;
		}
		// **More than the page drew**: Messenger shows four tiles of a
		// message's photos and keeps the rest behind its own viewer, which
		// a reading does not open; the count is the page's heading's.
		const int held = l.extra.value(QLatin1String("photo_count")).toInt();
		if (!r.photos.isEmpty() && held > r.photos.size()) {
			const QString more = tr("+%n more only on Messenger's page (Open in a Tab)", nullptr,
			                        held - int(r.photos.size()));
			r.text = r.text.trimmed().isEmpty() ? more : r.text + QLatin1Char('\n') + more;
		}
		// The whole line as text, for a screen reader and the drivers.
		const QString said = r.photos.isEmpty() || !r.text.trimmed().isEmpty()
		                         ? r.text
		                         : QStringLiteral("[photo]");
		r.display = who + (r.context.isEmpty() ? QString() : r.context + QLatin1Char('\n')) + said + (r.failed ? QStringLiteral("\n(Messenger couldn't send this)") : QString()) +
		            (r.reactions.isEmpty() ? QString() : QStringLiteral("\nReactions: ") + r.reactions) +
		            earlier + (r.time.isEmpty() ? QString() : QStringLiteral("\n") + r.time);
		if (l.when.valid())
			r.at = l.when.when;   // said in full when asked (data)
		out << r;
		last = out.size() - 1;
		last_who = r.sender;
		last_own = l.outgoing;
	}
	close_run();
	return out;
}

int messenger_lines::set_lines(const QList<site_line> &lines, const photo_lookup &photos,
                               const QString &title) {
	QList<row> next = rows_of(lines, photos, title);
	if (!m_top.isEmpty() && !lines.isEmpty()) {
		row top;
		top.day = true;
		top.key = QStringLiteral("top");
		top.display = m_top;
		next.prepend(top);
	}
	// **Only what changed.** The common head and tail are kept as they are,
	// with their measured heights; what lies between is replaced. Older lines
	// arriving are an insertion at the top, a new message one at the bottom
	// (the row above it changing too, when it continues that run).
	const int old_n = int(m_rows.size()), new_n = int(next.size());
	int head = 0;
	while (head < old_n && head < new_n && m_rows[head].same(next[head]))
		++head;
	int tail = 0;
	while (tail < old_n - head && tail < new_n - head &&
	       m_rows[old_n - 1 - tail].same(next[new_n - 1 - tail]))
		++tail;
	const int old_mid = old_n - head - tail, new_mid = new_n - head - tail;
	if (old_mid == 0 && new_mid == 0)
		return 0;
	// Keep a changed row's measurement only if its key and content are the
	// same: `same` failed, so they are not; nothing to carry.
	if (old_mid == new_mid) {
		for (int i = 0; i < new_mid; ++i)
			m_rows[head + i] = next[head + i];
		reindex();
		emit dataChanged(index(head), index(head + new_mid - 1));
		return new_mid;
	}
	if (old_mid > 0) {
		beginRemoveRows({}, head, head + old_mid - 1);
		m_rows.remove(head, old_mid);
		reindex();
		endRemoveRows();
	}
	if (new_mid > 0) {
		beginInsertRows({}, head, head + new_mid - 1);
		for (int i = 0; i < new_mid; ++i)
			m_rows.insert(head + i, next[head + i]);
		reindex();
		endInsertRows();
	}
	return old_mid + new_mid;
}

void messenger_lines::clear() {
	if (m_rows.isEmpty())
		return;
	beginResetModel();
	m_rows.clear();
	m_index.clear();
	endResetModel();
}

void messenger_lines::reindex() {
	m_index.clear();
	m_index.reserve(m_rows.size());
	for (int i = 0; i < m_rows.size(); ++i)
		m_index.insert(m_rows[i].key, i);
}

int messenger_lines::rowCount(const QModelIndex &parent) const {
	return parent.isValid() ? 0 : int(m_rows.size());
}

QString messenger_lines::key(int r) const {
	return r >= 0 && r < m_rows.size() ? m_rows[r].key : QString();
}

int messenger_lines::row_of(const QString &k) const {
	return m_index.value(k, -1);
}

int messenger_lines::cached_height(int r, int width) const {
	if (r < 0 || r >= m_rows.size() || m_rows[r].measured_w != width)
		return -1;
	return m_rows[r].measured_h;
}

void messenger_lines::cache_height(int r, int width, int height) const {
	if (r < 0 || r >= m_rows.size())
		return;
	m_rows[r].measured_w = width;
	m_rows[r].measured_h = height;
	++m_measured;
}

// **Three to a row** (holder, 2026-12-14: "Madelene sent 6 photos ... and
// there are only 4 photos?" -- the capture kept four a message, side by
// side): up to twelve now, in rows of three, as the app draws a set.
QPixmap messenger_lines::strip_of(const QList<QImage> &photos) {
	QList<QImage> shown;
	for (const QImage &p : photos)
		shown << p.scaledToHeight(qMin(p.height(), k_photo_h), Qt::SmoothTransformation);
	constexpr int per_row = 3;
	int w = 0;
	for (int i = 0; i < shown.size(); i += per_row) {
		int row = 0;
		for (int j = i; j < qMin(int(shown.size()), i + per_row); ++j)
			row += shown.at(j).width() + 4;
		w = qMax(w, row);
	}
	const int rows = (int(shown.size()) + per_row - 1) / per_row;
	QPixmap strip(qMax(1, w - 4), qMax(1, rows * (k_photo_h + 4) - 4));
	strip.fill(Qt::transparent);
	QPainter paint(&strip);
	for (int i = 0; i < shown.size(); ++i) {
		const int x0 = 0;
		int x = x0;
		for (int j = i - i % per_row; j < i; ++j)
			x += shown.at(j).width() + 4;
		paint.drawImage(x, (i / per_row) * (k_photo_h + 4), shown.at(i));
	}
	return strip;
}

Qt::ItemFlags messenger_lines::flags(const QModelIndex &index) const {
	if (!index.isValid() || m_rows[index.row()].day)
		return Qt::NoItemFlags;
	return Qt::ItemIsEnabled;
}

QVariant messenger_lines::data(const QModelIndex &index, int role) const {
	if (!index.isValid() || index.row() >= m_rows.size())
		return {};
	using namespace messenger_cards;
	const row &r = m_rows[index.row()];
	switch (role) {
	case Qt::DisplayRole:
		return r.display;
	case Qt::ToolTipRole:
		return r.at.isValid() ? QVariant(QLocale().toString(r.at, QLocale::LongFormat)) : QVariant();
	case Qt::TextAlignmentRole:
		return r.day ? QVariant(int(Qt::AlignHCenter)) : QVariant();
	case Qt::DecorationRole:
	case photos_role:
		if (r.photos.isEmpty())
			return {};
		if (r.strip.isNull())
			r.strip = strip_of(r.photos);
		return role == photos_role ? QVariant(r.strip) : QVariant(QIcon(r.strip));
	case day_role:
		return r.day;
	case sender_role:
		return r.sender;
	case text_role:
		return r.bare ? QString() : r.text;
	case time_role:
		return r.time;
	case outgoing_role:
		return r.outgoing;
	case failed_role:
		return r.failed;
	case earlier_role:
		return r.earlier;
	case run_start_role:
		return r.run_start;
	case run_end_role:
		return r.run_end;
	case name_shown_role:
		return r.name_shown;
	case call_role:
		return r.call.is;
	case art_sizes_role: {
		QVariantList out;
		for (const QSize &z : r.art_sizes)
			out << z;
		return out;
	}
	case art_role: {
		QVariantList out;
		for (const QUrl &u : r.art)
			out << (m_art ? m_art(u) : QImage());
		return out;
	}
	case bare_role:
		return r.bare;
	case reactions_role:
		return r.reactions;
	case big_role:
		return r.big;
	case links_role:
		return r.links;
	case line_key_role:
		return r.key;
	case photo_files_role:
		return r.photo_files;
	case video_files_role:
		return r.video_files;
	case context_role:
		return r.context;
	case avatar_role: {
		if (r.outgoing || r.day || !r.run_end)
			return {};
		// The sender's own picture from their lines, else the one their
		// conversation with the reader has.
		if (r.face.isValid() && m_art) {
			const QImage own = m_art(r.face);
			if (!own.isNull())
				return own;
		}
		return m_faces ? QVariant(m_faces(r.sender)) : QVariant();
	}
	}
	return {};
}
