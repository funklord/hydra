// The engine's own cookie file, read at start (stored_cookies.h): the columns
// are those of Chromium's `Cookies`, the rows made here.
#include "stored_cookies.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QTemporaryDir>
#include <cstdio>

#ifdef HYDRA_HAVE_SQLITE
#include <sqlite3.h>
#endif

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const QString &what) {
	std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", qPrintable(what));
	ok ? ++g_pass : ++g_fail;
}
static void section(const char *n) { std::printf("\n== %s ==\n", n); }

static QNetworkCookie named(const QList<QNetworkCookie> &all, const char *name) {
	for (const QNetworkCookie &c : all)
		if (c.name() == name)
			return c;
	return QNetworkCookie();
}

int main(int argc, char **argv) {
	QCoreApplication app(argc, argv);
	QTemporaryDir dir;
	const QString path = dir.filePath("Cookies");
	QString why;

	section("what is not a cookie file");
	check(stored_cookies::read(path, &why).isEmpty() && why.contains("no cookie file"),
	      QString("none there yet is said (%1)").arg(why));

#ifdef HYDRA_HAVE_SQLITE
	section("rows the engine kept");
	{
		sqlite3 *db = nullptr;
		sqlite3_open(path.toUtf8().constData(), &db);
		const qint64 later = (QDateTime::currentSecsSinceEpoch() + 86400 + 11644473600ll) * 1000000;
		const QByteArray L = QByteArray::number(later);
		const QByteArray sql =
		  "CREATE TABLE cookies(host_key TEXT, name TEXT, value TEXT, path TEXT, expires_utc INTEGER, is_secure INTEGER,"
		  " is_httponly INTEGER, is_persistent INTEGER, encrypted_value BLOB, top_frame_site_key TEXT);"
		  "INSERT INTO cookies VALUES('.youtube.com','LOGIN_INFO','abc','/'," + L + ",1,1,1,'','');"
		  "INSERT INTO cookies VALUES('.youtube.com','__Secure-3PAPISID','s/1','/'," + L + ",1,0,1,'','');"
		  "INSERT INTO cookies VALUES('www.example.org','host','v','/a'," + L + ",0,0,1,'','');"
		  "INSERT INTO cookies VALUES('.example.org','lapsed','v','/',13300000000000000,0,0,1,'','');"
		  "INSERT INTO cookies VALUES('.example.org','session','v','/',0,0,0,0,'','');"
		  "INSERT INTO cookies VALUES('.example.org','locked','','/'," + L + ",0,0,1,x'763130AA','');"
		  "INSERT INTO cookies VALUES('.example.org','framed','v','/'," + L + ",0,0,1,'','https://other.example');";
		char *err = nullptr;
		const int rc = sqlite3_exec(db, sql.constData(), nullptr, nullptr, &err);
		check(rc == SQLITE_OK, QString("the file is made (%1)").arg(QString::fromUtf8(err ? err : "")));
		sqlite3_free(err);
		sqlite3_close(db);

		const QList<QNetworkCookie> all = stored_cookies::read(path, &why);
		check(all.size() == 3, QString("the live ones kept between runs, and no others (%1; %2)").arg(all.size()).arg(why));
		check(why.contains("1 encrypted") && why.contains("1 partitioned"), "what was left out is said");
		const QNetworkCookie login = named(all, "LOGIN_INFO");
		check(login.value() == "abc" && login.domain() == ".youtube.com" && login.isSecure() && login.isHttpOnly() &&
		          qAbs(login.expirationDate().toSecsSinceEpoch() - QDateTime::currentSecsSinceEpoch() - 86400) < 5,
		      QString("with its value, domain, flags and expiry (%1)").arg(login.expirationDate().toString(Qt::ISODate)));
		check(stored_cookies::signed_in_to_youtube(all) &&
		          !stored_cookies::signed_in_to_youtube({ login }) && !stored_cookies::signed_in_to_youtube({}),
		      "a signed-in YouTube session is told from a guest's");
		const QByteArray text = stored_cookies::netscape(all);
		check(text.startsWith("# Netscape HTTP Cookie File\n") &&
		          text.contains("#HttpOnly_.youtube.com\tTRUE\t/\tTRUE\t") &&
		          text.contains("\nwww.example.org\tFALSE\t/a\tFALSE\t"),
		      "and written as yt-dlp reads them");
	}
	section("a file that is not SQLite");
	{
		QFile f(dir.filePath("junk"));
		f.open(QIODevice::WriteOnly);
		f.write(QByteArray(4096, 'x'));
		f.close();
		check(stored_cookies::read(f.fileName(), &why).isEmpty() && !why.isEmpty(), QString("is refused, and said (%1)").arg(why));
	}
#else
	std::printf("  --    built without SQLite; the file is not read\n");
#endif

	section("a cookie that would break the file's lines");
	{
		QNetworkCookie bad("name", "a\tb");
		bad.setDomain(".example.org");
		check(stored_cookies::netscape({ bad }).count('\n') == 1, "is left out");
	}

	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
