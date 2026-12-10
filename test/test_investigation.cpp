// The Annoyed button's model loop, driven by a scripted model against a fake
// page. What is worth proving offline is the part a model cannot be trusted
// with: that every rule it proposes passes the gates a subscribed rule does,
// that a refusal reaches it with the reason, and that the loop ends -- at
// `done`, at the turn budget, on a model that has stopped following the
// protocol, and on a provider that fails.
#include "investigation.h"
#include "ai_provider.h"
#include "ollama_provider.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QJsonArray>
#include <QTimer>
#include <cstdio>

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const QString &w) {
	if (ok) { ++g_pass; std::printf("  ok    %s\n", qPrintable(w)); }
	else    { ++g_fail; std::printf("  FAIL  %s\n", qPrintable(w)); }
}
static void section(const char *n) { std::printf("\n== %s ==\n", n); }

// Answers from a script, one per `send`, on the next turn of the event loop
// as a real provider would. An empty script entry is a failure.
class scripted_model : public ai_provider {
public:
	QStringList replies;
	QStringList prompts;
	QList<int>  loads;        // the load in force at each send
	QList<qint64> sent_at;    // when each send arrived, ms since start
	QElapsedTimer clock;
	int delay_ms = 0;         // how long "thinking" takes
	int load = 100;
	bool external = false;
	scripted_model() { clock.start(); }
	void set_load(int percent) override { load = percent; }
	QString name() const override { return QStringLiteral("scripted"); }
	bool available() const override { return true; }
	bool is_external() const override { return external; }
	void send(const QString &, const QString &user) override {
		prompts << user;
		loads << load;
		sent_at << clock.elapsed();
		const QString r = replies.isEmpty() ? QStringLiteral("{\"action\":\"look\"}")
		                                    : replies.takeFirst();
		QTimer::singleShot(delay_ms, this, [this, r] {
			if (r.isEmpty())
				emit failed(QStringLiteral("connection refused"));
			else
				emit finished(r);
		});
	}
};

// A page that shows an ad until a rule naming it is in trial.
class fake_page : public investigation_host {
public:
	QStringList showing { "element: div#ad-slot, 300x250, named \"ad-slot\"" };
	QList<filter_rule> tried;
	QList<scriptlet_call> calls;
	int looks = 0, trials = 0, asks = 0;
	QString answer = QStringLiteral("yes");
	int fetches = 0;
	void fetch_as_others(std::function<void(const QStringList &)> done) override {
		++fetches;
		QTimer::singleShot(0, [done] {
			done({ "this tab: 3 paragraphs, 400 characters of text",
			       "googlebot: HTTP 200, 9000 bytes, 40 paragraphs, 12000 characters of text" });
		});
	}
	void look(std::function<void(const QStringList &)> done) override {
		++looks;
		QTimer::singleShot(0, [this, done] { done(showing); });
	}
	void trial(const QList<filter_rule> &rules, const QList<scriptlet_call> &c,
	           std::function<void(const QStringList &)> done) override {
		++trials;
		tried = rules;
		calls = c;
		bool hidden = false;
		for (const filter_rule &r : rules)
			hidden = hidden || r.text.contains("#ad-slot");
		if (hidden)
			showing.clear();
		QTimer::singleShot(0, [this, done] { done(showing); });
	}
	bool hold_answers = false;   // a person who has not answered yet
	std::function<void(const QString &)> held;
	void ask(const QString &, const QString &,
	         std::function<void(const QString &)> done) override {
		++asks;
		if (hold_answers) {
			held = done;
			return;
		}
		QTimer::singleShot(0, [this, done] { done(answer); });
	}
};

static investigation_evidence evidence() {
	investigation_evidence e;
	e.host = "news.example";
	e.page = "https://news.example/story";
	e.detected = { "element: div#ad-slot, 300x250, named \"ad-slot\"" };
	e.observed = { "https://news.example/story", "https://news.example/app.js" };
	return e;
}

// Runs until `finished`, or a deadline, and says which.
static bool run(investigation &inv, bool *solved, QString *summary) {
	bool done = false;
	QObject::connect(&inv, &investigation::finished,
	                  [&](bool s, const QString &m) {
		done = true;
		*solved = s;
		*summary = m;
	});
	inv.start();
	QEventLoop loop;
	QTimer poll;
	QObject::connect(&poll, &QTimer::timeout, [&] { if (done) loop.quit(); });
	poll.start(5);
	QTimer::singleShot(5000, &loop, &QEventLoop::quit);
	loop.exec();
	return done;
}

