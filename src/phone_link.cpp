#include "phone_link.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QLocalSocket>
#include <QLoggingCategory>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <QStringList>
#include <QSysInfo>
#include <QTimer>
#include <QUrl>

namespace {

Q_LOGGING_CATEGORY(lc_link, "hydra.phone_link")

const char k_host[] = "phoneLink/host";
const char k_name[] = "phoneLink/name";
// How long a phone is waited for while somebody walks over to it.
constexpr int k_join_seconds = 300;

// Hydra's one settings file, named as everywhere else: a bare QSettings is
// another file, which no export or import of the settings would carry.
QSettings settings() {
	return QSettings(QSettings::IniFormat, QSettings::UserScope, "hydra", "hydra");
}

}  // namespace

phone_link::phone_link(const QString &dir, const QString &helper, QObject *parent)
    : QObject(parent), m_dir(dir), m_helper(helper) {}

phone_link::~phone_link() {
	if (!m_process)
		return;
	m_process->disconnect(this);
	// Its standard input closing is what tells it to end.
	m_process->closeWriteChannel();
	if (!m_process->waitForFinished(1500)) {
		m_process->kill();
		m_process->waitForFinished(500);
	}
}

QString phone_link::default_dir() {
	return QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)).filePath("link");
}

QString phone_link::helper_path() {
	const QDir here(QCoreApplication::applicationDirPath());
	for (const char *at : { "hydra-link", "../lib/hydra/hydra-link" }) {
		const QFileInfo f(here.filePath(at));
		if (f.isFile() && f.isExecutable())
			return f.canonicalFilePath();
	}
	return QString();
}

QString phone_link::number_of(const QUrl &tel) {
	if (tel.scheme().compare(QLatin1String("tel"), Qt::CaseInsensitive) != 0)
		return QString();
	// Past the first `;` are parameters: an extension, a context.
	const QString said = tel.path(QUrl::FullyDecoded).section(QLatin1Char(';'), 0, 0).trimmed();
	QString number;
	for (const QChar c : said) {
		if (c >= QLatin1Char('0') && c <= QLatin1Char('9'))
			number += c;
		else if (c == QLatin1Char('+') && number.isEmpty())
			number += c;
		else if (!QStringLiteral(" -.()/").contains(c) && c.unicode() != 0xA0)
			return QString();
	}
	const int digits = int(number.size()) - (number.startsWith(QLatin1Char('+')) ? 1 : 0);
	return digits < 3 || digits > 20 ? QString() : number;
}

QString phone_link::key_in(const QString &code) {
	if (!code.startsWith(QLatin1String("FZI1:")))
		return QString();
	QByteArray raw;
	quint32 held = 0;
	int bits = 0;
	for (const QChar c : code.mid(5)) {
		int v = -1;
		if (c >= QLatin1Char('A') && c <= QLatin1Char('Z'))
			v = c.unicode() - 'A';
		else if (c >= QLatin1Char('2') && c <= QLatin1Char('7'))
			v = c.unicode() - '2' + 26;
		if (v < 0)
			return QString();
		held = (held << 5) | quint32(v);
		bits += 5;
		if (bits >= 8) {
			bits -= 8;
			raw += char((held >> bits) & 0xff);
			held &= (1u << bits) - 1;
		}
	}
	return raw.size() < 32 ? QString() : QString::fromLatin1(raw.left(32).toHex());
}

bool phone_link::paired() const {
	return !settings().value(k_host).toString().isEmpty();
}

QString phone_link::phone_name() const {
	const QString name = settings().value(k_name).toString();
	return name.isEmpty() ? tr("your phone") : name;
}

