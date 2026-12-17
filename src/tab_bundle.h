#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QString>

struct node;
class tab_tree_model;

// Every tab of one Hydra in a file for another (project.md, #tab-bundle): the
// phone's brought to the desktop first, and what following it will carry later.
// Folders, names, addresses, dates, tags, pins and where each tab had been;
// not what another browser mirrors, and not a page's own state, which only the
// engine that made it reads.
namespace tab_bundle {

struct contents {
	node     *top = nullptr;   // a synthetic folder, the caller's; null with `error`
	QString   from;            // the Hydra it is of, as it calls itself
	QDateTime written;
	int       tabs = 0;
	QString   error;
};

QByteArray write(const node *root, const QString &from, int *tabs = nullptr);
contents   read(const QByteArray &bytes);

struct merged {
	node *folder  = nullptr;   // where they are, in the model
	int   added   = 0;
	int   known   = 0;         // there already, brought up to date
};

// Into the folder that Hydra's tabs were put in before, found by its tag
// wherever it has been moved to and whatever it is called now, or a new one.
// **Nothing there goes**: a tab closed on the other side stays here. One there
// already, by its address, is not made twice wherever in the folder it stands;
// it takes the newer date, a name nobody chose, and a longer past.
merged merge(tab_tree_model *model, const contents &c);

// The tag the folder carries.
QString tag_for(const QString &from);

}  // namespace tab_bundle
