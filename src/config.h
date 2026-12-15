#pragma once

// **Which components this build has** (project.md #build-config): `Kconfig`
// declares them, a configuration chooses, and tool/genconfig.py writes the
// choice into hydra_config.h as CONFIG_<NAME> -- defined to 1 when the
// component is built in, absent when not, as Linux's are.
//
// **Read only where a component meets the rest**: its own boundary header,
// which declares the real thing when it is built in and inline stubs when it
// is not, so the code that reaches it carries no conditional at all. A
// `#if CONFIG_` anywhere else is a path only some builds compile, which is
// the bug the configuration exists to keep out; `make check-configs` builds
// them all.
#ifdef HYDRA_CONFIGURED
#include "hydra_config.h"
#else
// A build that ran no configuration -- fmake, which reads the sources alone --
// has every component, as allyesconfig on the desktop gives it. Kept equal to
// Kconfig by `tool/genconfig.py check-fallback`, which `make style` runs.
#define CONFIG_MIRROR 1
#define CONFIG_AI 1
#define CONFIG_KIOSK 1
#define CONFIG_KEEPASS 1
#define CONFIG_SITE_APPS 1
// Where the library is: fmake and the test builds define this when
// pkg-config finds libtorrent-rasterbar.
#ifdef HYDRA_HAVE_LIBTORRENT
#define CONFIG_TORRENT 1
#endif
#define HYDRA_LEFT_OUT ""
#endif
