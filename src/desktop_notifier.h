#pragma once

#include <QHash>
#include <QObject>
#include <QString>

// A desktop notification of hydra's own, not a page's: what a site app puts
// up when something arrives while its window is in the background
// (project.md, #site-app-notify).
//
// **One notification per key, replaced rather than stacked.** A key is what
// the notification is about -- a conversation -- so a second message from the
// same person changes the one already up instead of adding another, the way
// a mail client says "3 new messages" rather than putting up three.
//
// Freedesktop's `org.freedesktop.Notifications`, as the web notifications use
// (qtwebengine_notifications.h), and with the same two refusals: no blocking
// call, so a wedged daemon cannot hold the window; and no session bus means
// nothing is asked, rather than a bus autolaunched to find out (session_bus.h).
// A machine with no notification service shows nothing and says nothing.
class desktop_notifier : public QObject {
	Q_OBJECT
public:
	explicit desktop_notifier(QObject *parent = nullptr);

	// Put up, or replace, the notification for `key`. `summary` is plain
	// text, as the specification has it; `body` is escaped here, since a
	// server may read it as markup.
	void show(const QString &key, const QString &summary, const QString &body);

	// Take down every notification this object put up that is still up.
	void withdraw_all();

	// How many are up, as far as this object knows; for a suite.
	int live() const { return int(m_ids.size()); }

	// Freedesktop's category for a received instant message.
	static constexpr const char *k_category = "im.received";

signals:
	// The notification for `key` was clicked.
	void clicked(const QString &key);

private slots:
	void on_action_invoked(uint id, const QString &action);
	void on_closed(uint id, uint reason);

private:
	bool               m_bus = false;
	QHash<QString, uint> m_ids;   // key -> the server's id
};
