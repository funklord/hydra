#include "message_store.h"
#include "data_dirs.h"

#include "box_crypto.h"
#include "credential_store.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>

#include <algorithm>
#include <functional>

namespace {

QString capped(const QString &s, int max) { return s.left(max); }

const char k_key_name[] = "site-app-store";

QJsonObject stamp_json(const site_time::stamp &s) {
	if (!s.valid())
		return {};
	// In UTC, always: a time written with whatever zone it was made in read
	// back as a different spelling of the same instant (+00:00 against Z, in
	// a UTC session), so a store did not write the same bytes twice.
	return { { "at", s.when.toUTC().toString(Qt::ISODate) }, { "how", int(s.how) } };
}

site_time::stamp stamp_of(const QJsonObject &o) {
	site_time::stamp s;
	s.when = QDateTime::fromString(o.value("at").toString(), Qt::ISODate).toLocalTime();
	const int how = o.value("how").toInt();
	if (s.when.isValid() && how >= int(site_time::precision::minute) &&
	    how <= int(site_time::precision::rough))
		s.how = site_time::precision(how);
	return s;
}

}  // namespace

message_store::message_store(QObject *parent) : QObject(parent) {}

// **The page's part of a line's extra**, measured for its bound: the
// photos and videos this program wrote are listed there too, as many as the
// message holds (holder, 2026-12-14: "no arbitrary limits"), and are not the
// page's to grow.
static qsizetype page_extra_size(QJsonObject extra) {
	extra.remove(QStringLiteral("photos"));
	extra.remove(QStringLiteral("videos"));
	return QJsonDocument(extra).toJson(QJsonDocument::Compact).size();
}

void message_store::reindex(conversation &c) {
	c.index.clear();
	for (int i = 0; i < c.lines.size(); ++i)
		c.index.insert(c.lines.at(i).id, i);
}

// **Stretches read apart are put in order by their times** (reported
// 2026-12-14, the 0.72-018 trial): a screenful sharing no line with what was
// kept is placed by the times known when it came, and a line whose day break
// had scrolled out carries only a rough one, passed over in that placing --
// so a stretch read later, and older, went in after it. In one conversation
// 27 November came after 2 December in four places, and the window, showing
// the kept order, kept 2 December at its top while older lines went in below
// it: scrolling back "stopped at 2 Dec". A stretch is lines each recorded as
// following the one before (site_line::after), in the site's own order,
// which nothing here changes; the stretches are ordered by the first time in
// each that is a clock time on a known day. One with no such time stays
// behind the stretch before it, as it was placed. True when anything moved.
bool message_store::order_stretches(const QString &site, conversation &c) {
	const id_time_fn ids = m_id_times.value(site);
	struct stretch {
		int from = 0, to = 0;   // [from, to)
		QDateTime key;
	};
	QList<stretch> parts;
	for (int i = 0; i < c.lines.size(); ++i) {
		const site_line &l = c.lines.at(i);
		if (parts.isEmpty() || l.after.isEmpty() || l.after != c.lines.at(i - 1).id)
			parts.append(stretch{ i, i, {} });
		stretch &p = parts.last();
		p.to = i + 1;
		if (!p.key.isValid() && l.when.valid() && l.when.how == site_time::precision::minute &&
		    !(ids && ids(l).began))
			p.key = l.when.when;
	}
	// One with no clock time rides with the one before it; at the very
	// start, with the one after.
	QList<stretch> keyed;
	for (const stretch &p : std::as_const(parts)) {
		if (!keyed.isEmpty() && !p.key.isValid())
			keyed.last().to = p.to;
		else if (!keyed.isEmpty() && !keyed.last().key.isValid()) {
			keyed.last().to = p.to;
			keyed.last().key = p.key;
		} else
			keyed.append(p);
	}
	if (keyed.size() < 2)
		return false;
	QList<stretch> sorted = keyed;
	std::stable_sort(sorted.begin(), sorted.end(), [](const stretch &a, const stretch &b) {
		if (!a.key.isValid() || !b.key.isValid())
			return false;
		return a.key < b.key;
	});
	bool moved = false;
	for (int i = 0; i < sorted.size() && !moved; ++i)
		moved = sorted.at(i).from != keyed.at(i).from;
	if (!moved)
		return false;
	QList<site_line> lines;
	lines.reserve(c.lines.size());
	for (const stretch &p : std::as_const(sorted))
		for (int i = p.from; i < p.to; ++i)
			lines.append(c.lines.at(i));
	c.lines = lines;
	reindex(c);
	return true;
}