void phone_link::start() {
#ifndef Q_OS_ANDROID
	if (m_process)
		return;
	if (m_helper.isEmpty() || !QDir().mkpath(m_dir)) {
		qCWarning(lc_link, "not started: %s", m_helper.isEmpty()
		          ? "there is no hydra-link beside this Hydra"
		          : qPrintable("no directory can be made at " + m_dir));
		emit said(m_helper.isEmpty() ? tr("This Hydra was installed without its link to a phone.")
		                             : tr("The link to the phone has nowhere to keep its keys."), true);
		return;
	}
	QFile::setPermissions(m_dir, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
	m_process = new QProcess(this);
	m_process->setProcessChannelMode(QProcess::MergedChannels);
	connect(m_process, &QProcess::readyRead, this, [this] {
		// Read outside the entry: one that is off does not evaluate what it
		// would say, and the line would stay there to be found again.
		while (m_process && m_process->canReadLine()) {
			const QByteArray line = m_process->readLine().trimmed();
			qCDebug(lc_link, "hydra-link: %s", line.constData());
		}
	});
	const auto gone = [this] {
		if (!m_process)
			return;
		qCWarning(lc_link, "hydra-link ended (%s); started again when next needed",
		          qPrintable(m_process->errorString()));
		m_process->deleteLater();
		m_process = nullptr;
	};
	connect(m_process, &QProcess::finished, this, gone);
	connect(m_process, &QProcess::errorOccurred, this, [gone](QProcess::ProcessError e) {
		if (e == QProcess::FailedToStart)
			gone();
	});
	m_process->start(m_helper, { "--fuzznet-dir=" + m_dir, "--socket=" + QDir(m_dir).filePath("s"),
	                             "--udp-port=0", "--fuzznet-service=1", "--fuzznet-product=6" });
	qCInfo(lc_link, "started hydra-link for %s", paired() ? "the paired phone" : "pairing");
#endif
}

void phone_link::ask(const QString &line, std::function<void(const QString &)> done, int within_ms) {
	auto *socket = new QLocalSocket(this);
	auto *limit = new QTimer(socket);
	limit->setSingleShot(true);
	// Once, whichever comes first: the answer, a failure or the time.
	const auto finish = [socket, limit, done](const QString &answer) {
		limit->stop();   // deleted with the socket, which is later
		socket->disconnect();
		socket->deleteLater();
		done(answer);
	};
	connect(socket, &QLocalSocket::connected, socket, [socket, line] { socket->write(line.toUtf8() + '\n'); });
	connect(socket, &QLocalSocket::readyRead, socket, [socket, finish] {
		if (socket->canReadLine())
			finish(QString::fromUtf8(socket->readLine()).trimmed());
	});
	connect(socket, &QLocalSocket::errorOccurred, socket, [finish] { finish(QString()); });
	connect(limit, &QTimer::timeout, socket, [finish] { finish(QString()); });
	limit->start(within_ms);
	socket->connectToServer(QDir(m_dir).filePath("s"));
}

void phone_link::when_serving(std::function<void()> then, int tries) {
	start();
	ask("get prekey", [this, then, tries, kept = m_forgotten](const QString &answer) {
		// Forgotten since: asking on would start it again, with new keys.
		if (kept != m_forgotten)
			return;
		// `ok` and the prekey, the host's key 64 digits from its fifth.
		const QString prekey = answer.section(QLatin1Char(' '), 1, 1);
		if (answer.startsWith(QLatin1String("ok ")) && prekey.size() >= 68) {
			emit own_fingerprint(prekey.mid(4, 16));
			then();
		} else if (tries > 0) {
			QTimer::singleShot(200, this, [this, then, tries, kept] {
				if (kept == m_forgotten)
					when_serving(then, tries - 1);
			});
		} else {
			qCWarning(lc_link, "hydra-link does not answer at %s: \"%s\"", qPrintable(m_dir), qPrintable(answer));
#ifdef Q_OS_ANDROID
			emit said(tr("The link is not running. It needs Hydra's notification access: turn it on in "
			             "Tools > Notifications, then try again."), true);
#else
			emit said(tr("The link to the phone did not start."), true);
#endif
		}
	}, 3000);
}

void phone_link::look() {
	const int turn = ++m_turn;
	when_serving([this, turn] {
		ask("fetch offer", [this, turn](const QString &sent) {
			if (turn != m_turn)
				return;
			if (!sent.startsWith(QLatin1String("ok"))) {
				qCWarning(lc_link, "could not look for a phone: \"%s\"", qPrintable(sent));
				emit said(tr("Could not look on this network: %1").arg(sent), true);
				return;
			}
			QTimer::singleShot(2000, this, [this, turn] {
				ask("list offer", [this, turn](const QString &listed) {
					if (turn != m_turn)
						return;
					QList<found_phone> phones;
					const QStringList rows = listed.split(QLatin1Char(' '), Qt::SkipEmptyParts).mid(2);
					for (const QString &row : rows) {
						const QString code = row.section(QLatin1Char(','), 2);
						const QString finger = row.section(QLatin1Char(','), 1, 1);
						// The key it joins by has to be the key it is shown by.
						if (finger.size() == 16 && key_in(code).startsWith(finger))
							phones << found_phone{ QUrl::fromPercentEncoding(row.section(QLatin1Char(','), 0, 0).toUtf8()),
							                       finger, code };
						else
							qCWarning(lc_link, "an offer left out: its key is not the one in its code");
					}
					qCInfo(lc_link, "looked on this network: %d offering", int(phones.size()));
					emit found(phones);
				});
			});
		});
	});
}

void phone_link::join(const found_phone &phone) {
	const int turn = ++m_turn;
	const QString key = key_in(phone.code), name = phone.name.left(40);
	ask("add join " + phone.code, [this, turn, key, name](const QString &answer) {
		if (turn != m_turn)
			return;
		if (!answer.startsWith(QLatin1String("ok"))) {
			qCWarning(lc_link, "not asking to join: \"%s\"", qPrintable(answer));
			emit said(tr("Could not ask %1: %2").arg(name, answer), true);
			return;
		}
		await_joined(key, name, turn, k_join_seconds);
	});
}

void phone_link::await_joined(const QString &key, const QString &name, int turn, int left) {
	if (turn != m_turn)
		return;
	if (left <= 0) {
		qCInfo(lc_link, "%s let nobody in within %d s", qPrintable(name), k_join_seconds);
		emit said(tr("%1 did not let this computer in.").arg(name), true);
		return;
	}
	// hydra-link starts itself again once it is let in, so silence is normal.
	ask("rrpc hydrahere at " + key, [this, key, name, turn, left](const QString &answer) {
		if (turn != m_turn)
			return;
		if (answer != QLatin1String("ok here")) {
			QTimer::singleShot(1000, this, [=, this] { await_joined(key, name, turn, left - 1); });
			return;
		}
		QSettings s = settings();
		s.setValue(k_host, key);
		s.setValue(k_name, name);
		qCInfo(lc_link, "paired with %s", qPrintable(name));
		emit joined(name);
	}, 4000);
}

void phone_link::stop_joining() {
	++m_turn;
}

void phone_link::forget() {
	++m_turn;
	++m_dialled;
	++m_forgotten;
	QSettings s = settings();
	s.remove(k_host);
	s.remove(k_name);
	if (m_process) {
		m_process->disconnect(this);
		m_process->closeWriteChannel();
		if (!m_process->waitForFinished(3000)) {
			m_process->kill();
			m_process->waitForFinished(1000);
		}
		m_process->deleteLater();
		m_process = nullptr;
	}
	// The link's own store and nothing else: this made it, and its name ends
	// in what default_dir() gives it.
	if (QFileInfo(m_dir).isAbsolute() && QFileInfo(m_dir).fileName() == QLatin1String("link") &&
	    !QDir(m_dir).removeRecursively())
		qCWarning(lc_link, "the link's keys could not all be removed from %s", qPrintable(m_dir));
	qCInfo(lc_link, "the phone is forgotten, and this computer's keys for it");
}

void phone_link::dial(const QString &number) {
	if (!paired())
		return;
	emit said(tr("Asking %1 to call %2...").arg(phone_name(), number), false);
	// The last number clicked is the one wanted: an earlier one still being
	// tried would reach the phone after it and take its place there.
	const int dialled = ++m_dialled;
	when_serving([this, number, dialled] { try_dial(number, dialled, 5); });
}

void phone_link::try_dial(const QString &number, int dialled, int left) {
	if (dialled != m_dialled) {
		qCInfo(lc_link, "a number not yet through to the phone is dropped: another was clicked, or the phone forgotten");
		return;
	}
	const QString host = settings().value(k_host).toString();
	ask("rrpc hydradial at " + host + ' ' + number, [this, number, dialled, left](const QString &answer) {
		if (dialled != m_dialled)
			return;
		if (answer == QLatin1String("ok asked")) {
			qCInfo(lc_link, "%s is asking whether to call", qPrintable(phone_name()));
			emit said(tr("Tap Call on %1 to call %2.").arg(phone_name(), number), false);
			return;
		}
		if (answer == QLatin1String("ok refused") || left <= 0) {
			qCWarning(lc_link, "the number did not reach %s: \"%s\"", qPrintable(phone_name()), qPrintable(answer));
			emit said(answer == QLatin1String("ok refused")
			            ? tr("%1 would not take %2.").arg(phone_name(), number)
			            : tr("%1 does not answer. Is it on the same network?").arg(phone_name()), true);
			return;
		}
		// Its address may be another than it was: looked for by its key on
		// this network, and asked again.
		qCDebug(lc_link, "no answer yet (\"%s\"); looking for the phone on this network", qPrintable(answer));
		ask("fetch lan", [this, number, dialled, left](const QString &) {
			QTimer::singleShot(1500, this, [this, number, dialled, left] { try_dial(number, dialled, left - 1); });
		});
	}, 5000);
}

void phone_link::offer() {
	const int turn = ++m_turn;
	when_serving([this, turn] {
		ask("add offer " + QString::number(k_join_seconds), [this, turn](const QString &answer) {
			if (turn != m_turn)
				return;
			if (!answer.startsWith(QLatin1String("ok"))) {
				qCWarning(lc_link, "cannot be found by a computer: \"%s\"", qPrintable(answer));
				emit said(answer.contains(QLatin1String("net/address"))
				            ? tr("This phone is not on a Wi-Fi network.")
				            : tr("This phone cannot be found: %1").arg(answer), true);
				return;
			}
			qCInfo(lc_link, "can be found by a computer for %d s", k_join_seconds);
			emit said(tr("On the computer, choose Find my phone. This phone can be found for five minutes."), false);
			watch_waiting(turn);
		});
	});
}

void phone_link::watch_waiting(int turn) {
	ask("list invite", [this, turn](const QString &answer) {
		if (turn != m_turn)
			return;
		QStringList keys;
		const QStringList words = answer.split(QLatin1Char(' '), Qt::SkipEmptyParts).mid(2);
		for (const QString &word : words)
			if (word.size() == 64)
				keys << word;
		emit waiting(keys);
		QTimer::singleShot(1000, this, [this, turn] {
			if (turn == m_turn)
				watch_waiting(turn);
		});
	});
}

void phone_link::let_in(const QString &key) {
	ask("grant invite " + key, [this](const QString &answer) {
		const bool ok = answer == QLatin1String("ok");
		if (!ok)
			qCWarning(lc_link, "the computer was not let in: \"%s\"", qPrintable(answer));
		else
			qCInfo(lc_link, "a computer was let in");
		emit said(ok ? tr("Paired. Click a phone number on the computer to try it.")
		             : tr("The computer was not let in: %1").arg(answer), !ok);
		if (ok)
			end_offer();
	});
}

void phone_link::turn_away(const QString &key) {
	ask("remove invite " + key, [](const QString &answer) {
		qCInfo(lc_link, "a computer was turned away: \"%s\"", qPrintable(answer));
	});
}

void phone_link::end_offer() {
	++m_turn;
	ask("remove offer", [](const QString &) {});
}
