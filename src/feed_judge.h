#pragma once

#include "ai_job.h"
#include "feed_filter.h"

#include <QHash>
#include <QObject>
#include <QPointer>

class ai_provider;
class ai_job_queue;

// A local model reading the feed against the person's own words (project.md,
// #feed-judge): "leave out posts about politics, and anything selling
// something", in plain language, and each story judged by it, with the
// model's own reason shown under Filtered.
//
// **Only a model on this machine, and refused otherwise.** The stories are
// the person's friends' posts; the browser's AI setting may name a cloud
// service for other jobs, and that is not consent to send these. A provider
// whose `is_external()` says anything leaves is not used at all, and the
// filters say so.
//
// **Bounded and paced**: six stories a request, one request at a time, the
// newest unjudged first and at most sixty asked per look; every answer
// kept, by story, for the criteria it was given -- new words make every
// answer stale, and the model is asked again only as stories are seen.
//
// **A background job in the AI queue** (#ai-jobs): each look's stories are a
// run, six to an item. Stop lets the six being asked about finish and drops
// the rest -- they are asked again as they are seen -- and Kill drops the
// six as well. Nothing is lost by either, so nothing is persisted for a
// restart: answers are kept as they come.
class feed_judge : public ai_job {
	Q_OBJECT
public:
	explicit feed_judge(QObject *parent = nullptr);

	// Where it waits its turn. None: it runs at once, as in a suite.
	void set_queue(ai_job_queue *queue) { m_jobs = queue; }
	QString title() const override { return QStringLiteral("Judging the feed"); }

	// The model to ask; null, or one that is not local, and nothing is.
	void set_ai(ai_provider *ai);
	bool usable(QString *why = nullptr) const;

	// Ask about whichever of `items` have no answer for `criteria` yet.
	void want(const QList<feed_item> &items, const QString &criteria);

	// What the model said to leave out, for the criteria now in force: by
	// story id, its reason.
	QHash<QString, QString> hides(const QString &criteria) const;
	int answered() const { return int(m_answers.size()); }
	bool busy() const { return active(); }

	QJsonObject to_json() const;
	void from_json(const QJsonObject &o);

	// The request, and the reading of its answer; pure, for a suite.
	static QString system_prompt(const QString &criteria);
	static QString user_prompt(const QList<feed_item> &batch);
	// Story index (from 1) -> {hide, why}. Anything not understood is left
	// out of the result rather than guessed.
	struct answer { bool hide = false; QString why; };
	static QHash<int, answer> read(const QString &reply);

	static constexpr int k_batch = 6;
	static constexpr int k_per_look = 60;
	static constexpr int k_kept_max = 3000;
	static constexpr int k_words_max = 700;

signals:
	void judged();

protected:
	void begin() override;
	void wind_down() override;
	void abandon() override;

private:
	void next();
	static QString key(const QString &criteria);

	QPointer<ai_provider> m_ai;
	QPointer<ai_job_queue> m_jobs;
	struct kept { QString criteria_key; bool hide = false; QString why; };
	QHash<QString, kept> m_answers;       // story id ->
	QList<feed_item> m_queue;
	QList<feed_item> m_asking;
	QString m_criteria;
	QString m_asking_key;
};
