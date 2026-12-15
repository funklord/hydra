#pragma once

#include "config.h"

class QCheckBox;
class QIcon;
class QMenu;
class QString;
class QToolBar;
class QWidget;
class keepass_window;
class main_window;
class web_view_backend;

// **Passwords from KeePassXC** (Kconfig KEEPASS, project.md #build-config):
// pairing with a running KeePassXC, the toolbar's key, Tools > Passwords,
// and a page's login form filled and saved through it. This is the
// component's one meeting point with the rest of hydra. Left out, each of
// these is a stub that adds nothing, so no code outside the component tests
// whether it was built.
//
// Desktop only (holder, 2026-12-15: "keepassxc only exists on desktop"):
// KeePassXC's browser protocol reaches a desktop program over a local
// socket, and a phone has none (#android-desktop-only).
#ifdef CONFIG_KEEPASS
keepass_window *keepass_attach(main_window *window);
// The toolbar's key, appended to the bar where the window is building it.
void keepass_add_key(keepass_window *keepass, QToolBar *bar, const QIcon &icon);
// Tools > Passwords, appended to the menu where the window is building it.
void keepass_add_menu(keepass_window *keepass, QMenu *tools_menu);
// A new view: its own autofill controller and the page script that talks to
// it. `address` is the page it is about to load.
void keepass_view_made(keepass_window *keepass, web_view_backend *view,
                       const QString &address);
// The page in front changed: the key goes back to what a page that has not
// asked for anything gets.
void keepass_page_changed(keepass_window *keepass);
// The settings may have changed.
void keepass_settings_changed(keepass_window *keepass);
// The settings dialog's Autofill rows, for its privacy page, with the box
// it loads and applies; null when the build has no KeePassXC.
QWidget *keepass_settings_rows(QWidget *page, QCheckBox **https_only);
#else
inline keepass_window *keepass_attach(main_window *) { return nullptr; }
inline void keepass_add_key(keepass_window *, QToolBar *, const QIcon &) {}
inline void keepass_add_menu(keepass_window *, QMenu *) {}
inline void keepass_view_made(keepass_window *, web_view_backend *, const QString &) {}
inline void keepass_page_changed(keepass_window *) {}
inline void keepass_settings_changed(keepass_window *) {}
inline QWidget *keepass_settings_rows(QWidget *, QCheckBox **) { return nullptr; }
#endif
