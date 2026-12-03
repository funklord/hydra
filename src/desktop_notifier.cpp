#include "desktop_notifier.h"

#include "session_bus.h"

/// @pkg_optional Qt6DBus defines HYDRA_HAVE_DBUS
#ifdef HYDRA_HAVE_DBUS
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QStringList>
#include <QVariantMap>
#endif

namespace {

#ifdef HYDRA_HAVE_DBUS
const char *k_service = "org.freedesktop.Notifications";
const char *k_path    = "/org/freedesktop/Notifications";
const char *k_iface   = "org.freedesktop.Notifications";
#endif

}  // namespace

desktop_notifier::desktop_notifier(QObject *parent) : QObject(parent) {
#ifdef HYDRA_HAVE_DBUS
	if (!session_bus::present())
		return;
	QDBusConnection bus = QDBusConnection::sessionBus();
	if (!bus.isConnected())
		return;
	m_bus = true;
	bus.connect(k_service, k_path, k_iface, QStringLiteral("ActionInvoked"),
	            this, SLOT(on_action_invoked(uint, QString)));
	bus.connect(k_service, k_path, k_iface, QStringLiteral("NotificationClosed"),
	            this, SLOT(on_closed(uint, uint)));
#endif
}

void desktop_notifier::show(const QString &key, const QString &summary, const QString &body) {
#ifndef HYDRA_HAVE_DBUS
	Q_UNUSED(key) Q_UNUSED(summary) Q_UNUSED(body)
#else
	if (!m_bus)
		return;
	QVariantMap hints;
	hints.insert(QStringLiteral("desktop-entry"), QStringLiteral("se.vibes.hydra"));
	hints.insert(QStringLiteral("category"), QString::fromLatin1(k_category));
	QDBusMessage call = QDBusMessage::createMethodCall(k_service, k_path, k_iface,
	                                                   QStringLiteral("Notify"));
	call << QStringLiteral("Hydra")
	     << m_ids.value(key, 0u)                 // replaces_id: the one for this key
	     << QStringLiteral("se.vibes.hydra")
	     << summary
	     << body.toHtmlEscaped()
	     << QStringList{ QStringLiteral("default"), QStringLiteral("Open") }
	     << hints
	     << int(-1);
	auto *watcher = new QDBusPendingCallWatcher(
	  QDBusConnection::sessionBus().asyncCall(call, 5000), this);
	connect(watcher, &QDBusPendingCallWatcher::finished, this,
	        [this, key](QDBusPendingCallWatcher *w) {
		w->deleteLater();
		const QDBusPendingReply<uint> reply = *w;
		if (reply.isError())
			return;   // nothing up; the window still marks what is new
		m_ids.insert(key, reply.value());
	});
#endif
}

void desktop_notifier::withdraw_all() {
#ifdef HYDRA_HAVE_DBUS
	if (!m_bus)
		return;
	for (const uint id : std::as_const(m_ids)) {
		QDBusMessage call = QDBusMessage::createMethodCall(k_service, k_path, k_iface,
		                                                   QStringLiteral("CloseNotification"));
		call << id;
		QDBusConnection::sessionBus().asyncCall(call, 5000);
	}
#endif
	m_ids.clear();
}

// Both signals are broadcast to every listener, with ids that mean nothing
// unless they are ours.
void desktop_notifier::on_action_invoked(uint id, const QString &action) {
	if (action != QLatin1String("default"))
		return;
	const QString key = m_ids.key(id);
	if (!key.isEmpty())
		emit clicked(key);
}

void desktop_notifier::on_closed(uint id, uint reason) {
	Q_UNUSED(reason)
	const QString key = m_ids.key(id);
	if (!key.isEmpty())
		m_ids.remove(key);
}
