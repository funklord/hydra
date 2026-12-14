#pragma once

#include "tab_history.h"

#include <QString>

// **A tab another browser has open, as the tree shows it in a mirror folder**
// (`main_window::show_mirror_tabs`). The tree's own type, in every build: a
// mirror folder is the tree's, and only reading another browser's files is
// the mirror component's (Kconfig MIRROR, src/mirror.h).
struct mirrored_tab {
	QString title;
	QString url;
	int     window = 0;   // which of the browser's windows it was in
	bool    pinned = false;

	// Where this tab had been, and which entry it was on. A record, not a Back
	// button: only urls and titles ever cross from another browser -- no scroll
	// position, no form contents, no engine state -- because that is all one
	// browser's session file offers another and all that stays true once it is
	// written down.
	tab_history history;
};
