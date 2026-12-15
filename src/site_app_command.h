#pragma once

#include "config.h"

// `hydra --messages ...`: what the site apps have read, as JSON lines on
// standard output, for another program (project.md, #site-app-export).
// Desktop only, like the single-instance guard it asks the running copy
// through. Returns the process's exit status.
#ifdef CONFIG_SITE_APPS
int site_app_command(int argc, char **argv);
#else
#include <cstdio>
// The build has no site apps (Kconfig SITE_APPS), so there is nothing to
// export and nothing to read.
inline int site_app_command(int, char **) {
	std::fputs("hydra: this build has no site apps (Kconfig SITE_APPS)\n", stderr);
	return 2;
}
#endif
