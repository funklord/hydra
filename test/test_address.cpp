// What the address bar does with what somebody typed: address or search.
//
// Written against the *leak* rather than the convenience. Getting "search"
// wrong for something that was an address costs a keystroke; getting it wrong
// for an intranet address sends a private hostname to a third party, and that
// cannot be recalled. So the hostile cases here are the ones that look like
// prose and are hosts, and the ones that look like hosts and are prose.
#include "address_input.h"
#include "scheme_rules.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <cstdio>

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const QString &w) {
	if (ok) { ++g_pass; std::printf("  ok    %s\n", qPrintable(w)); }
	else    { ++g_fail; std::printf("  FAIL  %s\n", qPrintable(w)); }
}
static void section(const char *n) { std::printf("\n== %s ==\n", n); }

static void is_address(const char *s) {
	check(looks_like_address(QString::fromUtf8(s)),
	      QString("\"%1\" is an address").arg(s));
}
static void is_search(const char *s) {
	check(!looks_like_address(QString::fromUtf8(s)),
	      QString("\"%1\" is a search").arg(s));
}

int main(int argc, char **argv) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	QCoreApplication app(argc, argv);

	section("things that are plainly addresses");
	{
		is_address("https://example.com");
		is_address("http://example.com/a/b?c=d");
		is_address("example.com");
		is_address("www.example.co.uk/path");
		is_address("file:///tmp/x.html");
		is_address("magnet:?xt=urn:btih:abc");
		is_address("about:blank");
		is_address("view-source:https://example.com");
		// A scheme wins over a space. Somebody who typed one meant an address,
		// and the engine can encode whatever follows.
		is_address("https://example.com/a b");
	}

	section("things that are plainly searches");
	{
		is_search("weather tomorrow");
		is_search("how do i exit vim");
		is_search("qt webengine print to pdf");
		is_search("");
		is_search("   ");
	}

	section("the hosts that must never reach a search engine");
	{
		// The whole reason this unit exists. Each of these is a real address
		// on somebody's network, and searching for it publishes the name.
		is_address("internal.corp.example/secret");
		is_address("wiki.internal.example");
		is_address("localhost");
		is_address("localhost:8080");
		is_address("127.0.0.1");
		is_address("127.0.0.1:36853");
		// **A port and a path together, which is where this broke.** The port
		// was stripped before the path, so the candidate port was `8753/admin`
		// -- not digits, nothing stripped -- and the host came out as
		// `127.0.0.1:8753`, which is not an address. A hostname survived by
		// accident, still looking domain-shaped with the port attached, so only
		// bare IPs fell through: the router page and the printer page, which
		// are exactly what somebody types with a port and a path, and exactly
		// what must never reach a search engine.
		is_address("127.0.0.1:8753/typed");
		is_address("192.168.1.1:631/printers");
		is_address("[::1]:8080/status");
		is_address("192.168.1.1/admin");
		is_address("[::1]");
		is_address("[::1]:8080");
		is_address("/etc/hosts");
		is_address("./notes.html");
		// `../` is the third prefix `is_path` names and the only one of the
		// four the suite did not exercise. A rule with no case is a rule that
		// can be dropped without anything going red.
		is_address("../notes.html");
		is_address("~/notes.html");
	}

	section("things with a dot that are not hosts");
	{
		// The mirror case, and the reason a dot alone is not enough: each of
		// these would become `http://...` and load nothing.
		is_search("3.14");
		is_search("1.5x faster");
		is_search("version 2.0 release notes");
		is_search("example.");            // trailing dot, a typo
		is_search("example..com");        // empty label, a typo
		is_search("foo.c");               // one-character last label
		is_search("main.4");              // digits are not a tld
	}

	section("a colon is not always a port");
	{
		is_search("note: buy milk");      // a space, so not a scheme
		is_address("example.com:8080");
		is_address("example.com:8080/x");
		// `foo:bar` has a colon that is neither a port nor a scheme followed by
		// anything host-shaped -- but it *is* scheme-shaped, and the rule says
		// a scheme wins. Recorded as the behaviour rather than defended as
		// ideal: a custom scheme is exactly this shape, and refusing it would
		// break the ones the shell exists to route.
		is_address("foo:bar");
	}

	// -------------------------------------------------------------------
	// **The classifier's answer to an ambiguous shape, which the network now settles.**
	//
	// `address_input.h` accepts one leak by name: "a bare word with no dot --
	// `wiki`, `router` -- is searched ... the word itself goes out, and it is
	// a word rather than a path." A single-label host WITH a path is one step
	// past that sentence, and it is not what the sentence licensed: what goes
	// out is the host and the path together.
	//
	// The counter-cases are real and common -- `AC/DC`, `TCP/IP`, `and/or`,
	// `24/7`, `km/h` are indistinguishable in shape from `router/admin` -- so
	// the classifier still searches the shape, and the window asks the
	// resolver first (`host_to_ask`, the section after this one): a host on
	// this network resolves and a word does not. See project.md.
	//
	// Pinned so that a change to the classifier itself is deliberate: these
	// assertions fail the moment it moves.
	section("single-label hosts with a path -- searched by shape");
	{
		is_search("router/admin");
		is_search("nas/share");
		is_search("intranet/wiki/Main_Page");
		is_search("printer/status?job=1");
		// The three that are already addresses and must stay that way, so a
		// change aimed at the four above cannot quietly move these too.
		is_address("localhost/admin");
		is_address("192.168.1.1/admin");
		is_address("internal.corp.example/secret");
		// And the prose the four above cannot be told apart from.
		is_search("AC/DC");
		is_search("TCP/IP");
		is_search("and/or");
	}

	// **The shape is still searched, and the network now decides it**:
	// `host_to_ask` names the label to look up first, and only for this
	// shape. A host the resolver knows goes to the address; a word does not
	// resolve, and is searched as it always was.
	section("which single labels are asked of the resolver first");
	{
		const struct { const char *text, *host; } cases[] = {
			{ "router/admin", "router" },
			{ "nas/share", "nas" },
			{ "intranet/wiki/Main_Page", "intranet" },
			{ "printer/status?job=1", "printer" },
			// With a port it is not searched at all: `printer:` reads as a
			// scheme, so it is an address already.
			{ "printer:631/status", "" },
			{ "gitlab/-/profile", "gitlab" },
			{ "AC/DC", "AC" },
			{ "and/or", "and" },
			// Not asked: a number would be read as an IPv4 address.
			{ "24/7", "" },
			// Not this shape: a bare word, prose, and what is an address already.
			{ "router", "" },
			{ "what is nas/share", "" },
			{ "localhost/admin", "" },
			{ "192.168.1.1/admin", "" },
			{ "internal.corp.example/secret", "" },
			{ "/etc/hosts", "" },
			{ "-bad/x", "" },
		};
		for (const auto &c : cases)
			check(host_to_ask(c.text) == QLatin1String(c.host),
			      QString("%1 -> '%2' (got '%3')").arg(c.text, c.host, host_to_ask(c.text)));
	}

	// **A blank page has no address to show.** Left in the field, Android's
	// `chrome://blank` became the front of whatever was pasted next.
	section("a blank page shows an empty bar");
	{
		for (const char *blank : { "about:blank", "about:blank#top", "about:blank?x=1",
		                           "chrome://blank", "chrome://blank/", "chrome://newtab/",
		                           "chrome-native://newtab/", "ABOUT:BLANK", "about:newtab", "" })
			check(shown_address(blank).isEmpty(), QString("'%1' shows nothing").arg(blank));
		for (const char *page : { "https://example.com/", "about:config", "chrome://settings",
		                          "https://blank.example/", "file:///tmp/blank" })
			check(shown_address(page) == QLatin1String(page),
			      QString("'%1' shows itself").arg(page));
	}

	// **A typed domain goes to https first** (`typed_url`), and only that.
	section("a typed address with no scheme is tried over https");
	{
		const struct { const char *typed, *url; bool up; } cases[] = {
			{ "example.org", "https://example.org", true },
			{ "teams.microsoft.com/meet/1", "https://teams.microsoft.com/meet/1", true },
			{ "www.svt.se", "https://www.svt.se", true },
			{ "http://example.org", "http://example.org", false },     // asked for
			{ "https://example.org", "https://example.org", false },
			{ "example.org:8080/x", "", false },                        // a port: as before
			{ "localhost", "http://localhost", false },
			{ "localhost:3000", "", false },
			{ "192.168.1.1/admin", "http://192.168.1.1/admin", false },
			{ "nas", "http://nas", false },                            // a single label
		};
		for (const auto &c : cases) {
			bool up = true;
			const QUrl u = typed_url(c.typed, &up);
			const bool url_ok = !*c.url || u == QUrl(c.url);
			check(url_ok && up == c.up,
			      QString("%1 -> %2%3 (got %4, %5)").arg(c.typed, c.url, c.up ? ", upgraded" : "",
			                                            u.toString(), up ? "upgraded" : "as typed"));
		}
	}

	section("building the search url");
	{
		const QString tmpl = "https://duckduckgo.com/?q=%1";
		// **FullyEncoded, because `toString()` hides the thing under test.**
		// Its default is PrettyDecoded, which renders `%20` back as a space --
		// so the first version of this compared against a decoded string and
		// failed while the url was perfectly correct. What goes on the wire is
		// the encoded form, and that is what to assert on.
		check(search_url("weather tomorrow", tmpl).toString(QUrl::FullyEncoded) ==
		        "https://duckduckgo.com/?q=weather%20tomorrow",
		      "spaces are percent-encoded");
		check(search_url("a&b=c", tmpl).toString().contains("%26"),
		      "an ampersand cannot escape into the query it is placed in");
		check(search_url("  padded  ", tmpl).toString() ==
		        "https://duckduckgo.com/?q=padded",
		      "surrounding space is trimmed rather than encoded");
		check(!search_url("x", "https://example.com/search").isValid(),
		      "a template with no %1 is refused, not searched for nothing");
		check(search_url("x", "https://s.example/?q=%1").isValid(),
		      "and any template carrying one is accepted, whoever wrote it");
	}

	{
		section("what `hydra <argument>` was asked to open");
		// The trap this exists for: `QUrl::fromUserInput` invents a `file:`
		// scheme for a bare path, so a classifier built on the parsed url
		// cannot tell `./tree.txt` from `file:///home/me/doc.html`.
		check(!argument_url("./tree.txt").isValid(),
		      "a relative path is a tree, not a page");
		check(!argument_url("/home/me/tree.txt").isValid(),
		      "and so is an absolute one");
		// **Pinned as it stands rather than as it ought to be.** A bare
		// dotted name that does not exist in the working directory has
		// always been guessed as a host -- `hydra tree.txt` goes to
		// `http://tree.txt` -- because `fromUserInput` reads `.txt` as a
		// top-level domain. That predates the file: change and is not
		// endorsed here; it is asserted so that changing it is a decision
		// somebody makes rather than something that happens.
		check(argument_url("tree.txt").isValid() &&
		       argument_url("tree.txt").scheme() == "http",
		      "a bare dotted name that does not exist is guessed as a host");
		check(argument_url("file:///home/me/doc.html").isValid(),
		      "a file: uri is a page, which is what a file manager hands over");
		check(argument_url("file:///home/me/doc.html").scheme() == "file",
		      "and it keeps its scheme rather than being re-guessed");
		check(argument_url("https://example.com/").isValid(),
		      "https is a page, as before");
		check(argument_url("http://example.com/").isValid(),
		      "and http");
		check(!argument_url("").isValid(),
		      "nothing is not a page");
		check(!argument_url("--version").isValid(),
		      "an option is not a page, which fromUserInput would guess it is");
		check(!argument_url("-x").isValid(),
		      "and neither is a short one");
		// The older rule, left alone: an argument that names a file that
		// exists is a tree even when it parses as a url.
		check(!argument_url(QCoreApplication::applicationFilePath()).isValid(),
		      "an argument naming an existing file stays a tree path");
	}

	{
		section("a whole command line, not only its first argument");
		// `Exec=hydra %U` promises a list -- a file manager with three pages
		// selected passes all three -- and only the first argument was ever
		// classified or opened. The rules are here rather than in `main()`
		// because `main()` links into no test in this tree, and rules with
		// cases that nothing can drive are rules nobody can check.
		const argument_plan three = plan_arguments(
		  { "https://a.example/1", "https://b.example/2", "file:///tmp/c.html" });
		check(three.opens.size() == 3,
		      QString("three addresses are three pages (%1)")
		          .arg(three.opens.size()));
		QStringList in_order;
		in_order << "https://a.example/1" << "https://b.example/2"
		          << "file:///tmp/c.html";
		check(three.opens == in_order,
		      QString("in the order they were given (%1)")
		          .arg(three.opens.join(" ")));
		check(three.tree.isEmpty() && three.not_paths.isEmpty(),
		      "with no tree and nothing refused");

		// The single-argument cases, unchanged: this is the whole reason the
		// rules are written as "the first argument, when it is not a page".
		const argument_plan one_page = plan_arguments({ "https://example.com/" });
		check(one_page.opens.size() == 1 && one_page.tree.isEmpty(),
		      "one address is still one page and no tree");
		const argument_plan one_tree = plan_arguments({ "./tree.txt" });
		check(one_tree.opens.isEmpty() && one_tree.tree == "./tree.txt",
		      QString("one path is still the tree (%1)").arg(one_tree.tree));
		check(plan_arguments({}).opens.isEmpty() &&
		          plan_arguments({}).tree.isEmpty(),
		      "and no arguments is neither");

		// A tree and pages together: the tree is the first argument and the
		// pages open in it, which is what `hydra work.txt https://x/` reads as.
		const argument_plan mixed =
		  plan_arguments({ "./work.txt", "https://x.example/" });
		check(mixed.tree == "./work.txt" && mixed.opens.size() == 1,
		      QString("a tree first and a page after it are both taken (%1, %2)")
		          .arg(mixed.tree).arg(mixed.opens.join(" ")));

		// And the case that must not be silent: a second thing that is not a
		// page cannot be a second tree.
		const argument_plan two_trees =
		  plan_arguments({ "./work.txt", "./play.txt" });
		check(two_trees.tree == "./work.txt",
		      "the first non-page is still the tree");
		check(two_trees.not_paths == QStringList({ "./play.txt" }),
		      QString("and the second is reported rather than dropped (%1)")
		          .arg(two_trees.not_paths.join(" ")));
		check(two_trees.opens.isEmpty(), "with nothing to open");

		// An option is not a page and is not a tree either -- `main()` refuses
		// a leading dash before this is reached, and this says what the rules
		// alone would do with one, so the refusal above cannot quietly become
		// the only thing standing between a typo and a file named after it.
		const argument_plan flagged =
		  plan_arguments({ "https://x.example/", "--hepl" });
		check(flagged.opens.size() == 1 &&
		          flagged.not_paths == QStringList({ "--hepl" }),
		      "an option after an address is reported, not opened");

		// **A scheme that is not a page is still something to open.**
		// `hydra magnet:?xt=...` became a tree path, was refused by `load_tree`
		// for being a url, and was dropped -- with a torrent engine in the same
		// process. Which of the two an entry is, `renders_as_page` decides when
		// it is opened; what this asserts is that it is not mistaken for a
		// tree.
		const QString mag = "magnet:?xt=urn:btih:"
		                     "abcdef0123456789abcdef0123456789abcdef01";
		const argument_plan magnet = plan_arguments({ mag });
		check(magnet.opens == QStringList({ mag }),
		      QString("a magnet is something to open (%1)")
		          .arg(magnet.opens.join(" ")));
		check(magnet.tree.isEmpty(),
		      QString("and not the tree, which is what it used to be (%1)")
		          .arg(magnet.tree));
		const argument_plan mailto = plan_arguments({ "mailto:someone@x.test" });
		check(mailto.opens.size() == 1 && mailto.tree.isEmpty(),
		      "and so is a mailto, which nothing here can take -- refusing it "
		      "out loud is the window's job, not this one's");

		// The control, and the reason the test is on the scheme's *length*: a
		// Windows drive letter parses as a one-character scheme and is a path,
		// which is `load_tree`'s own rule.
		const argument_plan drive = plan_arguments({ "C:/Users/me/tree.txt" });
		check(drive.tree == "C:/Users/me/tree.txt" && drive.opens.isEmpty(),
		      QString("a drive letter is still a path (%1)").arg(drive.tree));
		const argument_plan rel = plan_arguments({ "./tree.txt", "magnet:?xt=1" });
		check(rel.tree == "./tree.txt" && rel.opens.size() == 1,
		      "and a tree first with a magnet after it takes both");
	}

	{
		section("what the desktop entry promises the system");
		// **The entry is a set of claims about this program, in a file the
		// program never reads.** `packaging/se.vibes.hydra.desktop` registers Hydra
		// for `x-scheme-handler/http` and `https`, and once it is the default
		// browser every clicked link of those kinds arrives as `argv[1]` --
		// which is what the section above is about. A scheme claimed there
		// and refused here is a link the desktop hands over and the browser
		// declines to open, and the person sees a browser that started and
		// did nothing.
		//
		// Read from the installed file rather than listed, so adding a
		// handler to the entry without teaching the browser about it fails
		// here rather than on somebody's desktop.
		QString entry;
		for (const char *guess : { "packaging/se.vibes.hydra.desktop",
		                            "../packaging/se.vibes.hydra.desktop",
		                            "../../packaging/se.vibes.hydra.desktop" }) {
			QFile f(QString::fromLatin1(guess));
			if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
				entry = QString::fromUtf8(f.readAll());
				break;
			}
		}
		check(!entry.isEmpty(), "the desktop entry was found and read");

		QStringList schemes;
		for (const QString &line : entry.split('\n')) {
			if (!line.startsWith(QLatin1String("MimeType=")))
				continue;
			for (const QString &type : line.mid(9).split(';', Qt::SkipEmptyParts))
				if (type.startsWith(QLatin1String("x-scheme-handler/")))
					schemes << type.mid(17);
		}
		// A floor, because the list is parsed: a changed key or a changed
		// separator would leave it empty and the loop below would report
		// success having checked nothing.
		check(schemes.size() >= 2,
		      QString("it registers %1 scheme handler(s): %2")
		        .arg(schemes.size()).arg(schemes.join(", ")));
		for (const QString &s : schemes)
			check(renders_as_page(QUrl(s + "://example.com/thing")),
			      QString("%1 is a scheme this browser renders").arg(s));
		// The other half of the same promise: it claims `text/html`, so a
		// file manager hands over a path as a `file:` uri. That is the case
		// `argument_url` above had to be taught, and the claim is what makes
		// it arrive at all.
		check(entry.contains(QLatin1String("text/html")),
		      "and it claims text/html, which is how a local file arrives");
		check(renders_as_page(QUrl("file:///home/me/doc.html")),
		      "which this browser renders too");
	}

	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
