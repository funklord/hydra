#pragma once

#include "config.h"

#include <QString>

class QCheckBox;
class QMenu;
class QUrl;
class QWidget;
class main_window;
class site_apps;

// The settings dialog's boxes for the site apps, which it loads and applies;
// all null in a build without them.
struct site_apps_boxes {
	QCheckBox *messenger_wait        = nullptr;
	QCheckBox *messenger_notify      = nullptr;
	QCheckBox *messenger_background  = nullptr;
	QCheckBox *messenger_send        = nullptr;
	QCheckBox *messenger_keep_unsent = nullptr;
	QCheckBox *feed_act              = nullptr;
};

// **The site apps** (Kconfig SITE_APPS, project.md #build-config): Messenger
// and the Facebook feed, read from Facebook's page held hidden and drawn in
// Qt, with what they read kept in Hydra's own store. This is the component's
// one meeting point with the rest of hydra. Left out, each of these is a stub
// -- the menu entries absent, nothing kept, a command told the build has no
// site apps -- so no code outside the component tests whether it was built.
#ifdef CONFIG_SITE_APPS
// Made with the window; starts Messenger's background reading a little
// later, when chosen.
site_apps *site_apps_attach(main_window *window);
// Tools > Messenger and Tools > Facebook Feed, appended where the window is
// building the menu.
void site_apps_add_menu(site_apps *apps, QMenu *tools_menu);
// The settings may have changed.
void site_apps_settings_changed(site_apps *apps);
// Clear browsing data: what the site apps read, their pictures and the
// photos written for another program.
void site_apps_forget(site_apps *apps);
// A web notification arrived from `origin`: Messenger looks now, when it
// reads in the background.
void site_apps_notified(site_apps *apps, const QUrl &origin);
// A web notification from `origin` was clicked: true when a site app took
// it (Messenger's window opened).
bool site_apps_open_for(site_apps *apps, const QUrl &origin);
// Whether Messenger is being read with its window closed: what Hydra may stay
// running for with its own closed (#tray).
bool site_apps_watching(const site_apps *apps);
void site_apps_open_messenger(site_apps *apps);
// What `hydra --messages` asks of a running copy (#site-app-export).
bool site_apps_save(site_apps *apps, QString *why);
QString site_apps_read(site_apps *apps, const QString &thread, int older, bool structure, bool again);
QString site_apps_structure_next(site_apps *apps);
QString site_apps_read_status(site_apps *apps, const QString &thread);
void site_apps_read_cancel(site_apps *apps, const QString &thread);
// The settings dialog's rows for the site apps, for its Tabs page.
QWidget *site_apps_settings_rows(QWidget *page, site_apps_boxes *boxes);
#else
inline site_apps *site_apps_attach(main_window *) { return nullptr; }
inline void site_apps_add_menu(site_apps *, QMenu *) {}
inline void site_apps_settings_changed(site_apps *) {}
inline void site_apps_forget(site_apps *) {}
inline void site_apps_notified(site_apps *, const QUrl &) {}
inline bool site_apps_open_for(site_apps *, const QUrl &) { return false; }
inline bool site_apps_watching(const site_apps *) { return false; }
inline void site_apps_open_messenger(site_apps *) {}
// Nothing was read, so the file is as current as it can be.
inline bool site_apps_save(site_apps *, QString *) { return true; }
inline QString site_apps_read(site_apps *, const QString &, int, bool, bool) {
	return QStringLiteral("refused: this build has no site apps (Kconfig SITE_APPS)");
}
inline QString site_apps_structure_next(site_apps *) {
	return QStringLiteral("refused: this build has no site apps (Kconfig SITE_APPS)");
}
inline QString site_apps_read_status(site_apps *, const QString &) {
	return QStringLiteral("failed: this build has no site apps (Kconfig SITE_APPS)");
}
inline void site_apps_read_cancel(site_apps *, const QString &) {}
inline QWidget *site_apps_settings_rows(QWidget *, site_apps_boxes *) { return nullptr; }
#endif
