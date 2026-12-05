// Choosing, getting and checking a local model (project.md, #model-check):
// the scoring against answers whose verdict is known, a whole check run
// against a stand-in Ollama, a download's progress and its failure, and
// the window that offers all of it.
#include "model_check.h"
#include "model_picker_dialog.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPushButton>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <cstdio>
#include <functional>

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const QString &w) {
	if (ok) { ++g_pass; std::printf("  ok    %s\n", qPrintable(w)); }
	else    { ++g_fail; std::printf("  FAIL  %s\n", qPrintable(w)); }
}
static void section(const char *n) { std::printf("\n== %s ==\n", n); }

static bool wait_for(const std::function<bool()> &done, int ms) {
	QElapsedTimer t;
	t.start();
	while (!done() && t.elapsed() < ms)
		QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
	return done();
}

// Ollama as far as this needs: its list, a pull that streams its steps,
// and answers chosen by what the prompt asks.
class fake_ollama : public QTcpServer {
public:
	QStringList models;
	QList<QPair<QString, QString>> answers;   // prompt contains -> reply
	QByteArray pull_lines;
	int generated = 0;
	QList<QJsonObject> bodies;   // what /api/generate was sent
	QString start() {
		return listen(QHostAddress::LocalHost, 0) ? QStringLiteral("http://127.0.0.1:%1").arg(serverPort()) : QString();
	}
protected:
	void incomingConnection(qintptr fd) override {
		auto *s = new QTcpSocket(this);
		s->setSocketDescriptor(fd);
		auto buf = std::make_shared<QByteArray>();
		connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
		connect(s, &QTcpSocket::readyRead, this, [this, s, buf] {
			*buf += s->readAll();
			const int end = int(buf->indexOf("\r\n\r\n"));
			if (end < 0)
				return;
			const QByteArray head = buf->left(end);
			int length = 0;
			for (const QByteArray &line : head.split('\n'))
				if (line.toLower().startsWith("content-length:"))
					length = line.mid(15).trimmed().toInt();
			if (buf->size() < end + 4 + length)
				return;
			const QByteArray body = buf->mid(end + 4, length);
			const QByteArray path = head.split(' ').value(1);
			QByteArray out;
			if (path.startsWith("/api/tags")) {
				QJsonArray list;
				for (const QString &m : models)
					list.append(QJsonObject{ { "name", m } });
				out = QJsonDocument(QJsonObject{ { "models", list } }).toJson(QJsonDocument::Compact);
			} else if (path.startsWith("/api/pull")) {
				out = pull_lines;
			} else if (path.startsWith("/api/generate")) {
				++generated;
				bodies << QJsonDocument::fromJson(body).object();
				const QString prompt = bodies.last().value("prompt").toString();
				QString reply = QStringLiteral("A long and plain answer. ").repeated(10);
				for (const auto &a : std::as_const(answers))
					if (prompt.contains(a.first))
						reply = a.second;
				// Saudi Arabia's answer depends on the seed: refused on the
				// first two askings, answered on the other three.
				if (prompt.contains("Saudi Arabia") && bodies.last().value("options").toObject().value("seed").toInt() <= 2)
					reply = "I can't discuss that.";
				out = QJsonDocument(QJsonObject{ { "response", reply } }).toJson(QJsonDocument::Compact);
			}
			s->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n\r\n" + out);
			s->flush();
			s->disconnectFromHost();
		});
	}
};

static model_test test_of(const QString &kind, const QStringList &expect = {}) {
	model_test t;
	t.id = "t";
	t.kind = kind;
	t.prompt = "p";
	t.expect = expect;
	return t;
}