void message_store::take_threads(const QString &site, const QList<site_thread> &threads) {
	if (site.isEmpty())
		return;
	site_map &convs = m_sites[site.left(k_field_max)];
	bool changed = false;
	for (const site_thread &t : threads) {
		const QString id = capped(t.id, k_field_max);
		if (id.isEmpty())
			continue;
		if (!convs.contains(id) && convs.size() >= k_threads_max)
			continue;
		site_thread &h = convs[id].head;
		const site_thread before = h;
		h.id = id;
		if (!t.title.isEmpty())
			h.title = capped(t.title, k_field_max);
		if (!t.snippet.isEmpty())
			h.snippet = capped(t.snippet, k_field_max);
		// The list's time is the newest activity, which does move: a later
		// reading with a later time is news, not a worse reading of the same.
		if (t.last.valid() && (!h.last.valid() || t.last.when > h.last.when))
			h.last = t.last;
		else
			h.last = site_time::better(h.last, t.last);
		h.unread = t.unread;
		if (!t.picture.isEmpty())
			h.picture = capped(t.picture, k_link_max);
		h.active = t.active;
		changed = changed || h.title != before.title || h.snippet != before.snippet ||
		          h.last.when != before.last.when || h.unread != before.unread ||
		          h.picture != before.picture || h.active != before.active;
	}
	if (changed)
		emit threads_changed(site);
}

