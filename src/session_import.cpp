#include "session_import.h"

#include "session_file.h"   // generated from src/wire/session_file.situ

/// @pkg_optional liblz4 defines HYDRA_HAVE_LZ4
#ifdef HYDRA_HAVE_LZ4
#include <lz4.h>
#endif

#include <QFileInfo>
#include <QHash>
#include <QSet>
#include <QPair>
#include <algorithm>
#include <limits>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QStandardPaths>

namespace session_import {

QByteArray lz4_block_builtin(const QByteArray &in, int expected_size,
                              QString *error) {
	auto fail = [&](const char *why) {
		if (error)
			*error = QString::fromLatin1(why);
		return QByteArray();
	};
	if (expected_size < 0 || expected_size > (1 << 30))
		return fail("implausible decompressed size");

	QByteArray out;
	out.resize(expected_size);
	const quint8 *ip  = reinterpret_cast<const quint8 *>(in.constData());
	const quint8 *end = ip + in.size();
	quint8 *op        = reinterpret_cast<quint8 *>(out.data());
	quint8 *oend      = op + expected_size;

	// The format is a run of sequences, each: a token byte whose high nibble is
	// a literal length and whose low nibble is a match length, then any length
	// extension bytes, then the literals, then a two-byte little-endian offset
	// backwards into what has already been written, then the match.
	//
	// Every read is checked against `end` and every write against `oend`
	// *before* it happens. That is the whole safety argument: this parses a
	// file written by another program, and a truncated or corrupt one must come
	// back as an error rather than as a walk off the end of a buffer.
	while (ip < end) {
		const quint32 token = *ip++;
		quint32 lit = token >> 4;
		if (lit == 15) {
			quint32 more;
			do {
				if (ip >= end)
					return fail("truncated literal length");
				more = *ip++;
				lit += more;
				if (lit > quint32(1 << 30))
					return fail("implausible literal length");
			} while (more == 255);
		}
		if (quint32(end - ip) < lit)
			return fail("literal run past end of input");
		if (quint32(oend - op) < lit)
			return fail("literal run past end of output");
		memcpy(op, ip, lit);
		ip += lit;
		op += lit;

		// The final sequence is literals only: no offset follows it.
		if (ip == end)
			break;
		if (end - ip < 2)
			return fail("truncated match offset");
		const quint32 offset = quint32(ip[0]) | (quint32(ip[1]) << 8);
		ip += 2;
		if (offset == 0)
			return fail("zero match offset");
		if (quint32(op - reinterpret_cast<quint8 *>(out.data())) < offset)
			return fail("match offset points before the output");

		quint32 match = token & 0x0F;
		if (match == 15) {
			quint32 more;
			do {
				if (ip >= end)
					return fail("truncated match length");
				more = *ip++;
				match += more;
				if (match > quint32(1 << 30))
					return fail("implausible match length");
			} while (more == 255);
		}
		match += 4;   // the format's minimum match
		if (quint32(oend - op) < match)
			return fail("match run past end of output");

		// Byte at a time, because the ranges legitimately overlap: an offset of
		// one with a length of ten is how the format writes a run of the same
		// byte, and memcpy would be undefined there.
		const quint8 *m = op - offset;
		for (quint32 i = 0; i < match; ++i)
			*op++ = *m++;
	}

	if (op != oend)
		return fail("decompressed size does not match the header");
	return out;
}

bool using_system_lz4() {
#ifdef HYDRA_HAVE_LZ4
	return true;
#else
	return false;
#endif
}

QByteArray lz4_block_decompress(const QByteArray &in, int expected_size,
                                 QString *error) {
#ifdef HYDRA_HAVE_LZ4
	// The audited one where it exists. Same contract as the built-in: the
	// expected size bounds the output, and anything that does not fill it
	// exactly is a corrupt block rather than a short answer.
	if (expected_size < 0 || expected_size > (1 << 30)) {
		if (error)
			*error = "implausible decompressed size";
		return QByteArray();
	}
	QByteArray out;
	out.resize(expected_size);
	const int n = LZ4_decompress_safe(in.constData(), out.data(), in.size(),
	                                   expected_size);
	if (n < 0 || n != expected_size) {
		if (error)
			*error = "corrupt LZ4 block";
		return QByteArray();
	}
	return out;
#else
	return lz4_block_builtin(in, expected_size, error);
#endif
}

// A view of `n` bytes for the generated accessors (src/wire/session_file.situ).
// Their `_required` says first whether the whole of a thing is there, counting
// each length so that it cannot wrap, and only then is it read.
static situ_view_t view_of(const uint8_t *p, quint32 n) {
	situ_msg_t whole;
	// The accessors take writable bytes; nothing here writes any.
	situ_msg_init(&whole, const_cast<uint8_t *>(p), n);
	situ_view_t v = {};
	if (situ_view_at(&whole, 0, n, &v) != SITU_OK)
		v.limit = 0;
	return v;
}

QByteArray mozlz4_decompress(const QByteArray &file, QString *error) {
	static const char magic[] = "mozLz40";
	const auto *bytes = reinterpret_cast<const uint8_t *>(file.constData());
	quint32 need = 0;
	if (file.size() < SITU_MOZLZ4_HEADER_SIZE_FIXED ||
	    situ_mozlz4_header_required(bytes, SITU_MOZLZ4_HEADER_SIZE_FIXED, &need) != SITU_OK ||
	    memcmp(situ_mozlz4_header_magic_ptr(view_of(bytes, need)), magic, SITU_MOZLZ4_HEADER_MAGIC_COUNT) != 0) {
		if (error)
			*error = "not a mozlz4 file (bad magic)";
		return QByteArray();
	}
	return lz4_block_decompress(file.mid(need), int(situ_mozlz4_header_unpacked_size_get(view_of(bytes, need))), error);
}

QString firefox_profile(const QString &root_in) {
	const QString root = root_in.isEmpty()
	  ? QDir::homePath() + "/.mozilla/firefox"
	  : root_in;
	const QString ini = root + "/profiles.ini";
	if (!QFile::exists(ini))
		return QString();

	QSettings s(ini, QSettings::IniFormat);
	// An [Install...] section with Locked=1 names the profile the running
	// Firefox actually uses, and it wins over Default=1 in a [Profile...]
	// section. Measured: on this machine Default=1 names a stub holding four
	// certificate databases and nothing else -- no session, no history -- while
	// the install-locked entry names the profile with 81 open tabs in it. An
	// importer that trusts Default=1 imports nothing and reports success.
	QString path;
	for (const QString &group : s.childGroups()) {
		if (!group.startsWith("Install"))
			continue;
		s.beginGroup(group);
		const QString def = s.value("Default").toString();
		s.endGroup();
		if (!def.isEmpty()) {
			path = def;
			break;
		}
	}
	if (path.isEmpty()) {
		for (const QString &group : s.childGroups()) {
			if (!group.startsWith("Profile"))
				continue;
			s.beginGroup(group);
			const bool is_default = s.value("Default").toString() == "1";
			const QString p = s.value("Path").toString();
			s.endGroup();
			if (is_default && !p.isEmpty()) {
				path = p;
				break;
			}
		}
	}
	if (path.isEmpty())
		return QString();
	// Paths in profiles.ini are relative unless IsRelative=0 says otherwise;
	// an absolute one starts with a separator either way.
	return path.startsWith('/') ? path : root + "/" + path;
}

QString firefox_session_path(const QString &profile) {
	if (profile.isEmpty())
		return QString();
	// `recovery.jsonlz4` is the live one Firefox rewrites as you browse.
	// `sessionstore.jsonlz4` only exists after a clean shutdown, so preferring
	// it would mean importing a stale set from a browser that is running right
	// now -- which is the common case for someone reaching for this feature.
	const QString recovery = profile + "/sessionstore-backups/recovery.jsonlz4";
	if (QFile::exists(recovery))
		return recovery;
	const QString clean = profile + "/sessionstore.jsonlz4";
	if (QFile::exists(clean))
		return clean;
	return QString();
}

QList<imported_tab> parse_firefox_session(const QByteArray &json, QString *error) {
	QList<imported_tab> out;
	QJsonParseError perr{};
	const QJsonDocument doc = QJsonDocument::fromJson(json, &perr);
	if (doc.isNull() || !doc.isObject()) {
		if (error)
			*error = "session file is not JSON: " + perr.errorString();
		return out;
	}
	const QJsonArray windows = doc.object().value("windows").toArray();
	int window_index = 0;
	for (const QJsonValue &wv : windows) {
		const QJsonObject w = wv.toObject();
		for (const QJsonValue &tv : w.value("tabs").toArray()) {
			const QJsonObject t = tv.toObject();
			const QJsonArray entries = t.value("entries").toArray();
			if (entries.isEmpty())
				continue;
			// `index` is 1-based and points at where in its own history the tab
			// currently is -- not at the end. A tab the user pressed Back on
			// twice would otherwise import as the page they navigated away
			// from, which is not the page they are looking at.
			int idx = t.value("index").toInt(entries.size());
			if (idx < 1 || idx > entries.size())
				idx = entries.size();
			const QJsonObject e = entries.at(idx - 1).toObject();

			imported_tab tab;
			tab.url    = e.value("url").toString();
			tab.title  = e.value("title").toString();
			tab.window = window_index;
			tab.pinned = t.value("pinned").toBool(false);
			// The rest of `entries` is where this tab had been. Kept in the
			// order Firefox wrote it, oldest first, which is the order `index`
			// counts in -- so the current entry keeps its place rather than
			// being hoisted to the front and losing what came before it.
			//
			// The position is counted as the list is built, not searched for
			// afterwards: entries with no url are skipped, so a position in
			// `entries` is not a position in `history`, and matching on the
			// url instead would find the *first* occurrence -- a tab that
			// went A, B, A and is on the second A would report itself as
			// being on the first, two steps of history further back than it
			// really is.
			for (int i = 0; i < entries.size(); ++i) {
				const QJsonObject h = entries.at(i).toObject();
				const QString hu = h.value("url").toString();
				if (hu.isEmpty())
					continue;
				if (i == idx - 1)
					tab.history.index = tab.history.entries.size();
				history_entry he;
				he.url   = hu;
				he.title = h.value("title").toString();
				if (he.title.isEmpty())
					he.title = hu;
				tab.history.entries << he;
			}
			if (tab.url.isEmpty())
				continue;
			// A tab that has never been loaded has no title of its own; its
			// address is a better label than an empty row.
			if (tab.title.isEmpty())
				tab.title = tab.url;
			out << tab;
		}
		++window_index;
	}
	// Deliberately not `_closedTabs`: those are what the user closed, and a
	// feature that resurrects them has answered a question nobody asked.
	if (out.isEmpty() && error)
		*error = "no open tabs found in the session file";
	return out;
}

QList<imported_tab> firefox_tabs(const QString &session_file, QString *error) {
	QFile f(session_file);
	if (!f.open(QIODevice::ReadOnly)) {
		if (error)
			*error = "cannot read " + session_file;
		return {};
	}
	const QByteArray raw = f.readAll();
	f.close();
	const QByteArray json = mozlz4_decompress(raw, error);
	if (json.isEmpty())
		return {};
	return parse_firefox_session(json, error);
}


// --- Chromium -------------------------------------------------------------

namespace {

// From components/sessions/core/command_storage_backend.cc.
constexpr quint32 k_snss_signature = 0x53534E53;   // 'SNSS' little-endian
constexpr qint32 k_version_plain  = 1;
constexpr qint32 k_version_marker = 3;            // what Chromium writes today

// From components/sessions/core/session_service_commands.cc. Only the ones this
// needs: a tab's identity, where it lives, which entry of its history it is on,
// and whether it has gone away.
constexpr quint8 k_cmd_set_tab_window            = 0;
constexpr quint8 k_cmd_set_tab_index_in_window   = 2;
constexpr quint8 k_cmd_update_tab_navigation     = 6;
constexpr quint8 k_cmd_set_selected_nav_index    = 7;
constexpr quint8 k_cmd_tab_closed                = 16;
constexpr quint8 k_cmd_window_closed             = 17;

// What a command of two numbers says, or false where it is cut short.
bool pair_of(const uint8_t *body, quint32 n, qint32 *first, qint32 *second) {
	quint32 need = 0;
	if (situ_snss_pair_required(body, n, &need) != SITU_OK)
		return false;
	const situ_view_t v = view_of(body, need);
	*first = qint32(situ_snss_pair_first_get(v));
	*second = qint32(situ_snss_pair_second_get(v));
	return true;
}

// What closed, tab or window.
bool closed_of(const uint8_t *body, quint32 n, qint32 *id) {
	quint32 need = 0;
	if (situ_snss_closed_required(body, n, &need) != SITU_OK)
		return false;
	*id = qint32(situ_snss_closed_id_get(view_of(body, need)));
	return true;
}

struct navigation {
	qint32  tab = 0;
	qint32  index = 0;
	QString url, title;
};

bool navigation_of(const uint8_t *body, quint32 n, navigation *out) {
	quint32 need = 0;
	if (situ_snss_navigation_required(body, n, &need) != SITU_OK)
		return false;
	const situ_view_t v = view_of(body, need);
	situ_view_t url, title;
	if (situ_snss_navigation_url_view(v, &url) != SITU_OK ||
	    situ_snss_navigation_title_view(v, &title) != SITU_OK)
		return false;
	out->tab = qint32(situ_snss_navigation_tab_get(v));
	out->index = qint32(situ_snss_navigation_index_get(v));
	out->url = QString::fromUtf8(reinterpret_cast<const char *>(situ_pickle_string_data_ptr(url)),
	                             situ_pickle_string_data_len(url));
	// Unit by unit: the file's order and not the machine's.
	const quint32 units = situ_pickle_string16_data_count(title);
	out->title.resize(units);
	for (quint32 i = 0; i < units; ++i)
		out->title[i] = QChar(char16_t(situ_pickle_string16_data_get(title, i)));
	// A byte order mark is no part of a title, and a title that is only one
	// would show as a tab with no name.
	if (out->title.startsWith(QChar(QChar::ByteOrderMark)))
		out->title.remove(0, 1);
	return true;
}

struct replay_tab {
	qint32  window = 0;
	int     index_in_window = -1;
	qint32  selected = -1;
	QHash<qint32, QPair<QString, QString>> navigations;   // index -> (url, title)
	int     first_seen = 0;   // to keep a stable order when nothing else says
};

}  // namespace

QList<imported_tab> replay_snss(const QByteArray &file, QString *error,
                                 int *tab_records_out) {
	if (tab_records_out)
		*tab_records_out = 0;
	auto fail = [&](const QString &why) {
		if (error)
			*error = why;
		return QList<imported_tab>();
	};
	const auto *bytes = reinterpret_cast<const uint8_t *>(file.constData());
	quint32 need = 0;
	// Counted in 32 bits from here on; a session log is a few megabytes.
	if (file.size() > std::numeric_limits<qint32>::max())
		return fail("session file is too large to be one");
	const quint32 total = quint32(file.size());
	if (situ_snss_header_required(bytes, total, &need) != SITU_OK)
		return fail("session file is too short to have a header");
	const situ_view_t header = view_of(bytes, need);
	const qint32 version = qint32(situ_snss_header_version_get(header));
	if (situ_snss_header_signature_get(header) != k_snss_signature)
		return fail("not a Chromium session file (bad signature)");
	// Versions 2 and 4 are the encrypted ones, and there is no key here to read
	// them with. Saying which version was found beats "could not read it": this
	// is internal API and the number is the first thing worth knowing when it
	// stops working.
	if (version != k_version_plain && version != k_version_marker)
		return fail(QString("unsupported Chromium session version %1 "
		                     "(encrypted, or newer than this reader)").arg(version));

	QHash<qint32, replay_tab> tabs;
	QSet<qint32> closed_windows;
	int seen = 0;
	// How many distinct tabs the log ever mentioned, which is **not** the size
	// of `tabs` at the end: a tab that was opened and later closed is removed
	// again, so an empty hash means either that nothing parsed or that the
	// session ended with everything closed. Those are a defect and a fact about
	// the machine, and only this count tells them apart -- see the message at
	// the bottom of this function, which used to get it wrong.
	int tab_records = 0;
	auto tab_entry = [&](qint32 id, bool order) -> replay_tab & {
		if (!tabs.contains(id))
			++tab_records;
		replay_tab &t = tabs[id];
		// Only the commands that say a tab exists set the ordering stamp;
		// an index-in-window record carries its own order and does not.
		if (order && t.first_seen == 0)
			t.first_seen = ++seen;
		return t;
	};
	quint32 pos = need;
	// A truncated tail is normal, not corruption: this file is being written
	// by a running browser and the last record may be half there.
	while (situ_snss_record_required(bytes + pos, total - pos, &need) == SITU_OK) {
		const situ_view_t record = view_of(bytes + pos, need);
		if (situ_snss_record_size_get(record) == 0)
			break;   // not even a command's id
		pos += need;
		const quint8 id = situ_snss_record_id_get(record);
		const uint8_t *body = situ_snss_record_body_ptr(record);
		const quint32 body_size = situ_snss_record_body_len(record);

		switch (id) {
		case k_cmd_update_tab_navigation: {
			navigation n;
			if (!navigation_of(body, body_size, &n) || n.url.isEmpty())
				break;
			replay_tab &t = tab_entry(n.tab, true);
			// Last writer wins: a tab that navigated twice at the same index
			// has been rewritten, and the later record is where it is now.
			t.navigations.insert(n.index, { n.url, n.title });
			break;
		}
		case k_cmd_set_selected_nav_index: {
			qint32 tab = 0, index = 0;
			if (!pair_of(body, body_size, &tab, &index))
				break;
			replay_tab &t = tab_entry(tab, true);
			t.selected = index;
			break;
		}
		case k_cmd_set_tab_window: {
			qint32 window = 0, tab = 0;
			if (!pair_of(body, body_size, &window, &tab))
				break;
			replay_tab &t = tab_entry(tab, true);
			t.window = window;
			break;
		}
		case k_cmd_set_tab_index_in_window: {
			qint32 tab = 0, index = 0;
			if (!pair_of(body, body_size, &tab, &index))
				break;
			tab_entry(tab, false).index_in_window = index;
			break;
		}
		case k_cmd_tab_closed: {
			qint32 tab = 0;
			if (closed_of(body, body_size, &tab))
				tabs.remove(tab);
			break;
		}
		case k_cmd_window_closed: {
			qint32 window = 0;
			if (closed_of(body, body_size, &window))
				closed_windows.insert(window);
			break;
		}
		default:
			break;   // everything else is state this does not need
		}
	}

	// What survived, in the order the browser would show it.
	QList<QPair<QPair<qint32, int>, imported_tab>> ordered;
	for (auto it = tabs.constBegin(); it != tabs.constEnd(); ++it) {
		const replay_tab &t = it.value();
		if (closed_windows.contains(t.window))
			continue;
		if (t.navigations.isEmpty())
			continue;
		// The entry the tab is actually on. Falling back to the highest index
		// rather than the first: a tab whose selected index was never recorded
		// is one that has not navigated since the log began, and its latest
		// entry is the better guess at what is on screen.
		qint32 idx = t.selected;
		if (!t.navigations.contains(idx)) {
			idx = -1;
			for (auto n = t.navigations.constBegin(); n != t.navigations.constEnd(); ++n)
				idx = qMax(idx, n.key());
		}
		const auto nav = t.navigations.value(idx);
		imported_tab tab;
		tab.url    = nav.first;
		tab.title  = nav.second.isEmpty() ? nav.first : nav.second;
		tab.window = int(t.window);
		// The map is already the tab's whole history; it is keyed by Chromium's
		// navigation index, which a QHash does not keep in order, so the keys
		// are sorted before the list is built. Out of order this would read as
		// a tab that had visited its own past at random.
		QList<qint32> keys = t.navigations.keys();
		std::sort(keys.begin(), keys.end());
		for (qint32 k : keys) {
			const auto n = t.navigations.value(k);
			if (n.first.isEmpty())
				continue;
			history_entry he;
			he.url   = n.first;
			he.title = n.second.isEmpty() ? n.first : n.second;
			tab.history.entries << he;
			if (k == idx)
				tab.history.index = int(tab.history.entries.size()) - 1;
		}
		if (tab.url.isEmpty())
			continue;
		ordered << qMakePair(qMakePair(t.window,
		  t.index_in_window >= 0 ? t.index_in_window : t.first_seen), tab);
	}
	std::sort(ordered.begin(), ordered.end(),
	          [](const auto &a, const auto &b) { return a.first < b.first; });

	QList<imported_tab> out;
	for (const auto &o : ordered)
		out << o.second;
	if (tab_records_out)
		*tab_records_out = tab_records;
	// **Say which of the three empties this is**, because they mean opposite
	// things: a reader that got nothing out of the file is a defect, and a
	// session the browser left with nothing open is a fact about the machine.
	//
	// **The first version of this used `tabs.isEmpty()` as the discriminator
	// and that is wrong, which cost a whole wrong diagnosis.** `tabs` is not
	// a tally of what was parsed -- `k_cmd_tab_closed` *removes* from it -- so
	// a session whose tabs were every one closed empties the hash by the same
	// route a reader that parsed nothing does, and got told it had parsed
	// nothing. On the machine this was found on that produced "no tab records"
	// for a 218 KB file holding 9 window assignments, 41 navigations and 7
	// closes, and the conclusion drawn from it was that Chromium had moved the
	// navigation records out of `Session_*` into the 93 MB `Tabs_*` store.
	// It has not: those records are still here, still id 6, still parsed. The
	// seven tabs were closed by hand between 23:02:33 and 23:03:54, each close
	// carrying a `close_time` that decodes to that minute, and the browser
	// stopped writing 0.6 s after the last one.
	//
	// So count the tabs the log *mentioned*, which no removal touches. Empty
	// with a zero count is the defect; empty with a count is the browser.
	if (out.isEmpty() && error) {
		if (tab_records == 0)
			*error = QStringLiteral("no tab records in the Chromium session");
		else if (tabs.isEmpty())
			*error = QStringLiteral("no open tabs in the Chromium session "
			                         "(%1 tab record(s), every one closed "
			                         "before the session ended)")
			             .arg(tab_records);
		else
			*error = QStringLiteral("no open tabs in the Chromium session "
			                         "(%1 tab record(s), none still open)")
			             .arg(tabs.size());
	}
	return out;
}

QString chromium_profile(const QString &root_in) {
	// Chromium and Chrome keep the same layout in different directories, and a
	// machine may have either, both, or neither.
	const QStringList roots = root_in.isEmpty()
	  ? QStringList{ QDir::homePath() + "/.config/chromium",
		                QDir::homePath() + "/.config/google-chrome" }
	  : QStringList{ root_in };
	for (const QString &root : roots) {
		const QString def = root + "/Default";
		if (QFile::exists(def + "/Preferences") || QDir(def + "/Sessions").exists())
			return def;
	}
	return QString();
}

QString chromium_session_path(const QString &profile) {
	if (profile.isEmpty())
		return QString();
	QDir dir(profile + "/Sessions");
	if (!dir.exists())
		return QString();
	// The newest `Session_*`. Chromium keeps more than one and the number in
	// the name is a timestamp, but sorting by mtime asks the question directly
	// rather than depending on how that number is formed.
	QFileInfoList files = dir.entryInfoList({ "Session_*" }, QDir::Files, QDir::Time);
	return files.isEmpty() ? QString() : files.first().absoluteFilePath();
}

QList<imported_tab> chromium_tabs(const QString &session_file, QString *error,
                                   int *tab_records) {
	QFile f(session_file);
	if (!f.open(QIODevice::ReadOnly)) {
		if (error)
			*error = "cannot read " + session_file;
		return {};
	}
	const QByteArray raw = f.readAll();
	f.close();
	return replay_snss(raw, error, tab_records);
}

}  // namespace session_import
