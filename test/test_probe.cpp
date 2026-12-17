// Does the local model get noticed when it is actually running?
//
// **Both servers are in-process**, from `ollama_stub.h`. They used to be a
// stub Ollama on port 8811 and a "blackhole" listener started by hand, which
// is why this suite sat outside `make test` -- and why the timeout section,
// the only place the probe's own deadline is measured, printed "(no
// blackhole endpoint given)" and checked nothing whenever it did run.
#include "ollama_provider.h"
#include "ollama_stub.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QHostAddress>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTimer>
#include <cstdio>

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const QString &w) {
	if (ok) { ++g_pass; std::printf("  ok    %s\n", qPrintable(w)); }
	else    { ++g_fail; std::printf("  FAIL  %s\n", qPrintable(w)); }
}
static void section(const char *n) { std::printf("\n== %s ==\n", n); }

int main(int argc, char **argv) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	QCoreApplication app(argc, argv);

	ollama_stub stub;
	const QString up = stub.start();
	blackhole silent;
	const QString hole = silent.start();
	if (up.isEmpty() || hole.isEmpty()) {
		std::printf("could not listen\n");
		return 1;
	}
	// A port nothing is on, for the refused-at-once case. Bound and closed
	// rather than picked: a hard-coded 9 is a guess about this machine, and a
	// discard service answering would turn "unreachable" into a pass for the
	// wrong reason.
	const QString down = [] {
		QTcpServer t;
		t.listen(QHostAddress::LocalHost, 0);
		const QString u = QStringLiteral("http://127.0.0.1:%1").arg(t.serverPort());
		t.close();
		return u;
	}();

	section("the bug: an async probe read immediately is always 'absent'");
	{
		ollama_provider p;
		p.set_endpoint(QUrl(up));
		p.probe();
		// This is exactly what choose_ai() used to do.
		check(!p.available(),
		      "reading available() straight after probe() sees the stale answer");
		check(p.probe_now(), "probe_now() waits and sees the running server");
	}

	section("an unchosen default Ollama does not have resolves to one it has");
	{
		check(ollama_provider::default_among("llama3", { "qwen2.5:3b", "llama3.2:3b" }) == "llama3.2:3b",
		      "llama3 finds its family, llama3.2:3b");
		check(ollama_provider::default_among("llama3", { "llama3:latest", "llama3.2:3b" }) == "llama3:latest",
		      "the default itself, by its :latest name, first");
		check(ollama_provider::default_among("llama3", { "nomic-embed-text:latest", "qwen2.5:3b" }) == "qwen2.5:3b",
		      "else the first that is not an embedding model");
		check(ollama_provider::default_among("llama3", {}).isEmpty(), "and nothing from nothing");

		const QStringList before = stub.models;
		stub.models = { "qwen2.5:3b", "llama3.2:3b" };
		ollama_provider p;
		p.set_endpoint(QUrl(up));
		p.set_model("llama3");
		p.probe_now();
		QString why;
		check(p.model() == "llama3.2:3b" && p.ready(&why),
		      QString("not chosen: llama3 becomes llama3.2:3b, and the provider is ready (%1)").arg(p.model()));
		ollama_provider chosen;
		chosen.set_endpoint(QUrl(up));
		chosen.set_model("llama3");
		chosen.set_model_chosen(true);
		chosen.probe_now();
		check(chosen.model() == "llama3" && !chosen.ready(&why) && why.contains("does not have"),
		      "chosen: kept, and said to be missing");
		stub.models = { "llama3:latest" };
		ollama_provider latest;
		latest.set_endpoint(QUrl(up));
		latest.set_model("llama3");
		latest.set_model_chosen(true);
		latest.probe_now();
		check(latest.ready(), "llama3 and llama3:latest are one model");
		stub.models = before;
	}

	section("a server with OpenAI's API, as llama.cpp's is");
	for (const auto kind : { ollama_stub::kind::chat, ollama_stub::kind::chat_with_tags }) {
		const char *which = kind == ollama_stub::kind::chat ? "as llama.cpp's" : "with Ollama's list as well";
		ollama_stub other;
		other.is          = kind;
		other.models      = { "/models/qwen3-4b.gguf" };
		other.chat_answer = QJsonDocument::fromJson(
		  R"({"choices":[{"message":{"role":"assistant","reasoning_content":"hm","content":"four"}}]})").object();
		const QUrl at(other.start());
		const auto ask = [](ollama_provider &p) {
			QString said;
			QEventLoop loop;
			QObject::connect(&p, &ai_provider::finished, &loop, [&](const QString &t) { said = "+" + t; loop.quit(); });
			QObject::connect(&p, &ai_provider::failed, &loop, [&](const QString &t) { said = "-" + t; loop.quit(); });
			QTimer::singleShot(5000, &loop, &QEventLoop::quit);
			p.send("be brief", "2+2?");
			loop.exec();
			return said;
		};
		ollama_provider p;
		p.set_endpoint(at);
		check(p.probe_now() && !p.is_ollama() && p.ready() && p.model() == "/models/qwen3-4b.gguf",
		      QString("%1: found, and its one model taken").arg(which));
		check(p.name() == "Local model (qwen3-4b.gguf)" && !p.is_external(), "called what it is, by its file's name: " + p.name());
		p.set_sampling(0, 7);
		const QString said = ask(p);
		const QJsonArray turns = other.asked.value("messages").toArray();
		check(said == "+four" && other.seen.last() == "/v1/chat/completions", "asked there, and answered: " + said);
		check(turns.size() == 2 && turns[0].toObject().value("role") == "system" &&
		      turns[0].toObject().value("content") == "be brief" && turns[1].toObject().value("content") == "2+2?" &&
		      other.asked.value("model") == "/models/qwen3-4b.gguf" && other.asked.value("stream") == false &&
		      other.asked.value("seed") == 7, "with both prompts, the model and the seed");

		ollama_provider blind;   // the model check asks without probing
		blind.set_endpoint(at);
		blind.set_model("/models/qwen3-4b.gguf");
		check(ask(blind) == "+four" && !blind.is_ollama(), "asked without a probe first, it finds its way");

		other.chat_answer = QJsonDocument::fromJson(R"({"error":{"code":500,"message":"context is full"}})").object();
		const QString why = ask(p);
		check(why == "-The model server could not answer: context is full", "its own reason is said: " + why);
		ollama_provider chosen;
		chosen.set_endpoint(at);
		chosen.set_model("llama3");
		chosen.set_model_chosen(true);
		chosen.probe_now();
		QString no;
		const bool refused = !chosen.ready(&no);
		check(refused && no.contains("qwen3-4b.gguf"), "a chosen model it has not is said: " + no);
	}
	{
		stub.generate_status = 200;
		ollama_provider p;
		p.set_endpoint(QUrl(up));
		check(p.probe_now() && p.is_ollama(), "and Ollama is still Ollama");
		stub.generate_status = 404;
	}

	// **A real one**, where its address is given: llama.cpp's llama-server, say.
	if (const QString real = qEnvironmentVariable("HYDRA_TRY_MODEL_SERVER"); !real.isEmpty()) {
		section("a real server of OpenAI's API");
		ollama_provider p;
		p.set_endpoint(QUrl(real));
		p.set_probe_timeout(10000);
		const bool found = p.probe_now();
		check(found && !p.is_ollama() && p.ready() && !p.model().isEmpty(), "found, with its model: " + p.name());
		QString said;
		QEventLoop loop;
		QObject::connect(&p, &ai_provider::finished, &loop, [&](const QString &t) { said = "+" + t; loop.quit(); });
		QObject::connect(&p, &ai_provider::failed, &loop, [&](const QString &t) { said = "-" + t; loop.quit(); });
		QTimer::singleShot(300000, &loop, &QEventLoop::quit);
		p.send("Answer with one word.", "What colour is a clear sky by day?");
		loop.exec();
		check(said.startsWith("+") && said.size() > 1, "and it answers: " + said.left(200));
	}

	section("at low load a smaller model of the same family answers");
	{
		const qint64 gb = 1000000000;
		const QHash<QString, qint64> sizes = {
			{ "qwen2.5-coder:14b", 9 * gb }, { "qwen2.5-coder:7b", 5 * gb },
			{ "qwen2.5-coder:1.5b", 1 * gb }, { "qwen2.5:3b", 2 * gb },
			{ "llama3:latest", 5 * gb }, { "nomic-embed-text:latest", gb / 4 } };
		const QStringList all = sizes.keys();
		check(ollama_provider::lighter_among("qwen2.5-coder:14b", all, sizes) ==
		          "qwen2.5-coder:7b",
		      "one step down within the family: 14b finds 7b, not 1.5b or qwen2.5:3b");
		check(ollama_provider::lighter_among("qwen2.5-coder:1.5b", all, sizes).isEmpty(),
		      "the smallest of its family has nothing lighter");
		check(ollama_provider::lighter_among("llama3", all, sizes).isEmpty(),
		      "llama3 is llama3:latest, and alone in its family");
		check(ollama_provider::lighter_among("qwen2.5-coder:14b", all, {}).isEmpty(),
		      "with no sizes there is nothing to compare");

		const QStringList before = stub.models;
		stub.models = all;
		stub.sizes = sizes;
		ollama_provider p;
		p.set_endpoint(QUrl(up));
		p.set_model("qwen2.5-coder:14b");
		p.set_model_chosen(true);
		p.probe_now();
		p.set_load(50);
		check(p.request_body("s", "u").value("model").toString() == "qwen2.5-coder:14b" &&
		          !p.name().contains("lighter"),
		      QString("at 50% the chosen model answers (%1)").arg(p.name()));
		p.set_load(30);
		check(p.request_body("s", "u").value("model").toString() == "qwen2.5-coder:7b",
		      QString("at 30% the request names the lighter one (%1)")
		          .arg(p.request_body("s", "u").value("model").toString()));
		check(p.name().contains("qwen2.5-coder:7b, lighter than qwen2.5-coder:14b at 30% load"),
		      QString("and the label says which and why (%1)").arg(p.name()));
		check(p.model() == "qwen2.5-coder:14b" && p.ready(),
		      "the setting is untouched, and the provider is ready");
		p.set_load(100);
		check(p.request_body("s", "u").value("model").toString() == "qwen2.5-coder:14b",
		      "turned back up, the chosen model answers again");
		stub.models = before;
		stub.sizes.clear();
	}

	section("probe_now against a reachable server");
	{
		ollama_provider p;
		p.set_endpoint(QUrl(up));
		QElapsedTimer t; t.start();
		check(p.probe_now(), "reports reachable");
		check(t.elapsed() < 2000,
		      QString("and returns promptly (%1 ms)").arg(t.elapsed()));
		check(p.available(), "available() agrees afterwards");
	}

	section("probe_now against nothing");
	{
		ollama_provider p;
		p.set_endpoint(QUrl(down));
		QElapsedTimer t; t.start();
		check(!p.probe_now(), "reports unreachable");
		check(t.elapsed() < 4000,
		      QString("without hanging (%1 ms)").arg(t.elapsed()));
	}

	section("it notices a change rather than caching");
	{
		ollama_provider p;
		p.set_endpoint(QUrl(down));
		check(!p.probe_now(), "unreachable first");
		p.set_endpoint(QUrl(up));
		check(p.probe_now(),
		      "and reachable after — a cached answer would have said no");
	}

	section("the timeout is configurable, and honoured");
	{
		// A port that *refuses* answers instantly; only a host that accepts
		// and then says nothing actually costs the timeout. `blackhole` is
		// that, and it is why this section can run at all now.
		ollama_provider p;
		p.set_endpoint(QUrl(hole));

		p.set_probe_timeout(600);
		check(p.probe_timeout() == 600, "the timeout is settable");
		QElapsedTimer t; t.start();
		check(!p.probe_now(), "a silent host is reported unreachable");
		const qint64 quick = t.elapsed();
		check(quick >= 500 && quick < 1600,
		      QString("and the short timeout is what was waited (%1 ms)")
		          .arg(quick));

		p.set_probe_timeout(2000);
		t.restart();
		p.probe_now();
		const qint64 slow = t.elapsed();
		check(slow > quick + 700,
		      QString("a longer timeout waits longer (%1 ms vs %2 ms)")
		          .arg(slow).arg(quick));
		check(slow < 3200, QString("but still bounded (%1 ms)").arg(slow));

		p.set_probe_timeout(10);
		check(p.probe_timeout() >= 100,
		      QString("an absurdly short timeout is clamped (%1 ms)")
		          .arg(p.probe_timeout()));
	}

	// **A request the server accepts and never answers ends.** Qt's transfer
	// timeout is 0 by default, so before the bound this waited for ever --
	// measured by the claude-guidelines session on 2026-11-23, and the reason
	// the reorganizer's dialog could sit on "thinking" past any patience.
	section("a generate request to a silent server fails, and says why");
	{
		ollama_provider p;
		p.set_endpoint(QUrl(hole));
		p.set_reply_timeout(700);
		QString failure;
		bool answered = false;
		QObject::connect(&p, &ai_provider::failed,
		                 [&](const QString &e) { failure = e; });
		QObject::connect(&p, &ai_provider::finished,
		                 [&](const QString &) { answered = true; });
		QElapsedTimer t; t.start();
		p.send("system", "user");
		QEventLoop loop;
		QTimer::singleShot(5000, &loop, &QEventLoop::quit);
		QObject::connect(&p, &ai_provider::failed, &loop, &QEventLoop::quit);
		loop.exec();
		const qint64 took = t.elapsed();
		check(!failure.isEmpty() && !answered,
		      QString("it failed (%1)").arg(failure));
		check(took >= 600 && took < 3000,
		      QString("at the bound, not before and not for ever (%1 ms)").arg(took));
		check(failure.contains("sent nothing"),
		      "and the sentence names the stall, not \"Operation canceled\"");

		// A caller's cancel is not a stall, and must not read as one.
		failure.clear();
		p.set_reply_timeout(60000);
		p.send("system", "user");
		QTimer::singleShot(100, &p, &ollama_provider::cancel);
		QEventLoop loop2;
		QTimer::singleShot(3000, &loop2, &QEventLoop::quit);
		QObject::connect(&p, &ai_provider::failed, &loop2, &QEventLoop::quit);
		loop2.exec();
		check(!failure.contains("sent nothing"),
		      QString("a cancel is not reported as a stall (%1)").arg(failure));
	}


	{
		// The stub is the fixture, so say what it saw: a suite whose server
		// was never asked anything would pass every check above by having
		// nothing to disagree with.
		check(!stub.seen.isEmpty(),
		       QString("the stub was asked for %1").arg(stub.seen.join(", ")));
		check(stub.seen.contains("/api/tags"),
		       "and it was /api/tags, which is what carries the model list");
	}

	section("the signal fires for the settings status line");
	{
		ollama_provider p;
		p.set_endpoint(QUrl(up));
		QSignalSpy spy(&p, &ollama_provider::probe_finished);
		p.probe();
		QEventLoop l; QTimer::singleShot(2500, &l, &QEventLoop::quit); l.exec();
		check(spy.count() == 1, QString("probe_finished emitted once (%1)").arg(spy.count()));
		check(spy.value(0).value(0).toBool(), "carrying the result");
	}

	// **Ollama's own reason, not the status line's.** On 2026-10-23 a 500 was
	// reported as "Internal Server Error" while Ollama's body said the model
	// could not be loaded for want of GPU memory.
	section("a failed request says Ollama's reason");
	{
		ollama_stub stub;
		const QString url = stub.start();
		stub.generate_status = 500;
		stub.generate_body =
		  R"({"error":"llama runner process has terminated: unable to allocate CUDA0 buffer"})";
		ollama_provider p;
		p.set_endpoint(QUrl(url));
		QString got;
		QEventLoop loop;
		QObject::connect(&p, &ai_provider::failed, [&](const QString &e) { got = e; loop.quit(); });
		QObject::connect(&p, &ai_provider::finished, [&](const QString &) { loop.quit(); });
		QTimer::singleShot(10000, &loop, &QEventLoop::quit);
		p.send("system", "prompt");
		loop.exec();
		check(got.contains("unable to allocate CUDA0 buffer"),
		      QString("the reason is said (%1)").arg(got));
	}

	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail == 0 ? 0 : 1;
}