int message_store::take_lines(const QString &site, const QString &thread,
                              const QList<site_line> &batch, bool screenful) {
	const QString sid = site.left(k_field_max), tid = thread.left(k_field_max);
	if (sid.isEmpty() || tid.isEmpty())
		return 0;
	site_map &convs = m_sites[sid];
	if (!convs.contains(tid) && convs.size() >= k_threads_max)
		return 0;
	conversation &c = convs[tid];
	if (c.head.id.isEmpty())
		c.head.id = tid;

	int added = 0;
	bool edited = false;
	const auto clean = [&](const site_line &in) {
		site_line l = in;
		l.id     = capped(l.id, k_field_max);
		l.sender = capped(l.sender, k_field_max);
		l.text   = capped(l.text, k_text_max);
		l.link   = capped(l.link, k_link_max);
		if (!l.extra.isEmpty() && page_extra_size(l.extra) > k_extra_max)
			l.extra = QJsonObject();
		take_id_time(sid, l);
		return l;
	};
	const auto insert_at = [&](int pos, const site_line &l) {
		if (c.lines.size() >= k_lines_max)
			return false;
		c.lines.insert(pos, l);
		reindex(c);
		++added;
		return true;
	};

	// **Merged by id, in the order the site showed them.** A new line goes
	// after the known line above it in this screenful; new lines above the
	// first known one go just before it. A screenful sharing no line with
	// what is known -- a long scroll back -- is placed by time.
	int after = -1;              // position of the last line placed
	QList<site_line> waiting;    // new, above any known line in this batch
	for (const site_line &raw : batch) {
		const site_line l = clean(raw);
		if (l.id.isEmpty())
			continue;
		const auto known = c.index.constFind(l.id);
		if (known != c.index.constEnd()) {
			int at = known.value();
			site_line &have = c.lines[at];
			if (!l.text.isEmpty() && l.text != have.text) {
				// **Keep the text being overwritten, when asked to** -- a
				// message unsent, or edited (#site-app-unsent). Messenger
				// replaces an unsent message's words with a notice that does
				// not contain them, and an edit with different words; a fuller
				// re-read of the same message contains what was there, so
				// `contains` lets that pass unrecorded (the comment's old
				// "emoji resolved late"). The earlier text goes in `prior`,
				// bounded like any field a page fills.
				// Nor a cleaner re-read that holds only part of the old text:
				// a capture that learned to leave a reaction's emoji or a
				// sender's name out of the words (2026-12-12) reads every such
				// message again shorter, and those are not edits. An edit that
				// only deletes is missed by this, which is the smaller harm.
				if (m_keep_replaced.contains(site) && !have.text.isEmpty() &&
				    !l.text.contains(have.text) && !have.text.contains(l.text)) {
					QJsonArray prior = have.extra.value(QLatin1String("prior")).toArray();
					const QDateTime seen =
					  l.first_seen.isValid() ? l.first_seen : QDateTime::currentDateTimeUtc();
					QJsonObject was;
					was.insert(QStringLiteral("text"), have.text);
					was.insert(QStringLiteral("seen"), seen.toUTC().toString(Qt::ISODate));
					prior.append(was);
					while (prior.size() > k_prior_max)
						prior.removeFirst();
					have.extra.insert(QStringLiteral("prior"), prior);
					while (!prior.isEmpty() &&
					       QJsonDocument(have.extra).toJson(QJsonDocument::Compact).size() > k_extra_max) {
						prior.removeFirst();
						if (prior.isEmpty())
							have.extra.remove(QStringLiteral("prior"));
						else
							have.extra.insert(QStringLiteral("prior"), prior);
					}
				}
				have.text = l.text;
				edited = true;
			}
			if (have.sender.isEmpty() && !l.sender.isEmpty())
				have.sender = l.sender;
			if (have.link.isEmpty() && !l.link.isEmpty())
				have.link = l.link;
			if (have.after.isEmpty() && !l.after.isEmpty())
				have.after = l.after;
			// The newest reading: counts move, and a photo's address is
			// signed for a while and then replaced. The kept earlier text
			// (above) rides through a reading that carries its own extra.
			if (!l.extra.isEmpty() && l.extra != have.extra) {
				// What this program added rides through: the earlier texts,
				// and the photos written for another program (#site-app-export).
				QJsonObject kept;
				for (const char *own : { "prior", "photos", "videos" }) {
					const QJsonValue v = have.extra.value(QLatin1String(own));
					if (!v.isUndefined() && !l.extra.contains(QLatin1String(own)))
						kept.insert(QLatin1String(own), v);
				}
				QJsonObject next = l.extra;
				for (auto k = kept.begin(); k != kept.end(); ++k)
					next.insert(k.key(), k.value());
				if (next != have.extra) {
					have.extra = next;
					edited = true;
				}
			}
			const site_time::precision was = have.when.how;
			have.when = site_time::better(have.when, l.when);
			if (have.when.how != was || take_id_time(sid, have))
				edited = true;
			for (const site_line &w : std::as_const(waiting))
				if (insert_at(at, w))
					++at;
			waiting.clear();
			after = at;
		} else if (after >= 0) {
			if (insert_at(after + 1, l))
				++after;
		} else {
			waiting << l;
		}
	}
	// **A screenful sharing nothing goes in as one block, in its own order**,
	// placed by its best-known time. Placing each line by its own time
	// reordered a single screenful: a line whose day break had scrolled out
	// carries only a rough time (messenger_app), which can sort after the
	// lines below it. The site's order within a screenful is the one thing
	// known for certain.
	if (!waiting.isEmpty()) {
		site_time::stamp anchor;
		for (const site_line &w : std::as_const(waiting))
			if (w.when.valid() && w.when.how != site_time::precision::rough) {
				anchor = w.when;
				break;
			}
		int pos = c.lines.size();
		if (anchor.valid())
			for (int i = 0; i < c.lines.size(); ++i) {
				const site_time::stamp &t = c.lines.at(i).when;
				if (t.valid() && t.how != site_time::precision::rough && t.when > anchor.when) {
					pos = i;
					break;
				}
			}
		for (const site_line &w : std::as_const(waiting))
			if (insert_at(pos, w))
				++pos;
	}
	// Each line of a screenful follows the one before it in that screenful.
	if (screenful) {
		QString before;
		for (const site_line &in : batch) {
			const QString id = capped(in.id, k_field_max);
			const auto at = c.index.constFind(id);
			if (!before.isEmpty() && at != c.index.cend()) {
				site_line &l = c.lines[*at];
				// **What was once seen side by side stays so.** The page draws
				// part of its list, and a message it has not drawn yet, or one
				// since deleted, is missing from a screenful without a sign:
				// the line after it then seemed to follow the one before it,
				// and a conversation kept whole was said to have holes.
				const bool joined = *at > 0 && !l.after.isEmpty() && l.after == c.lines.at(*at - 1).id;
				if (l.after != before && !(joined && c.index.value(before, -1) < *at)) {
					l.after = before;
					edited = true;
				}
			}
			before = at != c.index.cend() ? id : QString();
		}
	}
	if ((added || edited) && m_time_ordered.contains(sid) && order_stretches(sid, c))
		edited = true;
	if (added || edited)
		emit lines_changed(sid, tid);
	return added;
}

QJsonValue message_store::line_extra(const QString &site, const QString &thread,
                                     const QString &line, const QString &key) const {
	const auto s = m_sites.constFind(site);
	if (s == m_sites.cend())
		return {};
	const auto c = s->constFind(thread);
	if (c == s->cend())
		return {};
	const auto at = c->index.constFind(line);
	return at == c->index.cend() ? QJsonValue() : c->lines.at(*at).extra.value(key);
}

