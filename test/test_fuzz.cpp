// The parsers that read what the network sends, fed mutated input.
//
// Filter lists arrive from subscriptions, manifests and pages from any site,
// and each is read by a parser written here: a crash in one is a crash on a
// page somebody else wrote, and a regular expression that backtracks without
// bound is a page that hangs the browser. Neither shows in a suite of
// well-formed fixtures, which is all this tree had.
//
// **Deterministic, so a failure is a reproduction**: one fixed seed, and the
// iteration that failed is printed with its input. Mutations are the cheap
// ones that find parser faults -- truncation, a byte flipped, a span
// repeated or deleted, a token from the parser's own grammar spliced in.
// What is checked is that every input returns, under ASan and UBSan when the
// suite is built with `make test-sanitize`, and that none takes more than
// 200 ms, which no input of this size should.
//
//     HYDRA_FUZZ_SECONDS=60    run each parser that long instead of a moment
//     HYDRA_FUZZ_CORPUS=dir    add every file in dir as a seed, split into
//                              lines for the line parsers
#include "agent_fetch.h"
#include "dash_manifest.h"
#include "filter_list.h"
#include "filter_subscription.h"
#include "hls_playlist.h"
#include "media_evidence.h"
#include "media_sheet.h"
#include "network_rules.h"
#include "node.h"
#include "procedural_cosmetic.h"
#include "reader_extract.h"
#include "scriptlets.h"
#include "session_import.h"
#include "tab_tree_model.h"
#include "tree_invariants.h"
#include "tree_serializer.h"
#include "ytdlp_resolver.h"
#include "feed_app.h"
#include "messenger_app.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QTemporaryDir>
#if defined(__SANITIZE_ADDRESS__)
#include <sanitizer/common_interface_defs.h>
#endif
#include <QRandomGenerator>
#include <QUrl>
#include <cstdio>
#include <cstring>
#include <functional>
#include <lz4.h>

static int g_pass = 0, g_fail = 0;

// **What a selector the check accepts becomes on the page** (#style-rules):
// the cosmetic page script's own split, in C++ -- `base{declarations}` for a
// restyling rule, `selector{display:none !important}` otherwise. Whatever
// the input, the result must be exactly one rule that loads nothing; one
// that is not is counted, and the first kept to print.
static int g_style_broken = 0, g_style_accepted = 0;
static QByteArray g_style_first;
static void style_property(const QByteArray &b) {
	const QString sel = QString::fromUtf8(b).trimmed();
	if (!filter_list::why_selector_unsafe(sel).isEmpty())
		return;
	++g_style_accepted;
	const int at = sel.lastIndexOf(QLatin1String(":style("));
	const bool restyles = at > 0 && sel.endsWith(QLatin1Char(')'));
	// Only declarations load; `url(` in a selector is a selector the engine
	// refuses, and fetches nothing.
	const QString declarations = restyles ? sel.mid(at + 7, sel.size() - at - 8) : QString();
	const QString rule = restyles ? sel.left(at) + '{' + declarations + '}'
	                              : sel + QLatin1String("{display:none !important}");
	const bool one = rule.count('{') == 1 && rule.count('}') == 1 && rule.endsWith('}');
	const bool loads = declarations.contains(QLatin1String("url("), Qt::CaseInsensitive) ||
	                   rule.contains(QLatin1String("@")) || rule.contains(QLatin1String("/*")) ||
	                   rule.contains(QLatin1Char('\\'));
	if (!one || loads) {
		if (!g_style_broken)
			g_style_first = b;
		++g_style_broken;
	}
}
static void check(bool ok, const QString &w) {
	if (ok) { ++g_pass; std::printf("  ok    %s\n", qPrintable(w)); }
	else    { ++g_fail; std::printf("  FAIL  %s\n", qPrintable(w)); }
}
static void section(const char *n) { std::printf("\n== %s ==\n", n); }

