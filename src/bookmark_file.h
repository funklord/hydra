#pragma once

#include <QByteArray>
#include <QString>

struct node;

// Bookmarks as every browser writes and reads them: the one HTML file that
// Netscape began and Firefox, Chromium, Safari and the bookmark services all
// still call *export* and *import* (project.md, #bookmark-file).
//
// The tree is where bookmarks live in Hydra, so this is the way in for
// somebody who has them already, and the way out for somebody who leaves.
namespace bookmark_file {

struct result {
	node   *top      = nullptr;   // a folder holding what was read; the caller's
	int     tabs     = 0;
	int     folders  = 0;
	int     left_out = 0;         // addresses that are not pages: scripts, browser queries
	QString error;                // why `top` is null
};

// `title` names the folder. Ids are left empty: they are the tree's to give.
result read(const QByteArray &html, const QString &title);

// What is under `root`, without what mirrors another browser. A tab with
// sub-tabs is written as a folder of its name with the tab first in it, since
// the format has no bookmark that holds others. `count`, where given, is how
// many addresses were written.
QByteArray write(const node *root, int *count = nullptr);

}  // namespace bookmark_file