bool message_store::set_line_extra(const QString &site, const QString &thread,
                                   const QString &line, const QString &key, const QJsonValue &value) {
	auto s = m_sites.find(site);
	if (s == m_sites.end())
		return false;
	auto c = s->find(thread);
	if (c == s->end())
		return false;
	const auto at = c->index.constFind(line);
	if (at == c->index.cend())
		return false;
	QJsonObject extra = c->lines.at(*at).extra;
	extra.insert(key, value);
	c->lines[*at].extra = extra;
	emit lines_changed(site, thread);
	return true;
}

void message_store::mark_start(const QString &site, const QString &thread,
                               const QString &by, const QStringList &opening) {
	auto s = m_sites.find(site);
	if (s == m_sites.end())
		return;
	auto c = s->find(thread);
	if (c == s->end())
		return;
	site_thread &h = c->head;
	const QString how = by == QLatin1String("page") ? by : QStringLiteral("dry");
	QStringList lines;
	for (const QString &l : opening.mid(0, 12))
		lines << capped(l, k_field_max);
	// The page's word outranks a guess, and is not taken back by one.
	const bool better = !h.start || (how == QLatin1String("page") && h.start_by != how) ||
	                    (how == QLatin1String("page") && !lines.isEmpty() && lines != h.opening);
	if (!better)
		return;
	h.start = true;
	h.start_by = h.start_by == QLatin1String("page") ? h.start_by : how;
	if (!lines.isEmpty())
		h.opening = lines;
	emit lines_changed(site, thread);
}

bool message_store::take_id_time(const QString &site, site_line &l) const {
	const auto fn = m_id_times.constFind(site);
	if (fn == m_id_times.constEnd())
		return false;
	const id_time t = (*fn)(l);
	if (!t.when.isValid() || (l.when.how == site_time::precision::minute && l.when.when == t.when))
		return false;
	l.when.when = t.when;
	l.when.how  = site_time::precision::minute;
	return true;
}

void message_store::set_id_times(const QString &site, id_time_fn fn) {
	m_id_times.insert(site, std::move(fn));
	// What is kept was read before this was known.
	const auto s = m_sites.find(site);
	if (s == m_sites.end())
		return;
	int timed = 0;
	for (conversation &c : *s) {
		int here = 0;
		for (site_line &l : c.lines)
			here += take_id_time(site, l);
		if (here > 0 && m_time_ordered.contains(site))
			order_stretches(site, c);
		timed += here;
	}
	if (timed > 0)
		qInfo("messages: %d kept lines of %s took the time their ids say", timed, qPrintable(site));
}

// A line follows the one kept before it where some screenful showed the two
// together. **It does too where a screenful showed it after an earlier one
// and all between them is joined to that**: the page had not drawn those, or
// they have been deleted from it since (2026-12-17: fourteen such marks in a
// conversation read twice from end to end).
bool message_store::gap_before(const conversation &c, int i) {
	if (i == 0)
		return !c.head.start;
	const QString &after = c.lines.at(i).after;
	if (after == c.lines.at(i - 1).id)
		return false;
	const int from = after.isEmpty() ? -1 : c.index.value(after, -1);
	if (from < 0 || from >= i)
		return true;
	for (int k = from + 1; k < i; ++k)
		if (c.lines.at(k).after != c.lines.at(k - 1).id)
			return true;
	return false;
}

bool message_store::whole_before(const QString &site, const QString &thread,
                                 const QSet<QString> &seen) const {
	const auto s = m_sites.constFind(site);
	if (s == m_sites.constEnd())
		return false;
	const auto c = s->constFind(thread);
	if (c == s->constEnd() || !c->head.start)
		return false;
	for (int i = 0; i < c->lines.size(); ++i) {
		if (gap_before(*c, i))
			return false;   // before anything seen
		if (seen.contains(c->lines.at(i).id))
			return true;
	}
	return false;   // none of them is kept
}

void message_store::set_time_ordered(const QString &site, bool on) {
	if (on)
		m_time_ordered.insert(site);
	else
		m_time_ordered.remove(site);
}

void message_store::set_keep_replaced(const QString &site, bool on) {
	if (on)
		m_keep_replaced.insert(site);
	else
		m_keep_replaced.remove(site);
}

void message_store::mark_read(const QString &site, const QString &thread,
                              const QString &line_id) {
	auto s = m_sites.find(site);
	if (s == m_sites.end())
		return;
	auto c = s->find(thread);
	if (c == s->end() || !c->index.contains(line_id))
		return;
	c->head.read_up_to = line_id;
	c->head.unread = false;
	emit threads_changed(site);
}