namespace {

// The input being run, and where to put it if the run dies on it.
const QByteArray *g_current = nullptr;
QByteArray g_last_path;

void write_current() {
	if (!g_current || g_last_path.isEmpty())
		return;
	if (FILE *f = std::fopen(g_last_path.constData(), "wb")) {
		std::fwrite(g_current->constData(), 1, size_t(g_current->size()), f);
		std::fclose(f);
	}
}

QByteArray mutate(QByteArray s, QRandomGenerator &rng, const QList<QByteArray> &tokens) {
	const int steps = 1 + int(rng.bounded(4));
	for (int i = 0; i < steps; ++i) {
		const int n = s.size();
		const int at = n ? int(rng.bounded(n + 1)) : 0;
		switch (rng.bounded(7)) {
			case 0:  // truncate
				s.truncate(at);
				break;
			case 1:  // flip a byte
				if (n) s[int(rng.bounded(n))] = char(rng.bounded(256));
				break;
			case 2:  // delete a span
				if (n) s.remove(at, int(rng.bounded(qMax(1, n - at) + 1)));
				break;
			case 3: {  // repeat a span, up to a few times
				if (!n) break;
				const int len = 1 + int(rng.bounded(qMin(64, n)));
				const int from = int(rng.bounded(qMax(1, n - len + 1)));
				const QByteArray span = s.mid(from, len);
				s.insert(at, span.repeated(1 + int(rng.bounded(8))));
				break;
			}
			case 4:  // a token of the grammar
				if (!tokens.isEmpty())
					s.insert(at, tokens[int(rng.bounded(tokens.size()))]);
				break;
			case 5:  // a long run of one character: backtracking's favourite
				s.insert(at, QByteArray(int(rng.bounded(2000)), "(*\\[a,.|/^$"[rng.bounded(11)]));
				break;
			default:  // a byte inserted
				s.insert(at, char(rng.bounded(256)));
				break;
		}
		if (s.size() > 200000)
			s.truncate(200000);
	}
	return s;
}

struct target {
	const char *name;
	QList<QByteArray> seeds;
	QList<QByteArray> tokens;
	std::function<void(const QByteArray &)> run;
	bool lines = true;   // corpus files are split into lines for this one
};

QByteArray le32(qint32 v) {
	QByteArray b(4, 0);
	std::memcpy(b.data(), &v, 4);
	return b;
}

// A block liblz4 compressed, behind the size the reader is told to expect.
QByteArray lz4_seed(const QByteArray &raw) {
	QByteArray out(LZ4_compressBound(int(raw.size())), 0);
	const int n = LZ4_compress_default(raw.constData(), out.data(), int(raw.size()), int(out.size()));
	return le32(qint32(raw.size())) + out.left(qMax(0, n));
}

// Chromium's session log, built the way `test_session` builds it.
QByteArray snss_seed() {
	auto cmd = [](quint8 id, const QByteArray &payload) {
		QByteArray out;
		const quint16 size = quint16(payload.size() + 1);
		out.append(char(size & 0xff)).append(char(size >> 8)).append(char(id));
		return out + payload;
	};
	auto nav = [&](qint32 tab, qint32 index, const QByteArray &url) {
		QByteArray inner = le32(tab) + le32(index) + le32(qint32(url.size())) + url;
		inner += QByteArray((4 - url.size() % 4) % 4, '\0');
		inner += le32(1) + QByteArray("T\0", 2) + QByteArray(2, '\0');
		return cmd(6, le32(qint32(inner.size())) + inner);
	};
	QByteArray f = QByteArray::fromHex("534e535303000000");
	f += cmd(0, le32(10) + le32(1));
	f += nav(1, 0, "https://one.test/a");
	f += nav(1, 1, "https://one.test/b");
	f += cmd(7, le32(1) + le32(1));
	f += cmd(0, le32(10) + le32(2));
	f += nav(2, 0, "https://two.test/");
	f += cmd(7, le32(2) + le32(0));
	return f;
}

}  // namespace

int main(int argc, char **argv) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	QCoreApplication app(argc, argv);
	const int seconds = qEnvironmentVariableIsSet("HYDRA_FUZZ_SECONDS")
	                      ? qMax(1, qEnvironmentVariableIntValue("HYDRA_FUZZ_SECONDS")) : 0;
	const int iterations = seconds ? INT_MAX : 400;
	const QString corpus = qEnvironmentVariable("HYDRA_FUZZ_CORPUS");
	// **The input that crashed, kept**, in the file HYDRA_FUZZ_LAST names.
	// A sanitizer aborts the process, so nothing after the call runs; its
	// death callback does, and writes the input in hand. Writing every input
	// first was tried and slowed the run until an intermittent media_sheet
	// SEGV stopped coming at all (2026-12-07).
	g_last_path = qEnvironmentVariable("HYDRA_FUZZ_LAST").toLocal8Bit();
