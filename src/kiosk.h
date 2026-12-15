#pragma once

#include "config.h"

class QMenu;
class QWidget;
class kiosk_mode;
class main_window;
class web_view_backend;

// **Kiosk mode** (Kconfig KIOSK, project.md #build-config): one page shown
// fullscreen with no browser controls, for a screen left showing it. This is
// the component's one meeting point with the rest of hydra. Built in,
// `kiosk_attach` adds View > Kiosk Mode (F11) to the window and owns the
// stage; `kiosk_settings_page` makes the settings page that configures it.
// Left out, every one of these is a stub that does nothing and says the
// kiosk is not presenting, so no code outside the component tests whether it
// was built.
//
// A page's own fullscreen (a video) is not kiosk mode and never goes through
// it (#page-fullscreen-in-place; holder, 2026-12-15).
#ifdef CONFIG_KIOSK
kiosk_mode *kiosk_attach(main_window *window, QMenu *view_menu);
// Whether the kiosk has the screen, and whether it is showing this view --
// the one view the window must not suspend, close or show elsewhere.
bool kiosk_active(const kiosk_mode *kiosk);
bool kiosk_presents(const kiosk_mode *kiosk, const web_view_backend *view);
// Leaves the kiosk, if it has the screen: the presented view goes back into
// the window. For the window's teardown and its final save.
void kiosk_leave(kiosk_mode *kiosk);
// Back (Android) while the kiosk has the screen: leaves when the settings
// allow it, and is taken either way, since not leaving is what locked means.
// False when the kiosk does not have the screen.
bool kiosk_back(kiosk_mode *kiosk);
// The settings may have changed: the menu entry says how to get out.
void kiosk_settings_changed(kiosk_mode *kiosk);

// The settings page, its controls loaded from the saved settings, or null
// when the build has no kiosk. The other three take that page.
QWidget *kiosk_settings_page();
void kiosk_settings_apply(QWidget *page);
void kiosk_settings_defaults(QWidget *page);
#else
inline kiosk_mode *kiosk_attach(main_window *, QMenu *) { return nullptr; }
inline bool kiosk_active(const kiosk_mode *) { return false; }
inline bool kiosk_presents(const kiosk_mode *, const web_view_backend *) { return false; }
inline void kiosk_leave(kiosk_mode *) {}
inline bool kiosk_back(kiosk_mode *) { return false; }
inline void kiosk_settings_changed(kiosk_mode *) {}
inline QWidget *kiosk_settings_page() { return nullptr; }
inline void kiosk_settings_apply(QWidget *) {}
inline void kiosk_settings_defaults(QWidget *) {}
#endif
