#pragma once

#include <QString>
#include <QStringList>

// **Which languages what is typed into a page is checked in** (project.md
// #spelling). The engine does the checking, on this machine, with the
// dictionaries the system has installed; it checks nothing until told which.
//
// Names are the dictionaries', as the files have them: "en_US", "sv_SE".
namespace spelling {

// The ones installed where the engine looks, in its own order: the first
// directory there is, and no other.
QStringList dictionary_dirs();
QStringList installed();

// What "follow the system" comes to: one dictionary for each language the
// person's system is in, its own region's where there is one.
QStringList following(const QStringList &system, const QStringList &installed);

// The system's languages that no dictionary here checks, to say so.
QStringList unchecked(const QStringList &system, const QStringList &installed);

// "English (United States)" for "en_US"; the name itself for one Qt does not know.
QString name_of(const QString &dictionary);
QString names_of(const QStringList &dictionaries);

}  // namespace spelling
