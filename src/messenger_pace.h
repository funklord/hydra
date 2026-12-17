#pragma once

#include <QDateTime>
#include <QList>
#include <QString>

// **How often Facebook is asked, whoever asks** (holder, 2026-12-17: "we
// don't wanna get banned from facebook"; project.md #messenger-pace). Every
// conversation opened and every ask for older lines that nobody is sitting at
// the window making -- another program's reading, the background download --
// is counted here, in one tally kept on disk, so that starting Hydra again
// does not start the hour again.
class messenger_pace {
public:
	// What is taken to be safe. Facebook publishes no figure for this; these
	// are a guess on the slow side of a person reading back.
	int min_delay_ms = 10000;   // between one ask and the next, drawn at
	int max_delay_ms = 25000;   // random from here to there
	int per_hour = 60;          // asks in any hour, over all readings
	int per_reading = 240;      // asks in one reading, and then it ends

	// Keep the tally in this file, and take up what it holds.
	void keep_in(const QString &file);

	bool may_ask(const QDateTime &now = QDateTime::currentDateTimeUtc()) const {
		return !free_at(now).isValid();
	}
	// When the next ask may be made; invalid where it may be now.
	QDateTime free_at(const QDateTime &now = QDateTime::currentDateTimeUtc()) const;
	void asked(const QDateTime &now = QDateTime::currentDateTimeUtc());
	int in_the_hour(const QDateTime &now = QDateTime::currentDateTimeUtc()) const;
	int delay_ms() const;

private:
	QString m_file;
	QList<qint64> m_asks;   // seconds since the epoch, oldest first
};
