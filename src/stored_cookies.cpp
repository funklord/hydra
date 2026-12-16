#include "stored_cookies.h"

#include <QDateTime>
#include <QFileInfo>
#include <QTimeZone>

#ifdef HYDRA_HAVE_SQLITE
#include <sqlite3.h>
#endif

namespace stored_cookies {

#ifdef HYDRA_HAVE_SQLITE
// Chromium counts microseconds from 1601.
static QDateTime from_chromium(qint64 us) {
	constexpr qint64 k_1601_to_1970_s = 11644473600ll;
	return QDateTime::fromSecsSinceEpoch(us / 1000000 - k_1601_to_1970_s, QTimeZone::UTC);
}

static QByteArray bytes_at(sqlite3_stmt *q, int column) {
	// The pointer before the length, as SQLite asks for.
	const auto *p = static_cast<const char *>(sqlite3_column_blob(q, column));
	const int n = sqlite3_column_bytes(q, column);
	return p && n > 0 ? QByteArray(p, n) : QByteArray();
}
#endif

QList<QNetworkCookie> read(const QString &path, QString *why) {
	QList<QNetworkCookie> out;
	if (why)
		why->clear();
	if (!QFileInfo::exists(path)) {
		if (why)
			*why = QStringLiteral("no cookie file yet");
		return out;
	}
#ifndef HYDRA_HAVE_SQLITE
	if (why)
		*why = QStringLiteral("built without SQLite");
#else
	sqlite3 *db = nullptr;
	// Read only: the file is the engine's. The wait is for an engine that
	// has it locked, and short, since this runs as the browser starts.
	if (sqlite3_open_v2(path.toUtf8().constData(), &db, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
		if (why)
			*why = QString::fromUtf8(db ? sqlite3_errmsg(db) : "out of memory");
		sqlite3_close(db);
		return out;
	}
	sqlite3_busy_timeout(db, 500);
	sqlite3_stmt *q = nullptr;
	int rc = sqlite3_prepare_v2(db,
	  "SELECT host_key, name, value, path, expires_utc, is_secure, is_httponly, "
	  "length(encrypted_value), length(top_frame_site_key) FROM cookies WHERE is_persistent = 1",
	  -1, &q, nullptr);
	const QDateTime now = QDateTime::currentDateTimeUtc();
	int encrypted = 0, partitioned = 0;
	while (rc == SQLITE_OK || rc == SQLITE_ROW) {
		rc = sqlite3_step(q);
		if (rc != SQLITE_ROW)
			break;
		if (sqlite3_column_int(q, 8) > 0) {
			++partitioned;
			continue;
		}
		const QByteArray value = bytes_at(q, 2);
		if (value.isEmpty() && sqlite3_column_int(q, 7) > 0) {
			++encrypted;
			continue;
		}
		const QDateTime until = from_chromium(sqlite3_column_int64(q, 4));
		if (until <= now)
			continue;
		QNetworkCookie c(bytes_at(q, 1), value);
		c.setDomain(QString::fromUtf8(bytes_at(q, 0)));
		c.setPath(QString::fromUtf8(bytes_at(q, 3)));
		c.setExpirationDate(until);
		c.setSecure(sqlite3_column_int(q, 5) != 0);
		c.setHttpOnly(sqlite3_column_int(q, 6) != 0);
		out << c;
	}
	if (why && rc != SQLITE_DONE)
		*why = QString::fromUtf8(sqlite3_errmsg(db));
	else if (why && (encrypted || partitioned))
		*why = QStringLiteral("%1 encrypted and %2 partitioned left out").arg(encrypted).arg(partitioned);
	sqlite3_finalize(q);
	sqlite3_close(db);
#endif
	return out;
}

QByteArray netscape(const QList<QNetworkCookie> &cookies) {
	QByteArray out("# Netscape HTTP Cookie File\n");
	const auto unfit = [](const QByteArray &s) {
		return s.contains('\t') || s.contains('\n') || s.contains('\r');
	};
	for (const QNetworkCookie &c : cookies) {
		const QByteArray domain = c.domain().toUtf8();
		const QByteArray path = c.path().isEmpty() ? QByteArray("/") : c.path().toUtf8();
		if (domain.isEmpty() || c.name().isEmpty() || unfit(domain) || unfit(path) || unfit(c.name()) ||
		    unfit(c.value()))
			continue;
		if (c.isHttpOnly())
			out += "#HttpOnly_";
		out += domain + '\t' + (domain.startsWith('.') ? "TRUE" : "FALSE") + '\t' + path + '\t' +
		       (c.isSecure() ? "TRUE" : "FALSE") + '\t' +
		       QByteArray::number(c.isSessionCookie() ? 0 : c.expirationDate().toSecsSinceEpoch()) + '\t' +
		       c.name() + '\t' + c.value() + '\n';
	}
	return out;
}

bool signed_in_to_youtube(const QList<QNetworkCookie> &cookies) {
	// LOGIN_INFO is set by YouTube on signing in and on nothing else;
	// yt-dlp takes the SAPISID family, which must be there with it.
	bool login = false, session = false;
	for (const QNetworkCookie &c : cookies) {
		login = login || c.name() == "LOGIN_INFO";
		session = session || c.name() == "SAPISID" || c.name() == "__Secure-3PAPISID" ||
		          c.name() == "__Secure-1PAPISID";
	}
	return login && session;
}

}  // namespace stored_cookies
