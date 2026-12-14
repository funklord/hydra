#pragma once

#include <QString>

// **What a page's console says, as the log may keep it** (the 0.72-022
// trial, 2026-12-14: a long Messenger reading wrote 10 MB of log, two thirds
// of it "Refused to connect to 'data:image/jpeg;base64,...'" -- the start of
// the holder's own photos, in a log file). The engine echoes a page's console
// whole; these two are what stands between that and the log.
namespace console_log {

// The line with each data: URL's payload cut to "<N chars>", and the whole
// capped at 500 characters. What the page wrote stays recognisable; what it
// carried does not reach the log.
QString safe(const QString &line);

// **A line said again is counted, not repeated.** `next` answers whether
// `line` should be printed now, and with what: the first time as it is, then
// at the 2nd, 4th, 8th... time with "(N times)" after it, so a page saying
// one thing ten thousand times costs about fourteen lines. A different line
// starts the count over.
class repeats {
public:
	bool next(const QString &line, QString *print);
private:
	QString m_last;
	long    m_count = 0;
};

}  // namespace console_log
