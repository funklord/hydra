#pragma once

// What kiosk mode is set to show and how (Settings > Kiosk). In every build,
// with or without the kiosk component (Kconfig KIOSK): the settings store
// reads and writes it and a settings file carries it, so a build without
// kiosk keeps somebody's configuration rather than losing it.

#include <QSize>
#include <QUrl>
#include <Qt>

// How pixels get from the page to the screen (architecture doc sec 8.1).
enum class scale_mode {
	reflow,      // setZoomFactor: the page re-lays out. Robust, and the default.
	none,        // no scaling; oversize geometry + parent clipping crops.
	geometric,   // QGraphicsProxyWidget transform: exact layout, no reflow.
};

// Composes scale and crop the way CSS object-fit does (architecture doc sec 8.2).
enum class fit_mode { contain, cover, stretch, actual };

struct kiosk_config {
	QUrl  home;                       // idle-reset and watchdog target
	QSize design_size;                // invalid = "whatever the screen is"
	scale_mode scale = scale_mode::reflow;
	fit_mode   fit   = fit_mode::contain;
	Qt::Alignment alignment = Qt::AlignCenter;   // which edges crop under cover
	bool hide_cursor = true;
	int  idle_reset_seconds = 0;      // 0 = off
	bool watchdog = true;             // reload if the render process dies
	bool allow_escape = true;         // false = locked down; Esc will not exit
	// **Nothing a visitor does reaches the page**: a sign, not a terminal.
	// Esc still leaves where that is allowed.
	bool disable_input = false;
	// F leaves too, as in mplayer and most players, when the page did not
	// use the key. Set only by a page's fullscreen while that went through
	// the stage; since 2026-12-15 it never does (#page-fullscreen-in-place),
	// so nothing sets it, and a kiosk somebody set up, where F is a letter,
	// keeps it off.
	bool exit_on_f = false;

	// **Off by default, and the default is the decision.** Turning it on
	// empties the browser's cookies and cached files -- the *shared* ones,
	// because there is one profile and kiosk borrows a tab from it -- when a
	// session starts, when the idle timer walks back to the home page, and
	// when kiosk is left. That is what a public screen needs and it is also
	// destructive to whoever set the screen up, so it is asked for rather than
	// assumed. A page asking for fullscreen never reaches it: that is not
	// kiosk mode (#page-fullscreen-in-place).
	bool clear_between_sessions = false;
};
