#include "data_dirs.h"

#include <QStandardPaths>

namespace data_dirs {

namespace {
QString g_data, g_cache;
}

QString data() {
	return g_data.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) : g_data;
}

QString cache() {
	return g_cache.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::CacheLocation) : g_cache;
}

void redirect(const QString &data, const QString &cache) {
	g_data = data;
	g_cache = cache;
}

}  // namespace data_dirs
