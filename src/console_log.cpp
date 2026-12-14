#include "console_log.h"

#include <QRegularExpression>

QString console_log::safe(const QString &line) {
	static const QRegularExpression payload(QStringLiteral("(data:[^,\\s'\"]{0,100},)([^\\s'\")]+)"));
	QString out;
	qsizetype from = 0;
	auto it = payload.globalMatch(line);
	while (it.hasNext()) {
		const QRegularExpressionMatch m = it.next();
		out += line.mid(from, m.capturedStart(2) - from);
		out += QStringLiteral("<%1 chars>").arg(m.capturedLength(2));
		from = m.capturedEnd(2);
	}
	out += line.mid(from);
	if (out.size() > 500)
		out = out.left(500) + QStringLiteral("... <%1 chars more>").arg(out.size() - 500);
	return out;
}

bool console_log::repeats::next(const QString &line, QString *print) {
	if (line != m_last) {
		m_last = line;
		m_count = 1;
		*print = line;
		return true;
	}
	++m_count;
	if ((m_count & (m_count - 1)) != 0)
		return false;
	*print = line + QStringLiteral(" (%1 times)").arg(m_count);
	return true;
}