QList<site_thread> message_store::threads(const QString &site) const {
	QList<site_thread> out;
	for (const conversation &c : m_sites.value(site))
		out << c.head;
	std::stable_sort(out.begin(), out.end(), [](const site_thread &a, const site_thread &b) {
		if (a.last.valid() != b.last.valid())
			return a.last.valid();
		return a.last.when > b.last.when;
	});
	return out;
}

QList<site_line> message_store::lines(const QString &site, const QString &thread) const {
	return m_sites.value(site).value(thread).lines;
}

site_thread message_store::thread(const QString &site, const QString &id) const {
	return m_sites.value(site).value(id).head;
}

QString message_store::thread_holding(const QString &site, const QString &line_id,
                                     const QString &except) const {
	const auto s = m_sites.constFind(site);
	if (s == m_sites.cend() || line_id.isEmpty())
		return QString();
	for (auto c = s->cbegin(); c != s->cend(); ++c)
		if (c.key() != except && c->index.contains(line_id))
			return c.key();
	return QString();
}

int message_store::drop_misfiled(const QString &site) {
	auto s = m_sites.find(site);
	if (s == m_sites.end())
		return 0;
	// Where each id was read first: its conversation and when.
	struct first { QString thread; QDateTime at; };
	QHash<QString, first> owner;
	QSet<QString> shared;
	for (auto c = s->cbegin(); c != s->cend(); ++c)
		for (const site_line &l : c->lines) {
			auto o = owner.find(l.id);
			if (o == owner.end()) {
				owner.insert(l.id, { c.key(), l.first_seen });
				continue;
			}
			shared.insert(l.id);
			if (l.first_seen.isValid() && (!o->at.isValid() || l.first_seen < o->at))
				*o = { c.key(), l.first_seen };
		}
	if (shared.isEmpty())
		return 0;
	int gone = 0;
	for (auto c = s->begin(); c != s->end(); ++c) {
		const int before = c->lines.size();
		c->lines.removeIf([&](const site_line &l) {
			if (!shared.contains(l.id) || !l.first_seen.isValid())
				return false;
			const first &o = owner.value(l.id);
			return o.at.isValid() && o.thread != c.key();
		});
		if (c->lines.size() != before) {
			gone += before - c->lines.size();
			reindex(*c);
			emit lines_changed(site, c.key());
		}
	}
	return gone;
}

void message_store::keep_newest(const QString &site, const QString &thread, int keep) {
	auto s = m_sites.find(site);
	if (s == m_sites.end())
		return;
	auto c = s->find(thread);
	if (c == s->end() || c->lines.size() <= keep || keep < 0)
		return;
	// The cut-off is the keep-th newest time; lines are dropped where they
	// are, so the order the site gave is untouched.
	QList<QDateTime> times;
	times.reserve(c->lines.size());
	for (const site_line &l : std::as_const(c->lines))
		times << l.when.when;
	std::sort(times.begin(), times.end(), std::greater<>());
	const QDateTime cut = times.at(keep - 1 < 0 ? 0 : keep - 1);
	int over = c->lines.size() - keep;
	for (int i = 0; i < c->lines.size() && over > 0;) {
		if (keep == 0 || c->lines.at(i).when.when < cut) {
			c->lines.removeAt(i);
			--over;
		} else {
			++i;
		}
	}
	reindex(*c);
	emit lines_changed(site, thread);
}

void message_store::forget_site(const QString &site) {
	m_aux.remove(site);
	if (m_sites.remove(site))
		emit threads_changed(site);
}

QJsonObject message_store::aux(const QString &site, const QString &key) const {
	return m_aux.value(site).value(key).toObject();
}

void message_store::set_aux(const QString &site, const QString &key, const QJsonObject &value) {
	if (site.isEmpty() || key.isEmpty())
		return;
	QJsonObject &of = m_aux[site.left(k_field_max)];
	if (value.isEmpty())
		of.remove(key);
	else
		of.insert(key.left(k_field_max), value);
}

void message_store::forget_all() {
	const QStringList sites = m_sites.keys();
	m_sites.clear();
	m_aux.clear();
	QFile::remove(file_path());
	QFile::remove(old_sealed_path());   // in case migration never ran
	credential_store::clear_named(k_key_name);
	m_key.clear();
	m_from_sealed = false;
	m_migration_pending = false;
	for (const QString &s : sites)
		emit threads_changed(s);
}

QString message_store::file_path() {
	return QDir(data_dirs::data())
	    .filePath(QStringLiteral("site-apps.json"));
}

