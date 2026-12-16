#pragma once

#include <QString>

// **Where this run keeps what it remembers, asked in one place.** The person's
// own directories, or the ones a private window was given (private_session.h),
// which go when it does.
//
// Everything Hydra stores goes through here rather than to `QStandardPaths`,
// and `tool/seam_check.py` holds the sources to it: a store that asked Qt by
// itself would write a private window's trace into the person's own files, and
// nothing on screen would say so. Not done by moving XDG_DATA_HOME, which the
// programs started from here inherit: a mail client opened by a link would
// come up with none of its mail.
namespace data_dirs {

QString data();    // AppDataLocation, or the private one
QString cache();   // CacheLocation, or the private one

void redirect(const QString &data, const QString &cache);

}  // namespace data_dirs
