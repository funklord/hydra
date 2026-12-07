#include "memory_pressure.h"

#include <QList>

namespace memory_pressure {

// The kB figure after `key:` on its own line, or -1.
static qint64 field(const QByteArray &text, const QByteArray &key) {
	for (const QByteArray &line : text.split('\n')) {
		if (!line.startsWith(key) || line.size() <= key.size() || line.at(key.size()) != ':')
			continue;
		const QList<QByteArray> parts = line.mid(key.size() + 1).simplified().split(' ');
		bool ok = false;
		const qint64 n = parts.value(0).toLongLong(&ok);
		return ok && n >= 0 ? n : -1;
	}
	return -1;
}

double available_share(const QByteArray &meminfo) {
	const qint64 total = field(meminfo, "MemTotal");
	const qint64 available = field(meminfo, "MemAvailable");
	if (total <= 0 || available < 0)
		return -1;
	return qMin(1.0, double(available) / double(total));
}

}  // namespace memory_pressure