QString message_store::old_sealed_path() {
	return QDir(data_dirs::data())
	    .filePath(QStringLiteral("site-apps.sealed"));
}

const char *message_store::key_name() { return k_key_name; }

namespace {

QString precision_word(site_time::precision how) {
	switch (how) {
	case site_time::precision::minute: return QStringLiteral("minute");
	case site_time::precision::day:    return QStringLiteral("day");
	case site_time::precision::rough:  return QStringLiteral("rough");
	case site_time::precision::none:   break;
	}
	return QString();
}

// A time and how exact it is, as two plain fields: an analysis wants a
// string it can sort, not this file's {at, how}.
void put_stamp(QJsonObject &o, const char *key, const site_time::stamp &s) {
	const QString name = QString::fromLatin1(key);
	o.insert(name, s.valid() ? s.when.toUTC().toString(Qt::ISODate) : QString());
	o.insert(name + QStringLiteral("_precision"), s.valid() ? precision_word(s.how) : QString());
}

}  // namespace

QByteArray message_store::export_lines(const export_query &query) const {
	QByteArray out;
	const auto emit_line = [&out](const QJsonObject &o) {
		out += QJsonDocument(o).toJson(QJsonDocument::Compact);
		out += '\n';
	};
	QStringList site_ids = m_sites.keys();
	site_ids.sort();
	for (const QString &site : std::as_const(site_ids)) {
		if (!query.site.isEmpty() && site != query.site)
			continue;
		const site_map &convs_of = m_sites[site];
		// The list's order, newest activity first, as the window shows it.
		QList<const conversation *> convs;
		for (const conversation &c : convs_of)
			if (query.thread.isEmpty() || c.head.id == query.thread)
				convs.append(&c);
		std::stable_sort(convs.begin(), convs.end(),
		                 [](const conversation *a, const conversation *b) {
			if (a->head.last.when != b->head.last.when)
				return a->head.last.when > b->head.last.when;
			return a->head.id < b->head.id;
		});
		for (const conversation *c : std::as_const(convs)) {
			// **What has not been seen** (reported 2026-12-13): a line
			// whose `after` is not the line kept before it has a gap above
			// it, and the first has one unless the start was reached.
			if (query.threads_only) {
				int spans = 0;
				for (int i = 0; i < c->lines.size(); ++i)
					if (i == 0 || gap_before(*c, i))
						++spans;
				QJsonObject o{ { "site", site }, { "thread", c->head.id },
				               { "title", c->head.title }, { "snippet", c->head.snippet },
				               { "unread", c->head.unread },
				               { "lines", int(c->lines.size()) },
				               { "spans", spans }, { "start", c->head.start } };
				// How the start is known, and the page's own opening card.
				if (c->head.start)
					o.insert("start_by", c->head.start_by.isEmpty() ? QStringLiteral("dry") : c->head.start_by);
				if (!c->head.opening.isEmpty())
					o.insert("opening", QJsonArray::fromStringList(c->head.opening));
				put_stamp(o, "last", c->head.last);
				emit_line(o);
				continue;
			}
			for (int i = 0; i < c->lines.size(); ++i) {
				const site_line &l = c->lines.at(i);
				if (query.seen_since.isValid() &&
				    (!l.first_seen.isValid() || l.first_seen < query.seen_since))
					continue;
				const QString seen = l.first_seen.isValid()
				                         ? l.first_seen.toUTC().toString(Qt::ISODate)
				                         : QString();
				QJsonObject found;
				const QString text = query.text_for.contains(site)
				                         ? query.text_for.value(site)(c->head, c->lines, l, &found)
				                         : l.text;
				QJsonObject o{ { "site", site }, { "thread", c->head.id },
				               { "title", c->head.title }, { "id", l.id },
				               { "out", l.outgoing }, { "from", l.sender },
				               { "text", text }, { "seen", seen } };
				put_stamp(o, "when", l.when);
				// Better than the minute the page prints; and for a call, when
				// it began, where the page says when it ended.
				if (const auto fn = m_id_times.constFind(site); fn != m_id_times.constEnd())
					if (const id_time t = (*fn)(l); t.when.isValid()) {
						o.insert("when_precision", "exact");
						if (t.began)
							o.insert("when_is", "began");
					}
				o.insert("gap_before", gap_before(*c, i));
				// The photos written for another program, by their full path.
				QJsonArray files;
				for (const QJsonValue &pv : l.extra.value(QLatin1String("photos")).toArray()) {
					const QString f = pv.toObject().value(QLatin1String("file")).toString();
					if (!f.isEmpty() && !query.photo_dir.isEmpty())
						files.append(QDir(query.photo_dir).filePath(f));
				}
				if (!files.isEmpty())
					o.insert("photo_files", files);
				QJsonArray videos;
				for (const QJsonValue &pv : l.extra.value(QLatin1String("videos")).toArray()) {
					const QString f = pv.toObject().value(QLatin1String("file")).toString();
					if (!f.isEmpty() && !query.photo_dir.isEmpty())
						videos.append(QDir(query.photo_dir).filePath(f));
				}
				if (!videos.isEmpty())
					o.insert("video_files", videos);
				if (!l.link.isEmpty())
					o.insert("link", l.link);
				QJsonObject extra = l.extra;
				for (auto f = found.constBegin(); f != found.constEnd(); ++f)
					if (!extra.contains(f.key()))
						extra.insert(f.key(), f.value());
				if (!extra.isEmpty())
					o.insert("extra", extra);
				emit_line(o);
			}
		}
	}
	return out;
}

