#pragma once

#include <QByteArray>
#include <QString>

class QFile;

// Reading and writing a file a person chose, which on Android is a *document*:
// an address from the system's picker and no place. Found with the KeePass
// files (project.md, #vault-file), and true of whatever else goes through it.
namespace document_file {

// Nothing can be put beside one or renamed over it, only written into.
bool is_document(const QString &path);

// To its end, and not to the size it is said to have: Android goes on giving
// the old one after another program has written it.
QByteArray whole(QFile &open);

// `bytes` and nothing after them. A place gets a new file put over the old one,
// whole or not at all; a document is written into and cut to its length by
// hand, since Qt never truncates one (6.12.0). False with `why`.
bool write(const QString &path, const QByteArray &bytes, QString *why);

}  // namespace document_file
