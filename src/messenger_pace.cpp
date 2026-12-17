#include "messenger_pace.h"

#include <QFile>
#include <QRandomGenerator>
#include <QSaveFile>

#include <algorithm>

namespace {
constexpr qint64 k_hour = 3600;
}

void messenger_pace::keep_in(const QString &file) {
	m_file = file;
	QFile f(file);
	if (!f.open(QIODevice::ReadOnly))
		return;   // none yet
	const qint64 now = QDateTime::currentSecsSinceEpoch();
	for (const QByteArray &row : f.read(64 * 1024).split('\n')) {
		bool ok = false;
		const qint64 at = row.trimmed().toLongLong(&ok);
		// One from the future -- the clock was set back -- counts as now,
		// so that it neither blocks for ever nor is forgotten.
		if (ok && at > now - k_hour)
			m_asks << std::min(at, now);
	}
	std::sort(m_asks.begin(), m_asks.end());
	qInfo("messenger: %d asks of Facebook in the last hour, of %d allowed", int(m_asks.size()), per_hour);
}

int messenger_pace::in_the_hour(const QDateTime &now) const {
	const qint64 since = now.toSecsSinceEpoch() - k_hour;
	return int(std::count_if(m_asks.begin(), m_asks.end(), [since](qint64 at) { return at > since; }));
}

QDateTime messenger_pace::free_at(const QDateTime &now) const {
	if (in_the_hour(now) < per_hour)
		return {};
	// When the one that is `per_hour` back leaves the hour.
	return QDateTime::fromSecsSinceEpoch(m_asks.at(m_asks.size() - per_hour) + k_hour, Qt::UTC);
}

void messenger_pace::asked(const QDateTime &now) {
	const qint64 at = now.toSecsSinceEpoch();
	m_asks << at;
	while (!m_asks.isEmpty() && m_asks.first() <= at - k_hour)
		m_asks.removeFirst();
	if (m_file.isEmpty())
		return;
	QByteArray out;
	for (const qint64 a : std::as_const(m_asks))
		out += QByteArray::number(a) + '\n';
	QSaveFile f(m_file);
	if (!f.open(QIODevice::WriteOnly) || f.write(out) != out.size() || !f.commit())
		qWarning("messenger: the tally of asks could not be kept in %s: %s; counted in memory only",
		         qPrintable(m_file), qPrintable(f.errorString()));
}

int messenger_pace::delay_ms() const {
	return max_delay_ms > min_delay_ms ? QRandomGenerator::global()->bounded(min_delay_ms, max_delay_ms)
	                                   : min_delay_ms;
}
