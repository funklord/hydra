#pragma once

#include <QNetworkReply>
#include <QString>

// **A reply that brings more than `most` bytes is abandoned, not buffered.**
//
// `QNetworkReply` keeps everything it has received until somebody reads it,
// and a handler that reads only on `finished` reads nothing until the server
// stops. A server that never stops -- a manifest answered with an endless
// body, a `.torrent` address that streams -- was held in memory until the
// whole browser was out of it, every tab with it. `sponsor_skip`,
// `subscription_updater` and `agent_fetch` bounded their own replies; this is
// that bound for the rest, in one place.
//
// The declared length is honoured too, so a server that says in advance it
// will send too much is refused before it has sent it.
inline void cap_reply(QNetworkReply *r, qint64 most) {
	QObject::connect(r, &QNetworkReply::downloadProgress, r,
	                 [r, most](qint64 got, qint64 total) {
		if (got > most || total > most) {
			r->setProperty("hydra_too_large", most);
			r->abort();
		}
	});
}

// What went wrong with a reply, saying "too large" where `cap_reply` stopped
// it rather than Qt's "Operation canceled", which reads like the person's own
// doing.
inline QString reply_error(const QNetworkReply *r) {
	const QVariant most = r->property("hydra_too_large");
	if (most.isValid())
		return QString("the answer was larger than %1 MB, the most this reads")
		    .arg(most.toLongLong() / (1024 * 1024));
	return r->errorString();
}
