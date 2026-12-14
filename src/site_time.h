#pragma once

#include <QDateTime>
#include <QString>

// What a site printed for a time, turned into the time it means.
//
// **Sites print times relative to the moment they are read** -- Messenger's
// "Yesterday", "Mon 2:01 PM" and a bare "7:02 AM" for today, the feed's "3h"
// and "2d" -- so the same message read on two days says two things. A site app
// (see site_app.h) resolves each against the moment it read it, once, and
// stores the answer: read again later, the text has moved and the stored time
// has not. That is the finding of the session that first read Messenger
// through this browser, recorded in project.md, *Planned: noisy sites as clean
// apps*.
//
// English only, as the sites print it for an en-US account, and nothing is
// guessed: what this does not recognise comes back invalid rather than as
// "now", so a caller can tell a time it does not know from one it does.
namespace site_time {

enum class precision {
	none,     // not recognised; `when` is invalid
	minute,   // a clock time on a known day
	day,      // a day, no time on it ("Yesterday", "Sep 1")
	rough,    // "3h", "2 days ago": counted back from the reading
};

struct stamp {
	QDateTime when;
	precision how = precision::none;
	// **Nothing before 2004 is a time**: no site read here existed then, and
	// a kept Messenger line from "a participant" said 1 January 1970 -- the
	// epoch, a zero read as a time -- and was drawn under that day.
	bool valid() const {
		return how != precision::none && when.isValid() && when.date().year() >= 2004;
	}
};

// `text` as printed, against `read_at`, the moment it was read (local time).
// Accepts, case-insensitively and with any of the narrow or ordinary no-break
// spaces Facebook puts before AM/PM:
//   7:02 AM, 19:02                        today at that time
//   Today 7:02 AM, Yesterday at 7:02 AM   that day, with or without a time
//   Mon 2:01 PM, Monday at 2:01 PM        the latest such day before today
//   Sep 1, September 1, 2010 at 10:08 PM  a date; no year means the latest
//   Wednesday, September 1, 2010 at ...   such date not after `read_at`
//   Just now, 5m, 3 hrs, 2 days ago, 1w   counted back from `read_at`
stamp resolve(const QString &text, const QDateTime &read_at);

// The better of two readings of the same thing: a minute beats a day beats a
// rough count, and an earlier reading wins a tie, since it was the closer one.
// The rule that keeps a stored time from moving when it is read again.
stamp better(const stamp &stored, const stamp &fresh);

// **The full date before the time, everywhere one is shown** (holder,
// 2026-12-14: "the timestamping on FB sucks too, likely better to use the
// full date in front of the time as there is almost always space for
// it"): "2026-12-14 2:52 PM", the date as ISO and the clock as the locale
// writes it; a day alone for a day; "~" before a rough one; empty for none.
QString shown(const stamp &s);

}  // namespace site_time
