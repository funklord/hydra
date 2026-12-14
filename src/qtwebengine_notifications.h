#pragma once

#include <QHash>
#include <QList>
#include <QObject>
#include <QString>
#include <QUrl>

#include <memory>

class QWebEngineNotification;
class QWebEngineProfile;

// Web notifications, actually shown.
//
// **Nothing presented them, and the failure was silent in the worst way.**
// Chromium hands a granted notification to whatever the profile's presenter is,
// and an absent presenter is not an error: the page's `new Notification(...)`
// succeeds, its promise resolves, and the notification goes nowhere. So a site
// could be granted the permission, believe it had it, and put nothing on the
// screen -- while the settings page showed the capability as allowed.
//
// That is why `notifications` was the one capability the audit left on `block`
// when camera, microphone and location moved to `ask`: prompting somebody to
// grant a power the browser cannot deliver is worse than refusing it, because
// the refusal is at least true. This is the other half of that finding.
//
// Freedesktop's `org.freedesktop.Notifications` is the mechanism, which is the
// same bus this project already talks to for the colour scheme. **Its absence
// is a supported outcome, not a failure**: `install` returns null and the caller
// leaves the default at block, so a machine with no notification service ends up
// exactly where it was rather than with a prompt that leads nowhere.
class qtwebengine_notifications : public QObject {
	Q_OBJECT
public:
	// Installs itself as the profile's presenter and returns it, parented to the
	// profile. Returns null -- having installed nothing -- when there is no
	// working notification service on the session bus.
	//
	// The check is a real call to the service rather than a name lookup: a name
	// can be registered by something that will not answer, and the question here
	// is whether a notification will actually be shown.
	// `asked`, where given, reports whether a session-bus connection was
	// actually CONSTRUCTED -- false when there was no address to connect to,
	// so a caller or a test can tell that abstention from a bus that was
	// reached and found dead. Both return null. See `session_bus.h`.
	static qtwebengine_notifications *install(QWebEngineProfile *profile,
	                                           bool *asked = nullptr);

signals:
	// **A notification was clicked, and from which site.** The page's own
	// `onclick` and a service worker's `notificationclick` still run, but a
	// worker's `clients.openWindow` goes nowhere in this engine -- measured,
	// with and without a page of the site open (project.md, #web-push) -- so
	// the shell is what takes the person there.
	void clicked(const QUrl &origin);
	// **A site's notification arrived**, shown or not: for a site app, the
	// event that its page has something new, in place of looking.
	void arrived(const QUrl &origin);

private slots:
	// The service's own two signals. They are broadcast to every listener with
	// an id that means nothing to us unless we sent it, so both begin by asking
	// whether the id is one of ours; a browser that treated another
	// application's dismissal as its own would tell a page its notification had
	// been closed when it had not.
	void on_action_invoked(uint id, const QString &action);
	void on_closed(uint id, uint reason);

private:
	explicit qtwebengine_notifications(QObject *parent);
	void present(std::unique_ptr<QWebEngineNotification> n);
	// The Notify call itself, once the server's capabilities are known.
	void send(const std::shared_ptr<QWebEngineNotification> &held);

	// **Whether the server reads the body as markup, asked once before the
	// first notification.** The body is the page's own text: sent raw to a
	// server with "body-markup", a site's "<" and "&" were read as markup --
	// a line cut short or dropped, and a site's own <a> or <img> drawn by a
	// system service; escaped for one without it, "&lt;" is what shows. Asked
	// at the first notification rather than at install, so a daemon started
	// on demand is not started by the browser's launch.
	bool m_capabilities_known = false;
	bool m_capabilities_asked = false;
	bool m_markup = false;
	QList<std::shared_ptr<QWebEngineNotification>> m_waiting;

	// Takes a notification off the screen because the *page* withdrew it.
	//
	// **This was missing and the notification would have stayed up for ever.**
	// A page closing its own notification -- a chat marking a message read, a
	// countdown that has finished -- emits `closed()` and nothing was listening,
	// so the service was never told and the thing sat on the desktop after the
	// page had taken it back. The opposite direction, the service telling us,
	// was handled from the start; this is the same fact travelling the other way.
	void withdraw(uint id);

	// Held until the service says the notification is gone. **Not a cache**: the
	// object owns the page's end of the notification, and destroying it early is
	// what would make a click or a dismissal unreportable. The service always
	// sends `NotificationClosed` eventually, including when it expires on its
	// own, so nothing accumulates here for the life of the process.
	QHash<uint, std::shared_ptr<QWebEngineNotification>> m_live;
};
