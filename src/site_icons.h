#pragma once

#include <QHash>
#include <QIcon>
#include <QPixmap>
#include <QSet>
#include <QString>

// **The sites' own icons, for the rows of the tree** (project.md
// #site-icons). Most rows are pages not open now, so the icon is kept by
// site, from when one of its pages last was: small pictures in the cache
// directory, one a site, which Clear Browsing Data empties.
//
// Nothing is fetched for this: the engine already asks for a page's icon.
class site_icons {
public:
	explicit site_icons(const QString &dir);

	// "www." and the case do not make another site.
	static QString key(const QString &host);

	// Null where none is known.
	QIcon icon(const QString &host) const;
	// From a page just opened. True if it is another picture than before.
	bool learn(const QString &host, const QIcon &icon);
	int clear();

private:
	QString path_of(const QString &key) const;

	QString                       m_dir;
	mutable QHash<QString, QIcon> m_icons;   // a null one: looked for, and none
	QSet<QString>                 m_seen;    // the ones written in this run
};
