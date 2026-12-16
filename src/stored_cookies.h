#pragma once

#include <QByteArray>
#include <QList>
#include <QNetworkCookie>
#include <QString>

// **The cookies the engine kept from earlier runs, and the file yt-dlp reads
// them in.** Its own file so both can be checked without an engine.
namespace stored_cookies {

// Read from the engine's own cookie file (Chromium's `Cookies`, SQLite).
//
// **Because the engine does not say what it holds** (measured 2026-12-16, Qt
// WebEngine 6.10.2): after a restart `cookieAdded` announces nothing that was
// on disk, `loadAllCookies()` included, while the engine sends those cookies
// to their sites all the same. A mirror that only listened had no login until
// the site next set it.
//
// Qt WebEngine writes the values as they are. A row whose value is encrypted
// is passed over and counted in `why`, as is a partitioned one, which belongs
// to one site's frame inside another. Only those kept between runs are read,
// and none that has lapsed. Empty with `why` set where it could not be read.
QList<QNetworkCookie> read(const QString &path, QString *why = nullptr);

// The Netscape format `yt-dlp --cookies` takes. A cookie a line cannot hold
// (a tab or a line break in it) is left out.
QByteArray netscape(const QList<QNetworkCookie> &cookies);

// Whether these are a signed-in YouTube session's: a guest has cookies too.
bool signed_in_to_youtube(const QList<QNetworkCookie> &cookies);

}  // namespace stored_cookies