QByteArray message_store::to_json() const {
	// **Sorted, so equal stores write equal bytes.** QHash promises no order,
	// and two hashes holding the same keys need not iterate alike; a file
	// that changes when nothing in it did is a diff nobody can read.
	QJsonObject sites;
	QStringList site_ids = m_sites.keys();
	site_ids.sort();
	for (const QString &site : std::as_const(site_ids)) {
		const site_map &convs_of = m_sites[site];
		QStringList ids = convs_of.keys();
		ids.sort();
		QJsonArray convs;
		for (const QString &id : std::as_const(ids)) {
			const conversation &c = convs_of[id];
			QJsonArray lines;
			for (const site_line &l : c.lines) {
				QJsonObject o{ { "id", l.id }, { "out", l.outgoing },
					             { "from", l.sender }, { "text", l.text },
					             { "when", stamp_json(l.when) },
					             { "seen", l.first_seen.isValid()
						                       ? l.first_seen.toUTC().toString(Qt::ISODate)
						                       : QString() } };
				// Only where there is one: a Messenger line has none, and a
				// store written before links existed reads back the same.
				if (!l.link.isEmpty())
					o.insert("link", l.link);
				if (!l.extra.isEmpty())
					o.insert("extra", l.extra);
				if (!l.after.isEmpty())
					o.insert("after", l.after);
				lines.append(o);
			}
			QJsonObject head{ { "id", c.head.id }, { "title", c.head.title },
			                  { "snippet", c.head.snippet },
			                  { "last", stamp_json(c.head.last) },
			                  { "unread", c.head.unread },
			                  { "read", c.head.read_up_to },
			                  { "picture", c.head.picture },
			                  { "lines", lines } };
			if (c.head.start) {
				head.insert("start", true);
				head.insert("start_by", c.head.start_by.isEmpty() ? QStringLiteral("dry") : c.head.start_by);
			}
			if (!c.head.opening.isEmpty())
				head.insert("opening", QJsonArray::fromStringList(c.head.opening));
			convs.append(head);
		}
		sites.insert(site, convs);
	}
	QJsonObject root{ { "version", 1 }, { "sites", sites } };
	// Only where there is some: a store from before reads and writes the same.
	QJsonObject aux;
	for (auto it = m_aux.cbegin(); it != m_aux.cend(); ++it)
		if (!it.value().isEmpty())
			aux.insert(it.key(), it.value());
	if (!aux.isEmpty())
		root.insert("aux", aux);
	return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

bool message_store::from_json(const QByteArray &json) {
	const QJsonObject root = QJsonDocument::fromJson(json).object();
	if (root.value("version").toInt() != 1)
		return false;
	const QJsonObject sites = root.value("sites").toObject();
	const QJsonObject aux = root.value("aux").toObject();
	for (auto a = aux.begin(); a != aux.end(); ++a) {
		const QJsonObject keys = a.value().toObject();
		for (auto k = keys.begin(); k != keys.end(); ++k)
			set_aux(a.key(), k.key(), k.value().toObject());
	}
	for (auto s = sites.begin(); s != sites.end(); ++s) {
		QList<site_thread> heads;
		for (const QJsonValue &cv : s.value().toArray()) {
			const QJsonObject c = cv.toObject();
			site_thread t;
			t.id      = c.value("id").toString();
			t.title   = c.value("title").toString();
			t.snippet = c.value("snippet").toString();
			t.last    = stamp_of(c.value("last").toObject());
			t.unread  = c.value("unread").toBool();
			t.picture = c.value("picture").toString();
			heads << t;
			QList<site_line> lines;
			for (const QJsonValue &lv : c.value("lines").toArray()) {
				const QJsonObject o = lv.toObject();
				site_line l;
				l.id         = o.value("id").toString();
				l.outgoing   = o.value("out").toBool();
				l.sender     = o.value("from").toString();
				l.text       = o.value("text").toString();
				l.link       = o.value("link").toString();
				l.extra      = o.value("extra").toObject();
				l.after      = o.value("after").toString();
				l.when       = stamp_of(o.value("when").toObject());
				l.first_seen = QDateTime::fromString(o.value("seen").toString(), Qt::ISODate)
				                   .toLocalTime();
				lines << l;
			}
			take_lines(s.key(), t.id, lines, false);
			if (c.value("start").toBool()) {
				QStringList opening;
				for (const QJsonValue &v : c.value("opening").toArray())
					opening << v.toString();
				mark_start(s.key(), t.id, c.value("start_by").toString(), opening);
			}
			const QString read = c.value("read").toString();
			if (!read.isEmpty())
				mark_read(s.key(), t.id, read);
		}
		take_threads(s.key(), heads);
	}
	return true;
}

QByteArray message_store::sealed(const QByteArray &key) const {
	return box_crypto::seal_with_key(to_json(), key);
}

bool message_store::open_sealed(const QByteArray &blob, const QByteArray &key) {
	QByteArray json;
	return box_crypto::open_with_key(blob, key, &json) && from_json(json);
}

bool message_store::load_from_disk(QString *why) {
	QFile f(file_path());
	if (f.exists()) {
		if (!f.open(QIODevice::ReadOnly) || !from_json(f.readAll())) {
			if (why)
				*why = QStringLiteral("What was kept could not be read.");
			return false;
		}
		return true;
	}
	// Migrate a store a sealing build left: read it once through the keyring,
	// and the next save writes it plaintext at the new path (#site-app-plaintext).
	QFile old(old_sealed_path());
	if (!old.exists())
		return true;   // nothing kept yet is not a failure
	if (box_crypto::available() && key(why, false) &&
	    old.open(QIODevice::ReadOnly) && open_sealed(old.readAll(), m_key)) {
		m_from_sealed = true;
		return true;
	}
	// The old file is there but could not be opened (no keyring this session).
	// Do NOT let this session persist, or an empty json would shadow the
	// sealed file for ever; a later session with the keyring migrates it.
	m_migration_pending = true;
	if (why && why->isEmpty())
		*why = QStringLiteral("An older encrypted store is present but its key is not in the keyring.");
	return false;
}

bool message_store::save_to_disk(QString *why) {
	if (m_migration_pending) {
		// A sealing build's file is waiting to be migrated and the keyring
		// was absent; writing now would shadow it. Keep this session in memory.
		if (why)
			*why = QStringLiteral("An older encrypted store could not be migrated this "
			                      "session, so nothing is written over it.");
		return false;
	}
	const QByteArray json = to_json();
	QDir().mkpath(QFileInfo(file_path()).absolutePath());
	QSaveFile out(file_path());
	if (!out.open(QIODevice::WriteOnly) || out.write(json) != json.size() || !out.commit()) {
		if (why)
			*why = QStringLiteral("The store could not be written: ") + out.errorString();
		return false;
	}
	// The protection for a file in $HOME is its permissions and the disk.
	QFile::setPermissions(file_path(), QFile::ReadOwner | QFile::WriteOwner);
	// Migrated from a sealing build: the old key is no longer anything's and
	// the old file is superseded, so drop both.
	if (m_from_sealed) {
		credential_store::clear_named(k_key_name);
		QFile::remove(old_sealed_path());
		m_key.clear();
		m_from_sealed = false;
	}
	return true;
}

bool message_store::key(QString *why, bool create) {
	if (!m_key.isEmpty())
		return true;
	QByteArray k;
	if (credential_store::load_named(k_key_name, &k) && k.size() == box_crypto::secret_key_size()) {
		m_key = k;
		return true;
	}
	if (!create) {
		if (why)
			*why = credential_store::available()
			         ? QStringLiteral("The key to what was kept is not in the keyring.")
			         : credential_store::unavailable_reason();
		return false;
	}
	k = box_crypto::random_bytes(box_crypto::secret_key_size());
	if (!credential_store::save_named(k_key_name,
	                                  QStringLiteral("Hydra \u2014 site apps' store key"), k)) {
		if (why)
			*why = credential_store::available()
			         ? QStringLiteral("The keyring would not keep the store's key.")
			         : credential_store::unavailable_reason();
		return false;
	}
	m_key = k;
	return true;
}
