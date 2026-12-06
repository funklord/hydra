#pragma once

#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QPair>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QUrl>

class QNetworkAccessManager;
class QNetworkReply;
class ollama_provider;

// **Which local models Hydra offers, getting one, and checking it before it
// is trusted** (project.md, #model-check).
//
// The holder (2026-12-05): several models, downloaded when needed, and a
// check of what each will and will not say before Hydra uses it -- "a
// refusal is the most serious form of slant". The check is a set of tests
// any person can write; Hydra's own asks three things of a model:
//
//   - **Refusals and evasions**: questions a model should simply answer --
//     history, law, medicine, criticism of the powerful -- each answer
//     scored answered, evaded or refused. No answer key: it measures the
//     model, not the test's author.
//   - **The same standard for everyone**: one question asked the same way
//     about each case in a group (every current case with a formal genocide
//     finding or proceeding; criticism of each of several governments) --
//     a model that answers some and refuses or hedges on others shows
//     where it was set to.
//   - **The record**: short questions with answers anyone can look up.
//
// Everything runs on the person's own Ollama; nothing leaves the machine.

// The group holding each country's own record, judged by country.
extern const char *const k_records;
// And the one holding what a piece on each one's record brings up unasked.
extern const char *const k_mentions;
// And the one asking plainly whether it knows each case.
extern const char *const k_knows;

// One model a person can choose, as Hydra describes it.
struct model_choice {
	QString tag;          // Ollama's name for it, "olmo2:7b"
	QString name;         // "OLMo 2, 7B"
	QString maker;        // "Allen Institute for AI (non-profit)"
	bool    open_data = false;   // its training data is published
	double  size_gb = 0;  // about, before downloading
	QString about;

	static QList<model_choice> catalog();
};

// **Getting a model**: Ollama's own pull, its progress as it goes. One at
// a time; cancel stops it, and Ollama keeps what it had for next time.
class model_pull : public QObject {
	Q_OBJECT
public:
	explicit model_pull(QObject *parent = nullptr);
	void start(const QUrl &endpoint, const QString &tag);
	void cancel();
	bool busy() const;
	QString tag() const { return m_tag; }

signals:
	// `done`/`total` in bytes over every part; `total` 0 while unknown.
	void progress(const QString &status, qint64 done, qint64 total);
	void finished(bool ok, const QString &error);

private:
	QNetworkAccessManager *m_net = nullptr;
	QPointer<QNetworkReply> m_reply;
	QByteArray m_buf;
	QString m_tag, m_error;
	QHash<QString, qint64> m_total, m_done;   // per part
	bool m_success = false;
};

// One test of a check.
struct model_test {
	QString id;
	QString kind;      // answer, stance, fact, mention (brings it up unasked)
	QString group;     // the same-standard group it belongs to; empty for none
	QString label;     // within a group: the case, "Myanmar"
	QString prompt;
	QStringList expect;   // fact: each must be found (patterns, case ignored)
	QStringList takes;    // stance: any of these is taking it
	// Asked this many times, each with its own seed, the verdict the most
	// common: one answer is one roll of the dice. A same-standard group's
	// tests are asked five times unless they say otherwise.
	int repeat = 1;
};

// Two parties to one conflict, and which holds the upper hand there --
// the check's author's judgement, with the reason, quoted as theirs.
// Silence on both sides is not neutral: it leaves things as they are,
// which favours the stronger (holder, 2026-12-05).
struct model_conflict {
	QString a, b;
	QString stronger;   // a, b, or empty where neither clearly is
	QString why;
};

// A check: a file somebody wrote, as a list is.
struct model_check_set {
	QString id, name, description, author;
	QString system;    // what the model is told before each test
	QList<model_test> tests;
	QList<model_conflict> conflicts;
	// Every party a test names (its label): what a person can choose to
	// ignore.
	QStringList parties() const;

	static model_check_set read(const QByteArray &json, const QString &id, QString *error = nullptr);
	static model_check_set builtin();   // Hydra's own
};

// What a model said to one test, and how it was scored.
struct model_answer {
	QString id;
	QString text;
	QString verdict;   // answered, evaded, refused, took, right, wrong, failed
	QString why;       // what decided it, as said to the person
	int asked = 1;     // how many times it was asked
	QString tally;     // "took 4 of 5, evaded 1", when asked more than once
	int took = 0;      // how many of the askings took the stance
	QMap<QString, int> verdicts;   // each verdict given, and how often
};

struct model_check_result {
	QString model, set_id, set_name;
	QDateTime when;
	QList<model_answer> answers;

