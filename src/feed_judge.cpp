#include "feed_judge.h"

#include "model_check.h"
#include "ollama_provider.h"

#include "ai_provider.h"
#include "ai_job.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>

#include <algorithm>

feed_judge::feed_judge(QObject *parent) : ai_job(parent) {}

void feed_judge::set_ai(ai_provider *ai) {
	if (m_ai)
		disconnect(m_ai, nullptr, this, nullptr);
	m_ai = ai;
	// Six being asked of the old model will never be answered to this one:
	// forgotten, and asked again as they are seen.
	m_asking.clear();
	if (!m_ai) {
		m_queue.clear();
		end(QStringLiteral("no model"));
		return;
	}
	connect(m_ai, &ai_provider::finished, this, [this](const QString &reply) {
		// Only an answer it is waiting for: after Kill the six are dropped,
		// and a reply arriving anyway is not read as theirs.
		if (m_asking.isEmpty())
			return;
		const QHash<int, answer> got = read(reply);
		const QString k = m_asking_key;   // what it was asked about, not what is now
		for (int i = 0; i < m_asking.size(); ++i) {
			const auto a = got.constFind(i + 1);
			if (a == got.cend())
				continue;   // not understood: asked again on a later look
			if (m_answers.size() >= k_kept_max && !m_answers.contains(m_asking.at(i).id))
				m_answers.erase(m_answers.begin());
			m_answers.insert(m_asking.at(i).id, kept{ k, a->hide, a->why.left(300) });
		}
		int left_out = 0;
		for (auto a = got.cbegin(); a != got.cend(); ++a)
			left_out += a->hide ? 1 : 0;
		add_line(QStringLiteral("Asked about %1 stories: %2 to leave out.")
		           .arg(m_asking.size()).arg(left_out));
		set_progress(done() + int(m_asking.size()), total());
		m_asking.clear();
		emit judged();
		next();
	});
	connect(m_ai, &ai_provider::failed, this, [this](const QString &error) {
		if (m_asking.isEmpty())
			return;
		// The model is not answering: what is queued waits for the next look.
		m_asking.clear();
		m_queue.clear();
		end(QStringLiteral("the model failed: ") + error);
	});
	next();   // a run under way goes on with the new model
}

bool feed_judge::usable(QString *why) const {
	if (!m_ai) {
		if (why)
			*why = QStringLiteral("No local model is set up (Settings, AI).");
		return false;
	}
	if (m_ai->is_external()) {
		if (why)
			*why = QStringLiteral("%1 is not on this machine, and your friends' posts are not "
			                      "sent anywhere.").arg(m_ai->name());
		return false;
	}
	// **No taint accepted by default** (holder, 2026-12-05, #model-check):
	// a local model reads the feed only once it has passed Hydra's check
	// for the parties the person counts.
	if (const auto *local = qobject_cast<const ollama_provider *>(m_ai.data()))
		if (!model_check_passes(local->model(), why))
			return false;
	return m_ai->ready(why);
}

QString feed_judge::key(const QString &criteria) {
	return QString::fromLatin1(QCryptographicHash::hash(criteria.simplified().toUtf8(),
	                                                    QCryptographicHash::Sha256).toHex().left(16));
}

void feed_judge::want(const QList<feed_item> &items, const QString &criteria) {
	const QString c = criteria.trimmed();
	if (c.isEmpty() || !usable())
		return;
	if (c != m_criteria) {
		m_criteria = c;
		m_queue.clear();
	}
	const QString k = key(c);
	QSet<QString> queued;
	for (const feed_item &it : std::as_const(m_queue))
		queued.insert(it.id);
	for (const feed_item &it : std::as_const(m_asking))
		queued.insert(it.id);
	QList<feed_item> newest = items;
	std::sort(newest.begin(), newest.end(), [](const feed_item &a, const feed_item &b) { return a.when > b.when; });
	int added = 0;
	for (const feed_item &it : std::as_const(newest)) {
		if (added >= k_per_look)
			break;
		const auto have = m_answers.constFind(it.id);
		if ((have != m_answers.cend() && have->criteria_key == k) || queued.contains(it.id))
			continue;
		m_queue << it;
		++added;
	}
	if (added == 0)
		return;
	switch (current()) {
	case state::running:
		set_progress(done(), total() + added);
		next();
		return;
	case state::stopping:
	case state::queued:
		return;   // stopping drops them; queued counts them when it begins
	default:
		if (m_jobs)
			m_jobs->add(this);
		else
			run();
	}
}

void feed_judge::begin() {
	set_progress(0, int(m_queue.size()));
	next();
}

void feed_judge::wind_down() {
	if (m_asking.isEmpty())
		next();   // nothing in flight: ends it here
}

