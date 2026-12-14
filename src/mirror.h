#pragma once

#include "config.h"

class QAction;
class QMenu;
class main_window;

// **Following and importing another browser's tabs** (Kconfig MIRROR,
// project.md #build-config): the component's one meeting point with the
// rest of hydra. Built in, `mirror_attach` adds File > Import and Tools >
// Follow Other Browsers to the window's menus, each before the action named,
// and owns the followers, which
// show what they read through `main_window::show_mirror_tabs`. Left out, it
// is a stub that adds nothing, and the window carries no trace of it -- so
// no code outside this component tests whether it was built.
#ifdef CONFIG_MIRROR
void mirror_attach(main_window *window, QMenu *file_menu, QAction *file_before,
                   QMenu *tools_menu, QAction *tools_before);
#else
inline void mirror_attach(main_window *, QMenu *, QAction *, QMenu *, QAction *) {}
#endif