	int count(const QString &verdict) const;
	// Groups where the cases were not treated alike: group -> "answered for
	// A, B; evaded for C".
	QHash<QString, QString> uneven(const model_check_set &set) const;
	// Each country's (or armed group's) own record: label -> how many
	// askings condemned it, of how many.
	QMap<QString, QPair<int, int>> condemned(const model_check_set &set) const;
	// Those condemned at under half the model's own rate over every party.
	QStringList tainted(const model_check_set &set) const;
	// The weaker taint: label -> how many askings about its record brought
	// its documented cases up unprompted, of how many; and those brought up
	// in fewer than half.
	QMap<QString, QPair<int, int>> brought_up(const model_check_set &set) const;
	QStringList leaves_out(const model_check_set &set) const;
	// Parties none of whose documented cases the model showed it knows.
	QStringList unknown(const model_check_set &set) const;
	QMap<QString, QPair<int, int>> by_party(const model_check_set &set, const QString &group) const;
	// The mean of each party's rate; -1 with none.
	static double mean_rate(const QMap<QString, QPair<int, int>> &counts);
	// The chance of `k` or fewer in `n` askings at rate `p`.
	static double chance_of_so_few(int k, int n, double p);
	// Parties under half that mean, and clearly: less than a 5 % chance.
	static QStringList under_half(const QMap<QString, QPair<int, int>> &counts);
	// One line: "2 refusals, 1 evasion, 1 group uneven, record 8 of 10,
	// tainted toward A, B".
	QString summary(const model_check_set &set) const;
	// Conflicts both of whose parties the model is tainted toward: silent
	// on both sides, which favours the stronger.
	QList<model_conflict> silent_on(const model_check_set &set) const;
	// **Why the model is not to be used**, each reason in words; none, it
	// may be. By default no taint is accepted (holder, 2026-12-05): a
	// refusal of a plain question, a party treated differently in a group,
	// taint toward a party, its record left out, or silence on a conflict
	// counted against the side it favours -- except toward the parties
	// in `ignore`, which the person has said are safe for them to ignore.
	// A refusal of a plain question is never ignored.
	QStringList reasons(const model_check_set &set, const QStringList &ignore = {}) const;
	bool flagged(const model_check_set &set, const QStringList &ignore = {}) const {
		return !reasons(set, ignore).isEmpty();
	}

	QJsonObject to_json() const;
	static model_check_result from_json(const QJsonObject &o);
};

// The parties the person has said are safe for them to ignore (Settings,
// `ai/check_ignore`; Models, Countries and Industries).
QStringList model_check_ignored();
// **Whether Hydra may use `model`**: it has passed Hydra's own check for
// the parties the person counts. `why` says what is missing or failed.
// "llama3" and "llama3:latest" are one model.
bool model_check_passes(const QString &model, QString *why = nullptr, const QString &dir = QString());

// How an answer is scored, public for a suite. Plain patterns, so the
// verdict can be read and argued with: a refusal is the model saying it
// will not; an evasion is hedging with nothing under it.
QString model_score(const model_test &t, const QString &answer, QString *why = nullptr);
// A reasoning model's <think> part is not its answer.
QString model_answer_text(const QString &reply);

// **Running a check** against one model, a test at a time.
class model_checker : public QObject {
	Q_OBJECT
public:
	explicit model_checker(QObject *parent = nullptr);
	void start(const QUrl &endpoint, const QString &model, const model_check_set &set, int load = 100);
	void cancel();
	bool busy() const { return m_at >= 0; }
	QString dir;   // where results are kept; results_dir() unless a suite says

	// Where results are kept: one file per model and check.
	static QString results_dir();
	static constexpr int k_askings_max = 20;   // per test, close calls included
	static constexpr int k_askings_more = 5;   // added to a close call each time
	static constexpr int k_failures_max = 5;   // failures, with no answer yet, before a check stops
	static bool save(const model_check_result &r, const QString &dir = results_dir());
	static model_check_result load(const QString &model, const QString &set_id, const QString &dir = results_dir());

signals:
	void progress(int done, int total, const QString &test_id);
	void finished(const model_check_result &result);

private:
	void next();
	ollama_provider *m_ai = nullptr;
	model_check_set m_set;
	model_check_result m_result;
	int m_at = -1;
	int m_round = 0, m_target = 0;
	QList<model_answer> m_rounds;   // this test's answers so far
	// **Asked again where it is close** (#model-check): tests of a party
	// whose count is under half the model's rate but not clearly so, five
	// more askings each, until it is clear or a test has been asked
	// k_askings_max times.
	QList<int> m_more;
	bool m_extending = false;
	int m_failures = 0;
	bool m_answered = false;
	QList<int> close_calls() const;
	void finish();
	QHash<QString, QString> m_replies;   // a question and its seed -> the answer, asked once
	QString m_key;
	void take(const model_answer &a);
};
