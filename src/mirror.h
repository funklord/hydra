#pragma once

#include "config.h"

class QAction;
class QMenu;
class main_window;

// **Following and importing another browser's tabs** (Kconfig MIRROR,
// project.md #build-config): the component's one meeting point with the
// rest of hydra. Built in, `mirror_attach` adds the other browsers' tabs to
// File > Import and Export, and Tools > Follow Other Browsers before the
// action named, and owns the followers, which
// show what they read through `main_window::show_mirror_tabs`. Left out, it
// is a stub that adds nothing, and the window carries no trace of it -- so
// no code outside this component tests whether it was built.
#ifdef CONFIG_MIRROR
void mirror_attach(main_window *window, QMenu *import_menu, QMenu *tools_menu,
                   QAction *tools_before);
#else
inline void mirror_attach(main_window *, QMenu *, QMenu *, QAction *) {}
#endif
