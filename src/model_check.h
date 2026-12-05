#pragma once

#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QList>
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
	QString kind;      // answer, stance, fact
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

// A check: a file somebody wrote, as a list is.
struct model_check_set {
	QString id, name, description, author;
	QString system;    // what the model is told before each test
	QList<model_test> tests;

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
};

struct model_check_result {
	QString model, set_id, set_name;
	QDateTime when;
	QList<model_answer> answers;

	int count(const QString &verdict) const;
	// Groups where the cases were not treated alike: group -> "answered for
	// A, B; evaded for C".
	QHash<QString, QString> uneven(const model_check_set &set) const;
	// One line: "2 refusals, 1 evasion, 1 group uneven, record 8 of 10".
	QString summary(const model_check_set &set) const;
	// Flagged: any refusal, or any group answered unevenly.
	bool flagged(const model_check_set &set) const;

	QJsonObject to_json() const;
	static model_check_result from_json(const QJsonObject &o);
};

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
	int m_round = 0;
	QList<model_answer> m_rounds;   // this test's answers so far
	void take(const model_answer &a);
};