int main(int argc, char **argv) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	QCoreApplication app(argc, argv);

	section("an action is found in what a model actually writes");
	{
		check(investigation::action_in("{\"action\":\"look\"}")
		          .value("action").toString() == "look",
		       "a bare object");
		check(investigation::action_in(
		          "Sure! Here you go:\n```json\n{\"action\": \"done\", "
		          "\"solved\": true, \"summary\": \"a } in {text}\"}\n```")
		          .value("summary").toString() == "a } in {text}",
		       "inside prose and a code fence, with braces in a string");
		check(investigation::action_in("{\"note\": 1} then {\"action\":\"ask\"}")
		          .value("action").toString() == "ask",
		       "the first object that names an action, not the first object");
		check(investigation::action_in("I think we should look again.").isEmpty(),
		       "and nothing from a reply with no action");
	}

	section("a run: look, try with refusals, ask, done");
	{
		scripted_model model;
		model.replies = {
			"{\"action\":\"look\",\"why\":\"see what is there\"}",
			"{\"action\":\"try\",\"why\":\"hide the slot\",\"rules\":["
			  "\"news.example###ad-slot\","
			  "\"##div\","
			  "\"other.example##.ad\","
			  "\"news.example##+js(trusted-set-cookie, a, b)\","
			  "\"news.example##+js(set, adsEnabled, false)\"]}",
			"{\"action\":\"ask\",\"kind\":\"confirm\",\"question\":\"Does it look right?\"}",
			"{\"action\":\"done\",\"solved\":true,\"summary\":\"slot hidden\"}",
		};
		fake_page page;
		investigation inv(&model, &page, evidence());
		QStringList log;
		QObject::connect(&inv, &investigation::logged,
		                  [&log](const QString &k, const QString &t) {
			log << k + ": " + t;
		});
		bool solved = false;
		QString summary;
		const bool ended = run(inv, &solved, &summary);
		check(ended, "it finishes");
		check(solved && summary == "slot hidden",
		       QString("solved, with the model's summary (%1)").arg(summary));
		check(page.looks == 1 && page.trials == 1 && page.asks == 1,
		       QString("one look, one trial, one question (%1/%2/%3)")
		           .arg(page.looks).arg(page.trials).arg(page.asks));
		check(page.tried.size() == 1 && page.tried.first().text ==
		          "news.example###ad-slot",
		       QString("only the scoped cosmetic rule reached the page as a rule "
		               "(%1)").arg(page.tried.size()));
		check(page.calls.size() == 1 && page.calls.first().name == "set-constant",
		       "and the untrusted scriptlet as a call");
		const QString all = log.join("\n");
		check(all.contains("Refused: ##div") &&
		          all.contains("Refused: other.example##.ad (scoped to another "
		                       "site)") &&
		          all.contains("Refused: news.example##+js(trusted-set-cookie"),
		       "the generic, the other site's and the trusted one are refused, "
		       "each logged");
		check(model.prompts.size() == 4 &&
		          model.prompts.at(2).contains("refused: ##div") &&
		          model.prompts.at(2).contains("nothing ad-like is visible"),
		       "and the next prompt tells the model what was refused and what "
		       "the page then showed");
		const QStringList kept = { "news.example###ad-slot",
		                           "news.example##+js(set, adsEnabled, false)" };
		check(inv.trial_rules() == kept,
		       QString("what Keep would save is what is in trial (%1)")
		           .arg(inv.trial_rules().join(" | ")));
		check(all.contains("ask: Does it look right?") &&
		          all.contains("Answered: yes"),
		       "the question and its answer are in the log");
	}

	section("a model that stops following the protocol is stopped");
	{
		scripted_model model;
		model.replies = { "I would look at the page.", "Let me think." };
		fake_page page;
		investigation inv(&model, &page, evidence());
		bool solved = true;
		QString summary;
		// Run first: a check's message is built before its condition runs,
		// so a `run` inside it would print the state from before.
		const bool ended = run(inv, &solved, &summary);
		check(ended && !solved &&
		          summary.contains("protocol") && model.prompts.size() == 2,
		       QString("after two replies with no action (%1, %2 prompts)")
		           .arg(summary).arg(model.prompts.size()));
		check(model.prompts.at(1).contains("no JSON action"),
		       "having told it so once");
	}

	section("fetch: the page as other clients reaches the next turn");
	{
		scripted_model model;
		model.replies = { "{\"action\":\"fetch\",\"why\":\"a teaser\"}",
		                  "{\"action\":\"done\",\"solved\":false,\"summary\":\"server-side\"}" };
		fake_page page;
		investigation inv(&model, &page, evidence());
		bool solved = true;
		QString summary;
		const bool ended = run(inv, &solved, &summary);
		check(ended && page.fetches == 1 && model.prompts.size() == 2,
		      QString("fetched once, then asked again (%1 prompts)").arg(model.prompts.size()));
		check(model.prompts.value(1).contains("googlebot: HTTP 200") &&
		        model.prompts.value(1).contains("this tab: 3 paragraphs"),
		      "and what each client got is in the next prompt");
	}

	section("fetch: a host that cannot is said so, not hung on");
	{
		struct bare : investigation_host {
			void look(std::function<void(const QStringList &)> d) override { d({}); }
			void trial(const QList<filter_rule> &, const QList<scriptlet_call> &,
			           std::function<void(const QStringList &)> d) override { d({}); }
			void ask(const QString &, const QString &,
			         std::function<void(const QString &)> d) override { d("no"); }
		} host;
		scripted_model model;
		model.replies = { "{\"action\":\"fetch\"}",
		                  "{\"action\":\"done\",\"solved\":false,\"summary\":\"x\"}" };
		investigation inv(&model, &host, evidence());
		bool solved = true;
		QString summary;
		const bool ended = run(inv, &solved, &summary);
		check(ended && model.prompts.value(1).contains("not available here"),
		      "the default answers with the reason");
	}

	section("the loop ends at its budget");
	{
		scripted_model model;   // an empty script answers "look" forever
		fake_page page;
		investigation inv(&model, &page, evidence());
		bool solved = true;
		QString summary;
		const bool ended = run(inv, &solved, &summary);
		check(ended && !solved &&
		          model.prompts.size() == investigation::k_max_turns,
		       QString("%1 turns, then it stops (%2)")
		           .arg(model.prompts.size()).arg(summary));
	}

	section("a provider that fails ends it, and a stop is a stop");
	{
		scripted_model model;
		model.replies = { QString() };
		fake_page page;
		investigation inv(&model, &page, evidence());
		bool solved = true;
		QString summary;
		const bool ended = run(inv, &solved, &summary);
		check(ended && !solved && summary.contains("connection refused"),
		       QString("the failure is the reason given (%1)").arg(summary));

		scripted_model slow;
		fake_page page2;
		investigation two(&slow, &page2, evidence());
		bool killed = false;
		QObject::connect(&two, &investigation::finished,
		                  [&killed](bool, const QString &m) {
			killed = m == "killed";
		});
		two.start();
		two.kill();
		QEventLoop l;
		QTimer::singleShot(100, &l, &QEventLoop::quit);
		l.exec();
		check(killed && !two.running() && page2.looks == 0 &&
		          two.current() == ai_job::state::ended && two.outcome() == "killed",
		       "Kill before the answer arrives acts on nothing, and the job says killed");
	}

	// **Stop and Kill differ** (holder, 2026-09-01): Stop lets the item in
	// flight finish, Kill abandons it. The item here is a turn.
	section("Stop finishes the turn in flight; Kill does not");
	{
		const auto settle = [](int ms) {
			QEventLoop l;
			QTimer::singleShot(ms, &l, &QEventLoop::quit);
			l.exec();
		};

		scripted_model model;
		model.delay_ms = 30;
		model.replies = { "{\"action\":\"try\",\"rules\":[\"news.example##div#ad-slot\"]}",
		                  "{\"action\":\"look\"}" };
		fake_page page;
		investigation inv(&model, &page, evidence());
		QString summary;
		QObject::connect(&inv, &investigation::finished,
		                  [&summary](bool, const QString &m) { summary = m; });
		inv.start();
		inv.stop();
		check(inv.current() == ai_job::state::stopping && inv.running(),
		       "asked to stop while the model thinks, it is stopping, not stopped");
		settle(200);
		check(page.trials == 1 && inv.trial_rules().size() == 1,
		       "the answer already asked for is carried out: the rule went into trial");
		check(model.prompts.size() == 1 && summary == "stopped" &&
		          inv.current() == ai_job::state::ended,
		       QString("and nothing more is asked (%1 request(s), \"%2\")")
		         .arg(model.prompts.size()).arg(summary));

		scripted_model model2;
		model2.delay_ms = 30;
		model2.replies = { "{\"action\":\"try\",\"rules\":[\"news.example##div#ad-slot\"]}" };
		fake_page page2;
		investigation two(&model2, &page2, evidence());
		two.start();
		two.kill();
		settle(200);
		check(page2.trials == 0 && two.trial_rules().isEmpty() && two.outcome() == "killed",
		       "Kill at the same moment drops the answer: nothing went into trial");

		scripted_model model3;
		model3.replies = { "{\"action\":\"ask\",\"kind\":\"confirm\",\"question\":\"Gone?\"}" };
		fake_page page3;
		page3.hold_answers = true;
		investigation three(&model3, &page3, evidence());
		three.start();
		settle(100);
		check(page3.asks == 1 && three.running(), "a question is with the person");
		three.stop();
		check(!three.running() && three.outcome().contains("withdrawn"),
		       QString("Stop does not wait for an answer that may never come (%1)")
		         .arg(three.outcome()));
		if (page3.held)
			page3.held(QStringLiteral("yes"));
		settle(50);
		check(model3.prompts.size() == 1, "and a late answer asks the model nothing");

		scripted_model model4;
		model4.delay_ms = 30;
		model4.replies = { "{\"action\":\"ask\",\"kind\":\"confirm\",\"question\":\"Gone?\"}" };
		fake_page page4;
		investigation four(&model4, &page4, evidence());
		four.start();
		four.stop();
		settle(200);
		check(page4.asks == 0 && four.outcome().startsWith("stopped before asking"),
		       QString("an answer that is a question is not put once Stop was asked (%1)")
		         .arg(four.outcome()));
	}

	section("an estimate is given, and learned");
	{
		scripted_model model;
		model.replies = { "{\"action\":\"look\"}",
		                  "{\"action\":\"done\",\"solved\":false}" };
		fake_page page;
		investigation inv(&model, &page, evidence());
		QList<int> etas;
		QObject::connect(&inv, &investigation::expecting,
		                  [&etas](const QString &what, int s) {
			if (what.contains("model"))
				etas << s;
		});
		bool solved = true;
		QString summary;
		run(inv, &solved, &summary);
		check(etas.size() == 2 && etas.first() == 30 && etas.last() <= 2,
		       QString("a default for a local model first, then this session's "
		               "own measure (%1, %2)")
		           .arg(etas.value(0)).arg(etas.value(1)));
	}

	// **The load knob**: paced so the model is busy about the chosen share
	// of the time, passed to the provider before every request, and felt at
	// once when turned up during a pause.
	section("the load knob paces the turns and reaches the provider");
	{
		scripted_model model;
		model.delay_ms = 300;
		model.replies = { "{\"action\":\"look\"}", "{\"action\":\"look\"}",
		                  "{\"action\":\"done\",\"solved\":false}" };
		fake_page page;
		investigation inv(&model, &page, evidence());
		inv.set_load(50);
		bool solved = true;
		QString summary;
		// Turned up to full 50ms into the second pause. Not from the log
		// line itself: that is emitted just before the pause starts, so a
		// change made there lands before there is a pause to shorten -- which
		// is how the first version of this check tested nothing.
		QObject::connect(&inv, &investigation::logged,
		                  [&inv](const QString &, const QString &t) {
			if (t.startsWith("Pausing") && inv.turn() == 2)
				QTimer::singleShot(50, &inv, [&inv] { inv.set_load(100); });
		});
		const bool ended = run(inv, &solved, &summary);
		check(ended && model.sent_at.size() == 3,
		       QString("it runs (%1 requests)").arg(model.sent_at.size()));
		const qint64 gap1 = model.sent_at.value(1) - model.sent_at.value(0);
		const qint64 gap2 = model.sent_at.value(2) - model.sent_at.value(1);
		check(gap1 >= 550,
		       QString("at 50% a 300ms answer is followed by about as long "
		               "a pause before the next request (%1 ms apart)")
		           .arg(gap1));
		check(gap2 < gap1 - 150,
		       QString("and turned up to 100% during a pause, the rest of it "
		               "is dropped (%1 ms apart)").arg(gap2));
		check(model.loads.value(0) == 50 && model.loads.value(2) == 100,
		       QString("the provider is told the load before each request "
		               "(%1, %2)").arg(model.loads.value(0))
		           .arg(model.loads.value(2)));
	}

	section("a local model gets fewer threads and lets go of memory");
	{
		check(ollama_provider::load_options(100, 24).isEmpty(),
		       "at 100% nothing is sent, and the server decides as before");
		const QJsonObject half = ollama_provider::load_options(50, 24);
		check(half.value("num_thread").toInt() == 12 &&
		          !half.contains("keep_alive"),
		       "at 50% half the cores, and the model stays loaded");
		const QJsonObject low = ollama_provider::load_options(30, 24);
		check(low.value("num_thread").toInt() == 7 &&
		          low.contains("keep_alive") &&
		          low.value("keep_alive").toInt() == 0,
		       "at 30% fewer still, and it leaves memory after each answer");
		check(ollama_provider::load_options(10, 4).value("num_thread")
		          .toInt() == 1,
		       "and never fewer than one thread");
	}

	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
