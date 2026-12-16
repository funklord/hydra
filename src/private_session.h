#pragma once

#include <QString>
#include <QStringList>
#include <memory>

class QLockFile;
class QUrl;

// **A private window: a Hydra of its own that remembers nothing** (project.md
// #private-window). `hydra --private`, or File > New Private Window, which
// starts one.
//
// Its own process, so that its stores are other files rather than the same
// ones with a condition at each write: the tab tree, the states of tabs, the
// download history, the lookups and readings, the settings. All of it is in
// one directory under the session's runtime directory, which is memory, and
// is removed when the window closes. The engine's profile is off the record.
//
// It starts with a copy of what protects the person and how they have Hydra
// set up, and nothing that says where they have been.
class private_session {
public:
	private_session();
	// Removes the directory: declare it before everything that writes there.
	~private_session();
	private_session(const private_session &) = delete;
	private_session &operator=(const private_session &) = delete;

	// Before any setting is read. `app_data` is the person's own data
	// directory and `tree_dir` the one their tree is in, usually the same.
	bool begin(const QString &app_data, const QString &tree_dir, QString *why);
	QString directory() const { return m_dir; }

	// Whether this process is a private window.
	static bool active();

	// Directories left by a private window that was killed. The ones a
	// running window holds stay. The number removed.
	static int sweep();

	// Starts one, with `open` in it if that is an address. The address goes
	// in the environment, which only this user can read, and not in the
	// arguments, which anybody on the machine can.
	static bool launch(const QUrl &open, const QString &tree_dir, QString *why);
	// What `launch` was given, once: taken out of the environment, which the
	// programs started from here are given.
	static QString take_open();
	static QString take_tree_dir();

	// What is copied from beside the tree: protections and rules.
	static QStringList carried();

private:
	QString                    m_dir;
	std::unique_ptr<QLockFile> m_lock;
};