#if defined(__SANITIZE_ADDRESS__)
	__sanitizer_set_death_callback(write_current);
#endif

	const QUrl base("https://cdn.example/v/master.m3u8");
	// **Two decoders, one answer.** Where liblz4 and the hand-written decoder
	// both accept a block, they must agree on every byte; a crash is not the
	// only way for a decompressor to be wrong.
	int lz4_disagreements = 0, lz4_both = 0;
	QByteArray lz4_disagreed;
	const QByteArray session_json =
	  "{\"windows\":[{\"selected\":1,\"tabs\":[{\"index\":2,\"entries\":["
	  "{\"url\":\"https://a.test/1\",\"title\":\"One\"},"
	  "{\"url\":\"https://a.test/2\",\"title\":\"Two\"}]},"
	  "{\"index\":1,\"entries\":[{\"url\":\"about:blank\"}]}]}]}";
	// **The tree file round trip.** It is the one file a person is invited to
	// edit by hand and the one every start reads, so whatever loads must be a
	// legal tree, and saving it and loading that back must change nothing: a
	// second save that differs from the first is a tree that drifts each time
	// the browser starts.
	QTemporaryDir tree_dir;
	int tree_loaded = 0, tree_broken = 0;
	QByteArray tree_first_broken;
	QString tree_first_why;
	const auto tree_round_trip = [&](const QByteArray &b) {
		const QString in = tree_dir.filePath("in.txt");
		const QString once = tree_dir.filePath("once.txt");
		const QString twice = tree_dir.filePath("twice.txt");
		{
			QFile f(in);
			if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
				return;
			f.write(b);
		}
		tab_tree_model first;
		if (!first.load(in))
			return;
		++tree_loaded;
		QString why;
		const tree_invariants::report r1 = tree_invariants::check(first.root());
		if (!r1.ok || first.last_violations() != 0)
			why = "the loaded tree breaks an invariant: " + r1.summary();
		else if (!first.save(once))
			why = "it does not save";
		else {
			tab_tree_model second;
			if (!second.load(once))
				why = "what it saved does not load";
			else {
				const tree_invariants::report r2 = tree_invariants::check(second.root());
				if (r2.nodes != r1.nodes)
					why = QString("%1 nodes became %2").arg(r1.nodes).arg(r2.nodes);
				else if (second.last_unparsed() || second.last_flattened() ||
				         second.last_reminted())
					why = QString("the saved file reads back with %1 unparsed, %2 "
					              "flattened, %3 reminted")
					        .arg(second.last_unparsed()).arg(second.last_flattened())
					        .arg(second.last_reminted());
				else if (!second.save(twice))
					why = "the second save failed";
				else {
					QFile a(once), c(twice);
					a.open(QIODevice::ReadOnly);
					c.open(QIODevice::ReadOnly);
					if (a.readAll() != c.readAll())
						why = "the second save differs from the first";
				}
			}
		}
		if (!why.isEmpty() && tree_broken++ == 0) {
			tree_first_broken = b;
			tree_first_why = why;
		}
	};
	QList<target> targets = {
		{ "the tree file: load, save, load",
			{ "- [f0] folder | Work\n"
				"  - [a2] open | Jira board | https://jira.example.com/board | created=2026-01-01T00:00:00 | seen=2026-01-02T00:00:00\n"
				"  - [a4] unopened | Recipe | https://cook.example.com/stew\n"
				"- [a5] open | Two | https://two.example/ | tags=a,b\n" },
			{ "- [", "] ", "folder", "open", "unopened", "suspended", " | ", "  ", "\t",
				"created=", "seen=", "tags=", "locked", "=", "https://", "\n", "[a2]", "[f0]",
				"\\", "|", "\r\n" },
			tree_round_trip, false },
		// What a site says about a video reaches these unchecked: its description
		// and comments are anybody's text, and a mix's files are written from it.
		{ "media_evidence: lines of a description",
			{ "0:00 One - First\n1:02:03.250 Two - Second\n[12:30.5] Three\n",
				"1. One - First\n2. Two - Second\n3. Three - Third\n" },
			{ ":", ".", "[", "]", "(", ")", " - ", " \xe2\x80\x93 ", "://", "www.", "\n", "59",
				"1:", "00:00:00.000" },
			[](const QByteArray &b) {
				const QString text = QString::fromUtf8(b);
				media_evidence::timestamped_runs(text);
				media_evidence::untimed_runs(text);
			},
			false },
		{ "media_sheet: from yt-dlp's answer to the files",
			{ "{\"id\":\"a\",\"title\":\"T\",\"duration\":300,\"description\":"
				"\"0:00 One - First\\n1:00 Two\\n2:00.5 Three\\n\","
				"\"chapters\":[{\"start_time\":0,\"title\":\"x\"}],"
				"\"comments\":[{\"text\":\"A - B\\nC - D\\nE - F\",\"parent\":\"root\"}]}" },
			{ "\"", "\\n", "null", "1e308", "-1", "[", "{", "chapters", "duration", "start_time" },
			[](const QByteArray &b) {
				const media_evidence ev = media_evidence::from_json(b);
				const QString source = ev.tracklists.isEmpty() ? QString()
				                                               : ev.tracklists.first().source;
				const media_sheet s = media_sheet::from_evidence(ev, source, "a", "t",
				                                                 QUrl(), ev.description);
				s.text();
				s.m3u("f.webm");
				s.cue("f.webm");
				media_sheet::from_json(s.to_json()).summary();
				media_sheet::from_json(QString::fromUtf8(b)).text();
			},
			false },
		{ "filter_subscription::read",
			{ "! Title: x\n||ads.example^\nexample.com##.ad\n@@||good.example^$document\n"
				"example.com##+js(set-constant, a.b, false)\n"
				"example.com##div:has-text(/promo/i):upward(2)\n"
				"/banner[0-9]+/$image,domain=a.example|~b.a.example\n" },
			{ "##", "#@#", "#?#", "##+js(", "$", ",", "|", "||", "^", "~", "/", "\\", ":has(",
				":has-text(/", ":upward(", ":matches-css(", ":xpath(", "redirect=", "removeparam=",
				"domain=", "denyallow=", "to=", "csp=", "important", "badfilter", "@@", "\n", "!" },
			[](const QByteArray &b) { filter_subscription::read(QString::fromUtf8(b), 0, true); },
			false },
		{ "filter_subscription::classify",
			{ "||ads.example^$script,third-party", "example.com##.ad > div:nth-child(2)",
				"example.com##+js(json-prune, adPlacements playerAds)",
				"example.com##p:has-text(/^Sponsored$/):upward(div)",
				"/^https?:\\/\\/[a-z]+\\.example\\/ad/$xhr,to=example.com",
				"||x.example^$removeparam=/^utm_/", "@@||y.example^$generichide" },
			{ "##", "#?#", "+js(", "$", ",", "|", "^", "~", "/", "(", ")", "[", "]", "{", "}",
				":has-text(", ":upward(", ":remove()", ":style(", "redirect-rule=", "removeparam=",
				"domain=", "to=", "permissions=", "header=" },
			[](const QByteArray &b) {
				filter_rule r; QString why; scriptlet_call c; network_rule o; QString cancels;
				filter_subscription::classify(QString::fromUtf8(b), &r, &why, &c, &o, &cancels);
			} },
		{ "filter_list::parse_rule",
			{ "||ads.example^", "|https://a.example/x|", "example.com,~b.example##.ad",
				"/ads?\\d+/" },
			{ "|", "||", "^", "*", "##", "#@#", "~", ",", "/", "\\" },
			[](const QByteArray &b) { filter_rule r; filter_list::parse_rule(QString::fromUtf8(b), &r); } },
		{ "parse_network_rule",
			{ "||ads.example^$script,redirect=noopjs,domain=a.example",
				"/\\/ad[sv]\\//$image,important", "||t.example^$removeparam=/^(utm_|fbclid)/",
				"*$script,denyallow=x.example|y.example,domain=z.example" },
			{ "$", ",", "=", "|", "~", "/", "\\", "^", "*", "(", ")", "[", "]", "{2,}", "?", "+" },
			[](const QByteArray &b) {
				network_rule r; QString why, target;
				parse_network_rule(QString::fromUtf8(b), &r, &why, &target);
			} },
		{ "filter_list::why_selector_unsafe, :style() and all",
			{ "body,html:style(overflow: auto !important; height: auto !important)",
				"div.wall:style(display: none !important)", "a[href^=\"x\"]:not(.b)",
				"div:style(width: calc(100% - 2px))" },
			{ ":style(", ")", "(", ";", ":", "{", "}", "@import ", "url(", "URL(", "/*", "*/",
				"\\", "image-set(", "attr(", "!important", ",", "\"", "'", "<", ">" },
			style_property },
		{ "procedural_cosmetic::parse",
			{ "div:has-text(/promo/i)", "article:has(> .label:has-text(Ad)):upward(3)",
				"p:matches-css(position: fixed):remove()", "div:xpath(//div[@id=\"a\"])",
				".x:min-text-length(200):watch-attr(class)" },
			{ ":has(", ":has-text(", ":upward(", ":matches-css(", ":matches-attr(", ":xpath(",
				":remove()", ":style(", ":not(", ")", "(", "/", "\\", "[", "]", ">", "+", "~" },
			[](const QByteArray &b) {
				procedural_cosmetic::rule r; QString why;
				procedural_cosmetic::parse(QString::fromUtf8(b), &r, &why);
			} },
		{ "scriptlets::parse_call",
			{ "set-constant, a.b.c, false", "json-prune, adPlacements playerAds, , propsToMatch, x",
				"trusted-edit-inbound-object, JSON.stringify, 0, [?.a][?.b*=\"c\"]+={\"d\":1}",
				"xml-prune, 'xpath(//*[name()=\"Period\"][contains(@id\\,\"-ad-\")])', , /xp/",
				"m3u-prune, /#EXT-X-DISCONTINUITY\\n#EXTINF[^\\n]*\\n/gm, .m3u8",
				// Past the 32 argument flags an int holds: shifted by 32 and
				// undefined, until it was found by this harness under UBSan.
				"remove-node-text, script, /x/, a, b, c, d, e, f, g, h, i, j, k, l, m, n, o, "
				"p, q, r, s, t, u, v, w, x, y, z, 1, 2, 3, 4, 5, 6, 7, 8, 9" },
			{ ",", "'", "\"", "\\", "/", "(", ")", "[", "]", "{", "}", "?.", "*=", "+=", "xpath(" },
			[](const QByteArray &b) {
				scriptlet_call c; QString why;
				scriptlets::parse_call(QString::fromUtf8(b), &c, &why);
			} },
		{ "hls::parse",
			{ "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=800000,RESOLUTION=640x360,CODECS=\"avc1.4d401e\"\n"
				"low/index.m3u8\n#EXT-X-STREAM-INF:BANDWIDTH=2000000\nhigh/index.m3u8\n",
				"#EXTM3U\n#EXT-X-TARGETDURATION:10\n#EXT-X-MEDIA-SEQUENCE:7\n"
				"#EXT-X-KEY:METHOD=AES-128,URI=\"key.bin\",IV=0x00000000000000000000000000000001\n"
				"#EXTINF:9.97,\nseg7.ts\n#EXT-X-BYTERANGE:1000@200\n#EXTINF:10,\nseg8.ts\n#EXT-X-ENDLIST\n" },
			{ "9223372036854775807", "4611686018427387904", "-9223372036854775808",
			  "#EXTINF:", "#EXT-X-STREAM-INF:", "#EXT-X-KEY:", "#EXT-X-MAP:", "#EXT-X-BYTERANGE:",
				"METHOD=", "URI=\"", "\"", ",", "@", "\n", "BANDWIDTH=", "-1", "999999999999999" },
			[base](const QByteArray &b) { hls::parse(b, base); }, false },
		{ "dash::parse",
			{ "<?xml version=\"1.0\"?><MPD xmlns=\"urn:mpeg:dash:schema:mpd:2011\" "
				"mediaPresentationDuration=\"PT1M\"><Period><AdaptationSet mimeType=\"video/mp4\">"
				"<Representation id=\"v1\" bandwidth=\"800000\" width=\"640\" height=\"360\">"
				"<BaseURL>v1/</BaseURL><SegmentTemplate media=\"$RepresentationID$/$Number%05d$.m4s\" "
				"initialization=\"$RepresentationID$/init.mp4\" duration=\"4\" timescale=\"1\" "
				"startNumber=\"1\"/></Representation></AdaptationSet></Period></MPD>" },
			{ "9223372036854775807", "4611686018427387904", "-9223372036854775808",
			  "<", ">", "</", "\"", "$Number$", "$Time$", "%0", "d$", "<SegmentTimeline>",
				"<S t=\"0\" d=\"4\" r=\"-1\"/>", "duration=\"", "timescale=\"0\"", "PT", "H", "M", "S" },
			[base](const QByteArray &b) { dash::parse(b, base); }, false },
		{ "agent_fetch::read",
			{ "<!doctype html><html><head><script type=\"application/ld+json\">"
				"{\"@graph\":[{\"isAccessibleForFree\":false,\"hasPart\":{\"isAccessibleForFree\":false,"
				"\"cssSelector\":\".paywalled\"}}]}</script></head><body><p>A paragraph long enough "
				"to be counted as one of the article's.<div class=paywalled><p>More.</p></div></body>" },
			{ "<p>", "</p>", "<p class=x>", "<script>", "</script>", "<div>", "class=", "\"", "'",
				"{", "}", "[", "]", "isAccessibleForFree", "cssSelector", "application/ld+json" },
			[](const QByteArray &b) {
				agent_fetch::reading r = agent_fetch::read("fuzz", 200, b);
				r.body = b;
				agent_fetch::servable(r);
			}, false },
		{ "session_import::lz4_block_builtin",
			{ lz4_seed("hello, session"), lz4_seed(QByteArray(400, 'x')),
				lz4_seed(QByteArray("abcdefgh").repeated(60)), lz4_seed(session_json) },
			{ QByteArray("\xff\xff\xff\xff", 4), QByteArray("\x00\x00", 2), QByteArray("\xf0", 1),
				QByteArray("\x0f", 1), QByteArray("\x01\x00", 2) },
			[&](const QByteArray &b) {
				if (b.size() < 4)
					return;
				qint32 want = 0;
				std::memcpy(&want, b.constData(), 4);
				want = qBound(0, want, 1 << 20);
				const QByteArray block = b.mid(4);
				QString e1, e2;
				const QByteArray ours = session_import::lz4_block_builtin(block, want, &e1);
				const QByteArray theirs = session_import::lz4_block_decompress(block, want, &e2);
				if (session_import::using_system_lz4() && e1.isEmpty() && e2.isEmpty())
					++lz4_both;
				if (session_import::using_system_lz4() && e1.isEmpty() && e2.isEmpty() &&
				    ours != theirs) {
					++lz4_disagreements;
					lz4_disagreed = b;
				}
			}, false },
		{ "session_import::mozlz4_decompress",
			{ QByteArray("mozLz40\0", 8) + lz4_seed(session_json) },
			{ QByteArray("mozLz40\0", 8), QByteArray("\xff\xff\xff\x7f", 4) },
			[](const QByteArray &b) { QString e; session_import::mozlz4_decompress(b, &e); }, false },
		{ "session_import::replay_snss",
			{ snss_seed() },
			{ QByteArray::fromHex("534e5353"), QByteArray::fromHex("03000000"),
				QByteArray::fromHex("ffff"), QByteArray::fromHex("ffffffff"),
				QByteArray::fromHex("0500"), QByteArray::fromHex("06"), QByteArray::fromHex("07") },
			[](const QByteArray &b) { QString e; int n = 0; session_import::replay_snss(b, &e, &n); },
			false },
		{ "session_import::parse_firefox_session",
			{ session_json },
			{ "{", "}", "[", "]", ",", ":", "\"", "\"index\":", "\"entries\":", "\"tabs\":",
				"-1", "99999999999", "null" },
			[](const QByteArray &b) { QString e; session_import::parse_firefox_session(b, &e); }, false },
		{ "reader_extract::parse",
			{ "{\"ok\":true,\"title\":\"A story\",\"byline\":\"Ann\",\"site\":\"News\","
				"\"html\":\"<p>Text of the story, long enough.</p>\"}" },
			{ "{", "}", "\"", ":", ",", "\"ok\":", "true", "null", "\"html\":", "<script>" },
			[](const QByteArray &b) {
				reader_extract::article a; QString why;
				reader_extract::parse(QString::fromUtf8(b), &a, &why);
			}, false },
		// **What a site shapes, and nothing here had fuzzed**: yt-dlp's answer
		// carries a site's titles, sizes and headers, and the feed and
		// Messenger read a captured Facebook page's own answers and labels.
		{ "ytdlp_resolver::parse",
			{ "{\"_type\":\"video\",\"title\":\"T\",\"extractor_key\":\"X\",\"timestamp\":1700000000,"
				"\"formats\":[{\"format_id\":\"a\",\"url\":\"https://c.test/a.mp4\",\"ext\":\"mp4\","
				"\"protocol\":\"https\",\"height\":480,\"filesize_approx\":1234.5,"
				"\"http_headers\":{\"Referer\":\"https://s.test/\"}}]}",
			  "{\"_type\":\"playlist\",\"entries\":[{\"title\":\"F\",\"formats\":[{\"url\":\"https://c/x\"}]}]}" },
			{ "{", "}", "[", "]", ",", ":", "\"", "1e308", "-1e308", "1e400", "null", "\"formats\":",
				"\"entries\":", "\"filesize\":", "\"timestamp\":", "\"url\":", "\"http_headers\":" },
			[](const QByteArray &b) { (void)ytdlp_resolver::parse(b); }, false },
		{ "feed_app::stories_in",
			{ "{\"data\":{\"viewer\":{\"news_feed\":{\"edges\":[{\"cursor\":\"c\",\"node\":"
				"{\"__typename\":\"Story\",\"id\":\"node-1\",\"post_id\":\"1\",\"creation_time\":1700000000,"
				"\"permalink_url\":\"https://www.facebook.com/x/posts/1\",\"actors\":[{\"__typename\":\"User\","
				"\"name\":\"Ana\"}],\"comet_sections\":{\"content\":{\"story\":{\"message\":{\"text\":\"hi\"}}},"
				"\"feedback\":{\"story\":{\"story_ufi_container\":{\"story\":{\"sponsored_data\":null}}}}},"
				"\"attachments\":[]}}]}}}}\n{\"label\":\"x\",\"data\":{\"page_info\":{\"end_cursor\":\"c\"}}}" },
			{ "{", "}", "[", "]", ",", ":", "\"", "\n", "for (;;);", "1e308", "null", "\"edges\":",
				"\"node\":", "\"attachments\":", "\"creation_time\":", "\"__typename\":\"Story\"" },
			[](const QByteArray &b) { (void)feed_app::stories_in(QString::fromUtf8(b)); }, false },
		{ "feed_app::comments_in",
			{ "{\"data\":{\"node\":{\"comment_rendering_instance_for_feed_location\":{\"comments\":{"
				"\"page_info\":{\"has_next_page\":true},\"total_count\":3,\"edges\":[{\"cursor\":null,"
				"\"node\":{\"__typename\":\"Comment\",\"id\":\"c1\",\"created_time\":1700000000,\"depth\":0,"
				"\"author\":{\"name\":\"Fi\"},\"body\":{\"text\":\"Lovely\"},"
				"\"feedback\":{\"replies_fields\":{\"total_count\":2}}}}]}}}}}" },
			{ "{", "}", "[", "]", ",", ":", "\"", "1e308", "-1", "null", "\"depth\":", "\"edges\":",
				"\"created_time\":", "\"total_count\":" },
			[](const QByteArray &b) { (void)feed_app::comments_in(QString::fromUtf8(b)); }, false },
		{ "messenger_app::read_label",
			{ "Ana, Message sent 7:02 AM: see you there", "Unread message: Bo, 3 new messages",
				"Ana, Yesterday at 9:00 PM, You: ok" },
			{ ", ", ": ", "Unread", "You:", "AM", "PM", "Today at ", "Yesterday", "\n", "\xe2\x80\xaf" },
			[](const QByteArray &b) { (void)messenger_app::read_label(QString::fromUtf8(b)); } },
		{ "tree_serializer::parse_proposal",
			{ "- [f0] folder | Work\n  - [a1] open | Qt Documentation | https://doc.qt.io | tags=qt,docs\n"
				"  - [a2] unopened | Two | https://two.test\n- [f1] folder | Play\n" },
			{ "- [", "] ", "folder", "open", "unopened", " | ", "tags=", "  ", "\n", "[f", "]" },
			[](const QByteArray &b) { delete tree_serializer::parse_proposal(QString::fromUtf8(b)); },
			false },
	};

	// A corpus of real input, when one is named: lists and manifests as they
	// were fetched.
	if (!corpus.isEmpty()) {
		const QDir dir(corpus);
		for (const QFileInfo &fi : dir.entryInfoList(QDir::Files)) {
			QFile f(fi.filePath());
			if (!f.open(QIODevice::ReadOnly))
				continue;
			const QByteArray all = f.read(4 * 1024 * 1024);
			for (target &t : targets) {
				// Whole-text parsers get it in pieces of about 8 KB, cut at a
				// line: a 2 MB list as one input measures its size, not the
				// parser, against the time bound.
				if (!t.lines) {
					for (int at = 0, n = 0; at < all.size() && n < 200; ++n) {
						int end = all.indexOf('\n', at + 8192);
						end = end < 0 ? all.size() : end + 1;
						t.seeds << all.mid(at, end - at);
						at = end + int(all.size() / 200);
						if (at < all.size())
							at = qMax(end, all.indexOf('\n', at) + 1);
					}
					continue;
				}
				const QList<QByteArray> lines = all.split('\n');
				for (int i = 0; i < lines.size(); i += qMax(1, int(lines.size() / 2000)))
					if (!lines[i].trimmed().isEmpty())
						t.seeds << lines[i];
			}
		}
	}

	// One target alone, by the start of its name, when chasing what it found.
	const QString only = qEnvironmentVariable("HYDRA_FUZZ_ONLY");
	for (const target &t : targets) {
		if (!only.isEmpty() && !QString::fromLatin1(t.name).startsWith(only))
			continue;
		section(t.name);
		QRandomGenerator rng(0x68796472);   // "hydr"
		QElapsedTimer total;
		total.start();
		qint64 worst = 0;
		QByteArray worst_input;
		int done = 0;
		for (const QByteArray &seed : t.seeds)
			t.run(seed);
		for (int i = 0; i < iterations; ++i) {
			if (seconds && total.elapsed() > seconds * 1000LL)
				break;
			const QByteArray in = mutate(t.seeds[int(rng.bounded(t.seeds.size()))], rng, t.tokens);
			g_current = &in;
			QElapsedTimer one;
			one.start();
			t.run(in);
			g_current = nullptr;
			const qint64 ms = one.elapsed();
			if (ms > worst) {
				worst = ms;
				worst_input = in;
			}
			++done;
		}
		check(worst <= 200,
		      QString("%1 inputs, every one returned; the slowest took %2 ms%3")
		        .arg(done).arg(worst)
		        .arg(worst > 200 ? QString(" on: %1")
		                             .arg(QString::fromLatin1(worst_input.left(300).toPercentEncoding(" /:.,=#$|^~()[]{}<>\"'")))
		                         : QString()));
	}

	section("an accepted selector is one rule that loads nothing");
	check(g_style_accepted > 0 && g_style_broken == 0,
	      QString("%1 accepted, %2 not one safe rule%3").arg(g_style_accepted).arg(g_style_broken)
	        .arg(g_style_broken ? ": " + QString::fromLatin1(g_style_first.left(200).toPercentEncoding()) : QString()));

	section("a tree file that loads saves back as itself");
	check(tree_loaded > 0 && tree_broken == 0,
	      QString("%1 loaded, %2 did not survive the round trip%3").arg(tree_loaded).arg(tree_broken)
	        .arg(tree_broken ? " (" + tree_first_why + ") on: " +
	                             QString::fromLatin1(tree_first_broken.left(300).toPercentEncoding(" /:.,=|[]-"))
	                         : QString()));

	section("the two LZ4 decoders agree");
	check(lz4_disagreements == 0 && (lz4_both > 0 || !session_import::using_system_lz4()),
	      session_import::using_system_lz4()
	        ? QString("where both accepted a block, the bytes were the same "
	            "(%1 accepted by both, %2 disagreed%3)")
	      .arg(lz4_both).arg(lz4_disagreements)
	            .arg(lz4_disagreements ? ", first on: " + QString::fromLatin1(lz4_disagreed.left(64).toHex())
	                                   : QString())
	        : QStringLiteral("not compared: this build has no liblz4"));

	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail == 0 ? 0 : 1;
}
