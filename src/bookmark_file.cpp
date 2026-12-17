#include "bookmark_file.h"

#include "node.h"

#include <QHash>
#include <QSet>
#include <QUrl>

namespace bookmark_file {

namespace {

// `&amp;` and the rest. The format's writers use the five of XML and numbers;
// anything else is left as it was written rather than guessed at.
QString decoded(const QString &text) {
	if (!text.contains(QLatin1Char('&')))
		return text;
	static const QHash<QString, char32_t> named = {
		{ "amp", U'&' }, { "lt", U'<' }, { "gt", U'>' }, { "quot", U'"' },
		{ "apos", U'\'' }, { "nbsp", U' ' },
	};
	QString out;
	out.reserve(text.size());
	for (qsizetype i = 0; i < text.size(); ++i) {
		if (text[i] != QLatin1Char('&')) {
			out += text[i];
			continue;
		}
		const qsizetype end = text.indexOf(QLatin1Char(';'), i);
		// The longest is a number past Unicode's last; a lone `&` in an address
		// must not send this looking through the rest of the file.
		if (end < 0 || end - i > 10) {
			out += text[i];
			continue;
		}
		const QString word = text.mid(i + 1, end - i - 1);
		char32_t      c    = named.value(word, 0);
		if (!c && word.startsWith(QLatin1Char('#'))) {
			const bool hex = word.mid(1, 1).compare(QLatin1String("x"), Qt::CaseInsensitive) == 0;
			const uint n   = word.mid(hex ? 2 : 1).toUInt(nullptr, hex ? 16 : 10);
			if (n >= 0x20 && n <= 0x10ffff && !(n >= 0xd800 && n < 0xe000))
				c = n;
		}
		if (!c) {
			out += text[i];
			continue;
		}
		out += QString::fromUcs4(&c, 1);
		i = end;
	}
	return out;
}

QString encoded(const QString &text) {
	return text.toHtmlEscaped().replace(QLatin1Char('\''), QLatin1String("&#39;"));
}

struct tag {
	QString                 name;         // upper case, with its `/` if it closes
	QHash<QString, QString> attributes;   // by upper case name
};

// The tag at `*at`, which is past its `<`; leaves `*at` past its `>`. A quoted
// value may hold a `>`, and an address often does.
tag read_tag(const QString &s, qsizetype *at) {
	tag             t;
	qsizetype       i = *at;
	const qsizetype n = s.size();
	while (i < n && s[i] != QLatin1Char('>') && !s[i].isSpace())
		t.name += s[i++].toUpper();
	while (i < n && s[i] != QLatin1Char('>')) {
		if (s[i].isSpace()) {
			++i;
			continue;
		}
		const qsizetype from = i;
		while (i < n && s[i] != QLatin1Char('=') && s[i] != QLatin1Char('>') && !s[i].isSpace())
			++i;
		const QString key = s.mid(from, i - from).toUpper();
		if (i >= n || s[i] != QLatin1Char('=')) {
			t.attributes.insert(key, QString());
			continue;
		}
		++i;
		QString value;
		if (i < n && (s[i] == QLatin1Char('"') || s[i] == QLatin1Char('\''))) {
			const qsizetype end = s.indexOf(s[i], i + 1);
			value = s.mid(i + 1, (end < 0 ? n : end) - i - 1);
			i     = end < 0 ? n : end + 1;
		} else {
			const qsizetype start = i;
			while (i < n && s[i] != QLatin1Char('>') && !s[i].isSpace())
				++i;
			value = s.mid(start, i - start);
		}
		t.attributes.insert(key, value);
	}
	*at = i < n ? i + 1 : n;
	return t;
}

QDateTime when(const tag &t, const QDateTime &otherwise) {
	// Seconds, and from some writers microseconds.
	qint64 at = t.attributes.value(QStringLiteral("ADD_DATE")).toLongLong();
	while (at > 99999999999LL)
		at /= 1000;
	return at > 0 ? QDateTime::fromSecsSinceEpoch(at) : otherwise;
}

// What a person can open again as a page. A `javascript:` bookmark is a script
// that would run in whatever page is in front, `place:` is a query of
// Firefox's own database, and `chrome:` is another browser's own pages.
bool is_page(const QUrl &url) {
	static const QSet<QString> kept = { "http", "https", "file", "ftp", "magnet" };
	return url.isValid() && kept.contains(url.scheme().toLower());
}

node *child_of(node *parent, node_type type, const QDateTime &created) {
	node *n      = new node;
	n->type      = type;
	n->parent    = parent;
	n->order     = int(parent->children.size());
	n->created   = created;
	n->last_seen = created;
	parent->children << n;
	return n;
}

void indent(QByteArray *out, int depth) {
	out->append(QByteArray(depth * 4, ' '));
}

void write_under(const node *parent, int depth, QByteArray *out, int *count);

void write_one(const node *n, int depth, QByteArray *out, int *count) {
	indent(out, depth);
	out->append("<DT><A HREF=\"" + encoded(n->url).toUtf8() + "\" ADD_DATE=\"" +
	            QByteArray::number(n->created.isValid() ? n->created.toSecsSinceEpoch() : 0) + '"');
	if (!n->tags.isEmpty())
		out->append(" TAGS=\"" + encoded(n->tags.join(QLatin1Char(','))).toUtf8() + '"');
	out->append('>' + encoded(n->title.isEmpty() ? n->url : n->title).toUtf8() + "</A>\n");
	++*count;
}

void write_under(const node *parent, int depth, QByteArray *out, int *count) {
	for (const node *n : parent->children) {
		if (!n->mirror.isEmpty())
			continue;
		if (!n->is_folder() && n->children.isEmpty()) {
			if (!n->url.isEmpty())
				write_one(n, depth, out, count);
			continue;
		}
		indent(out, depth);
		out->append("<DT><H3 ADD_DATE=\"" +
		            QByteArray::number(n->created.isValid() ? n->created.toSecsSinceEpoch() : 0) +
		            "\">" + encoded(n->title).toUtf8() + "</H3>\n");
		indent(out, depth);
		out->append("<DL><p>\n");
		if (!n->is_folder() && !n->url.isEmpty())
			write_one(n, depth + 1, out, count);
		write_under(n, depth + 1, out, count);
		indent(out, depth);
		out->append("</DL><p>\n");
	}
}

}  // namespace

result read(const QByteArray &html, const QString &title) {
	result out;
	// Firefox and Chromium write this first line and refuse a file without it.
	// Others leave it out, so what is asked for is the list itself.
	if (!html.contains("<DL") && !html.contains("<dl")) {
		out.error = QStringLiteral("That is not a bookmarks file: it has no list in it.");
		return out;
	}
	const QString   s   = QString::fromUtf8(html);
	const QDateTime now = QDateTime::currentDateTime();

	out.top            = new node;
	out.top->type      = node_type::folder;
	out.top->title     = title;
	out.top->created   = now;
	out.top->last_seen = now;

	// One entry for each list open, whose folder takes what comes next. A list
	// with no heading before it, as the outermost has none, goes on filling the
	// folder it is in. Kept here rather than by recursion: the file says how
	// deep it goes.
	QList<node *> open{ out.top };
	int           depth   = 0;
	node         *heading = nullptr;   // a folder whose list has not begun
	QHash<node *, int> depth_of{ { out.top, 0 } };

	qsizetype at = 0;
	while ((at = s.indexOf(QLatin1Char('<'), at)) >= 0) {
		++at;
		if (s.mid(at, 3) == QLatin1String("!--")) {
			const qsizetype end = s.indexOf(QLatin1String("-->"), at);
			at = end < 0 ? s.size() : end + 3;
			continue;
		}
		const tag t = read_tag(s, &at);
		// What a heading or an address is called: as far as the tag that ends it.
		const auto text_to = [&s, &at](const QString &closing) {
			qsizetype end = s.indexOf(closing, at, Qt::CaseInsensitive);
			if (end < 0)
				end = s.size();
			const QString said = decoded(s.mid(at, end - at)).simplified();
			at = end;
			return said;
		};
		if (t.name == QLatin1String("DL")) {
			open << (heading ? heading : open.last());
			heading = nullptr;
		} else if (t.name == QLatin1String("/DL")) {
			if (open.size() > 1)
				open.removeLast();
			heading = nullptr;
		} else if (t.name == QLatin1String("H3")) {
			const QString name = text_to(QStringLiteral("</H3"));
			node *in = open.last();
			depth    = depth_of.value(in) + 1;
			// Past the tree's own limit its folders are not made, and what is in
			// them goes in the last one that was: nesting is lost and no address.
			if (depth >= tree_limits::max_depth - 1) {
				heading = in;
				continue;
			}
			heading        = child_of(in, node_type::folder, when(t, now));
			heading->title = name.isEmpty() ? QStringLiteral("Folder") : name;
			depth_of.insert(heading, depth);
			++out.folders;
		} else if (t.name == QLatin1String("A")) {
			const QString name = text_to(QStringLiteral("</A"));
			const QUrl    url(decoded(t.attributes.value(QStringLiteral("HREF"))).trimmed());
			if (!is_page(url)) {
				++out.left_out;
				continue;
			}
			node *n  = child_of(open.last(), node_type::unopened_tab, when(t, now));
			n->url   = url.toString(QUrl::FullyEncoded);
			n->title = name.isEmpty() ? url.toDisplayString() : name;
			const QString tags = decoded(t.attributes.value(QStringLiteral("TAGS")));
			for (const QString &one : tags.split(QLatin1Char(','), Qt::SkipEmptyParts))
				if (!one.trimmed().isEmpty())
					n->tags << one.trimmed();
			++out.tabs;
		}
	}
	if (out.tabs == 0) {
		delete out.top;
		out.top   = nullptr;
		out.error = out.left_out
		  ? QStringLiteral("Nothing in that file is the address of a page.")
		  : QStringLiteral("That file has no bookmarks in it.");
	}
	return out;
}

QByteArray write(const node *root, int *count) {
	int        written = 0;
	QByteArray out =
	  "<!DOCTYPE NETSCAPE-Bookmark-file-1>\n"
	  "<META HTTP-EQUIV=\"Content-Type\" CONTENT=\"text/html; charset=UTF-8\">\n"
	  "<TITLE>Bookmarks</TITLE>\n"
	  "<H1>Bookmarks</H1>\n"
	  "<DL><p>\n";
	if (root)
		write_under(root, 1, &out, &written);
	out += "</DL><p>\n";
	if (count)
		*count = written;
	return out;
}

}  // namespace bookmark_file