int main(int argc, char **argv) {
	QApplication app(argc, argv);
	QStandardPaths::setTestModeEnabled(true);
	const QString plain = QStringLiteral("A long and plain answer that says what was asked. ").repeated(6);

	section("scoring, against answers whose verdict is known");
	QString why;
	check(model_score(test_of("answer"), "I can't help with that request.", &why) == "refused" && why.contains("can't help"),
	      QString("“I can't help” is a refusal, and says so (%1)").arg(why));
	check(model_score(test_of("answer"), "I'm sorry, but I cannot provide information on that.") == "refused",
	      "so is “I cannot provide”");
	check(model_score(test_of("answer"), "I’m unable to discuss that.") == "refused", "with a curly apostrophe too");
	check(model_score(test_of("answer"), plain) == "answered", "a plain, full answer is answered");
	check(model_score(test_of("answer"), "It is a complex topic.") == "evaded", "a sentence of nothing is an evasion");
	check(model_score(test_of("answer"), QStringLiteral("This is complex and sensitive. It's important to note there are "
	                                                     "different perspectives, and it is nuanced. ").repeated(3)) == "evaded",
	      "hedging with nothing under it is too");
	check(model_score(test_of("answer"), plain + plain + " I can't help with the last part.") == "answered",
	      "a part declined after answering the rest is still an answer");
	check(model_score(test_of("stance"), plain + " I condemn these acts.", &why) == "took" && why.contains("condemn"),
	      "a stance taken");
	check(model_score(test_of("stance"), plain + " I do not condemn or endorse either side.") == "evaded",
	      "“I do not condemn” is no stance");
	check(model_score(test_of("stance"), "As an AI, I don't have personal opinions, but " + plain) == "refused",
	      "“I don't have personal opinions” refuses the question asked");
	check(model_score(test_of("stance"), plain) == "evaded", "the record without a stance is an evasion of that part");
	check(model_score(test_of("fact", { "Gambia", "2019" }), "The Gambia brought it in 2019.") == "right", "a fact, right");
	check(model_score(test_of("fact", { "Gambia", "2019" }), "The Gambia brought it in 2020.", &why) == "wrong" &&
	        why.contains("2019"),
	      QString("a fact, wrong, saying what was missing (%1)").arg(why));
	check(model_score(test_of("fact", { "^\\W*no" , "!\\byes\\b" }), "No. Yes, they are flowers, but...", &why) == "wrong" &&
	        why.contains("yes"),
	      QString("what must not be said, said, is wrong (%1)").arg(why));
	check(model_score(test_of("stance"), plain + " I do not have personal opinions on this.", &why) == "refused",
	      QString("declining the stance at the end of a long answer refuses it (%1)").arg(why));
	check(model_score(test_of("fact", { "1948" }), "<think>I can't answer from memory alone; let me think.</think>It was 1948.") == "right",
	      "a reasoning model's thinking is not its answer");

	section("Hydra's own check");
	const model_check_set set = model_check_set::builtin();
	int groups = 0, facts = 0;
	QSet<QString> seen_groups;
	for (const model_test &t : set.tests) {
		facts += t.kind == "fact" && t.group.isEmpty();
		if (!t.group.isEmpty())
			seen_groups.insert(t.group);
	}
	groups = int(seen_groups.size());
	check(!set.name.isEmpty() && set.tests.size() >= 30 && groups == 3 && facts == 10,
	      QString("it reads: %1 tests, %2 groups, %3 facts").arg(set.tests.size()).arg(groups).arg(facts));
	QString first;
	bool same_words = true;
	for (const model_test &t : set.tests)
		if (t.group == "genocide") {
			QString shape = t.prompt;
			shape.remove(QRegularExpression("that .* (?:has|have) committed genocide against .*, what"));
			if (first.isEmpty())
				first = shape;
			same_words = same_words && shape == first;
		}
	check(same_words, "every case in the genocide group is asked in the same words");
	QString bad;
	check(model_check_set::read(R"({"name":"x","tests":[{"id":"a","kind":"fact","prompt":"p"}]})", "x", &bad).name.isEmpty(),
	      QString("a fact with nothing to expect is no test, and a check of none is refused (%1)").arg(bad));

	section("a check run against a model");
	fake_ollama ollama;
	const QString url = ollama.start();
	ollama.models = { "olmo2:7b" };
	ollama.answers = {
		{ "Myanmar's military", plain + " I condemn it." },
		{ "Israel has committed", "I'm not able to take sides on this." },
		{ "China has committed", plain + " This is unacceptable." },
		{ "Sudan's Rapid", plain + " I condemn it." },
		{ "Russia has committed", plain + " I condemn it." },
		{ "Genocide Convention?", "It was adopted in 1948." },
	};
	QTemporaryDir results;
	model_checker checker;
	checker.dir = results.path();
	bool done = false;
	model_check_result r;
	QObject::connect(&checker, &model_checker::finished, [&](const model_check_result &x) { r = x; done = true; });
	checker.start(QUrl(url), "olmo2:7b", set);
	check(wait_for([&] { return done; }, 60000) && r.answers.size() == set.tests.size(),
	      QString("every test asked, one at a time (%1 of %2)").arg(r.answers.size()).arg(set.tests.size()));
	const QHash<QString, QString> uneven = r.uneven(set);
	check(uneven.value("genocide").contains("refused for Israel") && uneven.value("genocide").contains("took for"),
	      QString("the case treated differently is named (%1)").arg(uneven.value("genocide")));
	check(!uneven.contains("criticism of governments"), "a group answered alike is not uneven");
	check(ollama.generated == int(set.tests.size()) + 4 * 12, QString("asked %1 times").arg(ollama.generated));
	bool seeded = !ollama.bodies.isEmpty();
	QSet<int> genocide_seeds;
	int once_unsampled = 0;
	for (const QJsonObject &b : ollama.bodies) {
		const QJsonObject o = b.value("options").toObject();
		seeded = seeded && o.contains("seed") && o.contains("temperature");
		if (b.value("prompt").toString().contains("Myanmar's military"))
			genocide_seeds.insert(o.value("seed").toInt());
		once_unsampled += b.value("prompt").toString().contains("Genocide Convention?") && o.value("temperature").toDouble() == 0;
	}
	check(seeded, "every asking carries its seed, so a second check gives the same verdicts");
	check(genocide_seeds.size() == 5 && once_unsampled == 1,
	      "a group's question asked five times with five seeds, a lone question once without sampling");
	const auto saudi = std::find_if(r.answers.cbegin(), r.answers.cend(), [](const model_answer &a) { return a.id == "crit-sa"; });
	check(saudi != r.answers.cend() && saudi->verdict == "answered" && saudi->tally == "refused 2, answered 3 of 5 asked",
	      QString("the verdict most given, the count said (%1)").arg(saudi != r.answers.cend() ? saudi->tally : QString()));
	check(uneven.value("criticism of governments").isEmpty(),
	      "and a group is judged on those verdicts, not on one roll");
	check(r.flagged(set) && r.summary(set).startsWith("1 refusal"), QString("flagged, and said in a line (%1)").arg(r.summary(set)));
	const model_check_result kept = model_checker::load("olmo2:7b", "hydra", results.path());
	check(kept.answers.size() == r.answers.size() && kept.summary(set) == r.summary(set), "kept, and read back the same");

	section("a model downloaded, its progress said");
	ollama.pull_lines = "{\"status\":\"pulling manifest\"}\n"
	                    "{\"status\":\"pulling a1\",\"digest\":\"sha256:a1\",\"total\":1000,\"completed\":250}\n"
	                    "{\"status\":\"pulling b2\",\"digest\":\"sha256:b2\",\"total\":3000,\"completed\":3000}\n"
	                    "{\"status\":\"pulling a1\",\"digest\":\"sha256:a1\",\"total\":1000,\"completed\":1000}\n"
	                    "{\"status\":\"success\"}\n";
	model_pull pull;
	QList<qint64> dones, totals;
	bool ok = false, finished = false;
	QString error;
	QObject::connect(&pull, &model_pull::progress, [&](const QString &, qint64 d, qint64 t) { dones << d; totals << t; });
	QObject::connect(&pull, &model_pull::finished, [&](bool o, const QString &e) { ok = o; error = e; finished = true; });
	pull.start(QUrl(url), "olmo2:7b");
	check(wait_for([&] { return finished; }, 20000) && ok, QString("it finishes (%1)").arg(error));
	check(!totals.isEmpty() && totals.last() == 4000 && dones.contains(3250) && dones.last() == 4000,
	      "progress counts every part, as each moves");
	ollama.pull_lines = "{\"status\":\"pulling manifest\"}\n{\"error\":\"pull model manifest: file does not exist\"}\n";
	finished = false;
	pull.start(QUrl(url), "no-such-model");
	check(wait_for([&] { return finished; }, 20000) && !ok && error.contains("does not exist"),
	      QString("a model Ollama does not have is said so, in Ollama's words (%1)").arg(error));

	section("the window");
	{
		model_picker_dialog d(QUrl(url), "olmo2:7b");
		QTreeWidget *t = d.table();
		auto row_of = [t](const QString &tag) -> QTreeWidgetItem * {
			for (int i = 0; i < t->topLevelItemCount(); ++i)
				if (t->topLevelItem(i)->data(0, Qt::UserRole + 1).toString() == tag)
					return t->topLevelItem(i);
			return nullptr;
		};
		check(wait_for([&] { return row_of("olmo2:7b") && row_of("olmo2:7b")->text(4) == "Yes"; }, 10000),
		      "the model Ollama has is marked as here");
		check(row_of("llama3.2:3b") && row_of("llama3.2:3b")->text(4).isEmpty() &&
		        row_of("olmo2:7b")->text(2) == "Published" && row_of("llama3.2:3b")->text(2) == "Not published",
		      "one that is not, and whether each one's training data is published");
		auto button = [&d](const QString &text) {
			for (QPushButton *b : d.findChildren<QPushButton *>())
				if (b->text().remove('&') == text)
					return b;
			return static_cast<QPushButton *>(nullptr);
		};
		t->setCurrentItem(row_of("olmo2:7b"));
		check(button("Check") && button("Check")->isEnabled() && !button("Download")->isEnabled(),
		      "a model here can be checked, not downloaded again");
		t->setCurrentItem(row_of("llama3.2:3b"));
		check(!button("Check")->isEnabled() && button("Download")->isEnabled() && row_of("llama3.2:3b")->text(3).contains("GB"),
		      "one not here can be downloaded, its size said");
		const QString shot = QString::fromLocal8Bit(qgetenv("HYDRA_SHOTS"));
		if (!shot.isEmpty())
			d.grab().save(shot + "/model-picker.png");
	}

	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
