#include "mirror.h"

#include "main_window.h"
#include "session_import.h"
#include "session_mirror.h"

#include <QAction>
#include <QFileInfo>
#include <QMenu>
#include <QSignalBlocker>

#include <functional>

// Following and importing another browser's tabs, built only with Kconfig
// MIRROR (src/mirror.h). Everything it adds to the window is made here: the
// two followers, File > Import and Tools > Follow Other Browsers. What it
// reads goes into the tree through `show_mirror_tabs`, the tree's own.

namespace {

// From the menu: one reading now. Shared shape for both browsers: where the
// session file is, what it holds, and what to say about it.
void import_now(main_window *w, const QString &source, const QString &label,
                const QString &profile, const QString &path,
                const std::function<QList<mirrored_tab>(const QString &, QString *)> &read,
                const QString &done_text) {
	if (path.isEmpty()) {
		w->show_message(profile.isEmpty()
		                  ? QString("No %1 profile found.").arg(label)
		                  : QString("That %1 profile has no session file to read.").arg(label),
		                8000);
		return;
	}
	QString error;
	const QList<mirrored_tab> tabs = read(path, &error);
	if (tabs.isEmpty()) {
		w->show_message(error.isEmpty() ? QStringLiteral("No open tabs found.") : error, 8000);
		return;
	}
	w->show_mirror_tabs(source, label, tabs, /*from_poll=*/false);
	w->show_message(done_text.arg(tabs.size())
	                  .arg(QFileInfo(path).lastModified().toString("HH:mm")), 12000);
}

}  // namespace

void mirror_attach(main_window *w, QMenu *file_menu, QAction *file_before,
                   QMenu *tools_menu, QAction *tools_before) {
	// Following Firefox, when asked to. The mirror only reports when the *tabs*
	// differ, so this connection does not fire every time Firefox saves a
	// scroll position.
	auto *fx = new session_mirror(w);
	auto *cr = new session_mirror(w);
	// Named so a driver can tell them apart; they are otherwise identical
	// objects and `findChildren` would return them in construction order,
	// which is not a fact worth depending on.
	fx->setObjectName("firefox_mirror");
	cr->setObjectName("chromium_mirror");
	QObject::connect(cr, &session_mirror::tabs_changed, w,
	                 [w](const QList<session_import::imported_tab> &tabs) {
		w->show_mirror_tabs("chromium", "Chromium", tabs, /*from_poll=*/true);
	});
	QObject::connect(cr, &session_mirror::failed, w,
	                 [w](const QString &why) { w->show_message(why, 8000); });
	QObject::connect(fx, &session_mirror::tabs_changed, w,
	                 [w](const QList<session_import::imported_tab> &tabs) {
		w->show_mirror_tabs("firefox", "Firefox", tabs, /*from_poll=*/true);
	});
	QObject::connect(fx, &session_mirror::failed, w,
	                 [w](const QString &why) { w->show_message(why, 8000); });

	// File > Import. Together under one submenu: the two were separated by an
	// unrelated action and a sync toggle before.
	auto *import_menu = new QMenu("&Import", file_menu);
	file_menu->insertMenu(file_before, import_menu);
	QAction *imp = import_menu->addAction("Tabs from &Firefox", w, [w] {
		const QString profile = session_import::firefox_profile();
		import_now(w, "firefox", "Firefox", profile, session_import::firefox_session_path(profile),
		           [](const QString &file, QString *error) { return session_import::firefox_tabs(file, error); },
		           QStringLiteral("Read %1 tabs from Firefox, as of %2. Drag one into your tree to keep it."));
	});
	imp->setStatusTip("Read the tabs Firefox has open and show them in a folder "
	                   "of their own");
	QAction *impc = import_menu->addAction("Tabs from &Chromium", w, [w] {
		const QString profile = session_import::chromium_profile();
		import_now(w, "chromium", "Chromium", profile, session_import::chromium_session_path(profile),
		           [](const QString &file, QString *error) { return session_import::chromium_tabs(file, error); },
		           QStringLiteral("Replayed %1 tabs from Chromium, as of %2. Drag one into your tree to keep it."));
	});
	impc->setStatusTip("Replay Chromium's session log and show the tabs it "
	                    "leaves open");

	// The two followers together. They are the same feature twice and were four
	// items apart, so turning both on meant finding the second one by reading.
	auto *follow_menu = new QMenu("Follow Other &Browsers", tools_menu);
	tools_menu->insertMenu(tools_before, follow_menu);
	// Off unless asked for. Reading another program's files on a schedule is
	// not something to start doing because the feature exists, and the label
	// says what it costs rather than only what it gives.
	QAction *sync = follow_menu->addAction("Keep &Firefox Tabs in Sync");
	sync->setCheckable(true);
	// **The interval is read from the constant rather than restated.** Both
	// tips said "every 15 seconds" and Chromium's has polled at 5 s since the
	// interval was measured -- so the sentence a person reads while deciding
	// whether to turn it on was wrong, and wrong in the same breath as
	// claiming to be "the fresher of the two", which cannot both hold if both
	// say 15. A number in prose beside a number in code drifts the moment one
	// of them is right; composing it is the only version that cannot.
	sync->setStatusTip(
	  QString("Re-read Firefox's session every %1 seconds while it is running")
	    .arg(session_mirror::k_default_interval_ms / 1000));
	QObject::connect(sync, &QAction::toggled, w, [w, fx, sync](bool on) {
		if (!on) {
			fx->stop();
			w->show_message("No longer following Firefox.", 5000);
			return;
		}
		const QString path = session_import::firefox_session_path(
		  session_import::firefox_profile());
		if (path.isEmpty()) {
			// Not ticked when nothing is followed: the mark said "following"
			// with nothing behind it (2026-12-14, found on a phone).
			const QSignalBlocker quiet(sync);
			sync->setChecked(false);
			w->show_message("No Firefox session file to follow.", 8000);
			return;
		}
		fx->start("firefox", path);
	});
	QAction *syncc = follow_menu->addAction("Keep &Chromium Tabs in Sync");
	syncc->setCheckable(true);
	syncc->setStatusTip(
	  QString("Re-read Chromium's session every %1 seconds; it flushes about "
	           "every 2.5 seconds, so this is the fresher of the two")
	    .arg(session_mirror::k_chromium_interval_ms / 1000));
	QObject::connect(syncc, &QAction::toggled, w, [w, cr, syncc](bool on) {
		if (!on) {
			cr->stop();
			w->show_message("No longer following Chromium.", 5000);
			return;
		}
		const QString path = session_import::chromium_session_path(
		  session_import::chromium_profile());
		if (path.isEmpty()) {
			const QSignalBlocker quiet(syncc);
			syncc->setChecked(false);
			w->show_message("No Chromium session file to follow.", 8000);
			return;
		}
		// Chromium's session flushes about every 2.5 s, six times more often
		// than Firefox's timer assumed. Measured at 1.3 ms per read of a real
		// 2.2 MB file, so following it more closely costs nothing worth
		// counting -- see the constant's own note.
		cr->start("chromium", path, session_mirror::k_chromium_interval_ms);
	});
}