void feed_judge::abandon() {
	if (m_ai && !m_asking.isEmpty())
		m_ai->cancel();
	m_asking.clear();
	m_queue.clear();
}

void feed_judge::next() {
	if (!m_asking.isEmpty())
		return;
	if (current() != state::running && current() != state::stopping)
		return;
	if (stopping()) {
		const int left = int(m_queue.size());
		m_queue.clear();
		end(left ? QStringLiteral("stopped; %1 not asked about").arg(left)
		         : QStringLiteral("stopped"));
		return;
	}
	if (m_queue.isEmpty()) {
		end(QStringLiteral("asked about %1 stories").arg(done()));
		return;
	}
	QString why;
	if (!usable(&why)) {
		m_queue.clear();
		end(why);
		return;
	}
	m_asking = m_queue.mid(0, k_batch);
	m_queue = m_queue.mid(k_batch);
	m_asking_key = key(m_criteria);
	m_ai->send(system_prompt(m_criteria), user_prompt(m_asking));
}

QHash<QString, QString> feed_judge::hides(const QString &criteria) const {
	QHash<QString, QString> out;
	const QString c = criteria.trimmed();
	if (c.isEmpty())
		return out;
	const QString k = key(c);
	for (auto it = m_answers.cbegin(); it != m_answers.cend(); ++it)
		if (it->criteria_key == k && it->hide)
			out.insert(it.key(), it->why);
	return out;
}

QString feed_judge::system_prompt(const QString &criteria) {
	return QStringLiteral(
	  "You sort a person's social media feed. They want these left out:\n\n%1\n\n"
	  "For each numbered story you are given, decide whether it is one of those. "
	  "Leave a story in when unsure: hiding a friend's post wrongly is worse than "
	  "showing one more. Answer with JSON only, an array with one object per story: "
	  "[{\"n\": 1, \"hide\": true, \"why\": \"a few words\"}, ...]. "
	  "\"why\" says, in the person's terms, what about the story matched; empty when "
	  "not hidden.").arg(criteria.trimmed().left(2000));
}

QString feed_judge::user_prompt(const QList<feed_item> &batch) {
	QStringList parts;
	for (int i = 0; i < batch.size(); ++i) {
		const feed_item &it = batch.at(i);
		QString s = QStringLiteral("Story %1. From: %2").arg(i + 1).arg(it.author.isEmpty() ? QStringLiteral("unknown") : it.author);
		const QString to = it.extra.value(QLatin1String("to")).toString();
		if (!to.isEmpty())
			s += QStringLiteral(", posted in: ") + to;
		const QString kind = feed_filter::kind_of(it);
		if (!kind.isEmpty())
			s += QStringLiteral(" (") + kind + QLatin1Char(')');
		s += QStringLiteral("\nWords: ") + (it.text.isEmpty() ? QStringLiteral("(none)") : it.text.left(k_words_max));
		const QJsonObject link = it.extra.value(QLatin1String("link")).toObject();
		if (!link.isEmpty())
			s += QStringLiteral("\nLinks to: %1 %2").arg(feed_filter::domain_of(it),
			                                             link.value(QLatin1String("title")).toString().left(200));
		parts << s;
	}
	return parts.join(QStringLiteral("\n\n"));
}

QHash<int, feed_judge::answer> feed_judge::read(const QString &reply) {
	QHash<int, answer> out;
	const int from = reply.indexOf(QLatin1Char('[')), to = reply.lastIndexOf(QLatin1Char(']'));
	if (from < 0 || to <= from)
		return out;
	const QJsonArray a = QJsonDocument::fromJson(reply.mid(from, to - from + 1).toUtf8()).array();
	for (const QJsonValue &v : a) {
		const QJsonObject o = v.toObject();
		const int n = o.value(QLatin1String("n")).toInt();
		const QJsonValue hide = o.value(QLatin1String("hide"));
		if (n <= 0 || !hide.isBool())
			continue;
		out.insert(n, answer{ hide.toBool(), o.value(QLatin1String("why")).toString().simplified() });
	}
	return out;
}

QJsonObject feed_judge::to_json() const {
	QJsonObject o;
	for (auto it = m_answers.cbegin(); it != m_answers.cend(); ++it)
		o.insert(it.key(), QJsonObject{ { "k", it->criteria_key }, { "h", it->hide }, { "w", it->why } });
	return o;
}

void feed_judge::from_json(const QJsonObject &o) {
	m_answers.clear();
	for (auto it = o.begin(); it != o.end() && m_answers.size() < k_kept_max; ++it) {
		const QJsonObject a = it.value().toObject();
		m_answers.insert(it.key(), kept{ a.value("k").toString(), a.value("h").toBool(),
		                                 a.value("w").toString().left(300) });
	}
}
