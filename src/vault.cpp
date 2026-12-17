#include "vault.h"

#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QUrl>

#include <algorithm>

// What the vault's thread holds, and no other touches once it is made.
struct vault::open_file {
	QString    path;
	kdbx::file file;
	QByteArray as_read;      // what `file` was read from, to tell a change by
	QDateTime  stamp;
	qint64     size = -1;

	bool moved_on() const {
		const QFileInfo i(path);
		return !i.exists() || i.lastModified() != stamp || i.size() != size;
	}
	void stamped() {
		const QFileInfo i(path);
		stamp = i.lastModified();
		size  = i.size();
	}

	bool read_again(QString *error) {
		QFile f(path);
		if (!f.open(QIODevice::ReadOnly)) {
			*error = vault::tr("The password file could not be read: %1.").arg(f.errorString());
			return false;
		}
		const QByteArray bytes = f.readAll();
		if (bytes != as_read) {
			qInfo("vault: another program has changed the file; reading it again");
			QString why;
			if (!file.reopen(bytes, &why)) {
				qWarning("vault: the changed file does not open: %s", qPrintable(why));
				*error = vault::tr("Another program changed the password file, and it no longer opens with the same "
				                   "password. Lock it and open it again.");
				return false;
			}
			as_read = bytes;
		}
		stamped();
		return true;
	}

	// **Written whole or not at all, and the one before is kept beside it**,
	// under the name KeePassXC gives its own.
	bool put(const QByteArray &bytes, bool *moved, QString *error) {
		// **Looked at once more, right before.** Making the key slow takes a
		// second or more, and another program may have written in it: that
		// would be lost, and not in the copy either.
		*moved = false;
		QFile now(path);
		if (as_read.isEmpty() ? now.exists() : !now.open(QIODevice::ReadOnly) || now.readAll() != as_read) {
			*moved = true;
			*error = as_read.isEmpty() ? vault::tr("There is a file of that name already.")
			                           : vault::tr("Another program keeps changing the password file; nothing was written.");
			return false;
		}
		now.close();
		if (!as_read.isEmpty()) {
			const QFileInfo i(path);
			QSaveFile before(i.path() + QLatin1Char('/') + i.completeBaseName() + QLatin1String(".old.kdbx"));
			if (!before.open(QIODevice::WriteOnly) || before.write(as_read) != as_read.size() ||
			    !before.setPermissions(QFile::ReadOwner | QFile::WriteOwner) || !before.commit()) {
				*error = vault::tr("The copy of the file as it was could not be written, so nothing was changed: %1.")
				           .arg(before.errorString());
				return false;
			}
		}
		const bool fresh = !QFileInfo::exists(path);
		QSaveFile  out(path);
		if (!out.open(QIODevice::WriteOnly) || out.write(bytes) != bytes.size() ||
		    (fresh && !out.setPermissions(QFile::ReadOwner | QFile::WriteOwner)) || !out.commit()) {
			*error = vault::tr("The password file could not be written: %1.").arg(out.errorString());
			return false;
		}
		as_read = bytes;
		stamped();
		return true;
	}

	QList<kdbx::entry> listed() const {
		QList<kdbx::entry> all = file.entries();
		for (kdbx::entry &e : all)
			e.password.clear();
		return all;
	}
};

vault::vault(QObject *parent) : QObject(parent) {
	m_thread.setMaxThreadCount(1);
	m_idle.setSingleShot(true);
	connect(&m_idle, &QTimer::timeout, this, [this] {
		if (m_held > 0) {
			qDebug("vault: unused, and somebody is in the middle of something; not locked yet");
			m_idle.start();
			return;
		}
		qInfo("vault: locked after %d minutes without use", m_idle.interval() / 60000);
		lock();
	});
}

vault::~vault() {
	++m_turn;
	m_thread.waitForDone();
}

QString vault::file_name() const { return QFileInfo(m_path).fileName(); }

void vault::set_lock_after(int minutes) {
	m_idle.setInterval(qMax(0, minutes) * 60000);
	used();
}

void vault::used() {
	if (m_state == state::open && m_idle.interval() > 0)
		m_idle.start();
	else
		m_idle.stop();
}

void vault::hold() { ++m_held; }
void vault::let_go() {
	m_held = qMax(0, m_held - 1);
	used();
}

void vault::run(std::function<std::function<void(bool)>(open_file &)> job) {
	const std::shared_ptr<open_file> file = m_file;
	const int                        turn = m_turn;
	QPointer<vault>                  self(this);
	m_thread.start([this, self, file, turn, job = std::move(job)] {
		std::function<void(bool)> then = job(*file);
		// The pool is waited for before this object goes, so it is here still.
		QMetaObject::invokeMethod(this, [self, turn, then = std::move(then)] {
			if (self && then)
				then(self->m_turn == turn);
		}, Qt::QueuedConnection);
	});
}

void vault::begin(const QString &path, const QString &password, const QString &key_file, bool make) {
	lock();
	m_path  = QFileInfo(path).absoluteFilePath();
	m_error.clear();
	m_state = state::busy;
	m_file  = std::make_shared<open_file>();
	m_file->path = m_path;
	emit changed();
	auto with = std::make_shared<kdbx::key>();
	with->set_password(password);
	run([this, with, key_file, make](open_file &f) -> std::function<void(bool)> {
		QString error;
		bool    ok = true;
		if (!key_file.isEmpty()) {
			QFile k(key_file);
			if (!k.open(QIODevice::ReadOnly)) {
				error = tr("The key file could not be read: %1.").arg(k.errorString());
				ok    = false;
			} else if (k.size() > (16 << 20)) {
				error = tr("That key file is over 16 MB, which no key file is.");
				ok    = false;
			} else {
				ok = with->set_key_file(k.readAll(), &error);
			}
		}
		if (ok && with->empty()) {
			error = tr("A password or a key file is needed.");
			ok    = false;
		}
		if (ok && make) {
			if (QFileInfo::exists(f.path)) {
				error = tr("There is a file of that name already.");
				ok    = false;
			} else {
				f.file = kdbx::file::create(*with, QFileInfo(f.path).completeBaseName(), &error);
				const QByteArray bytes = error.isEmpty() ? f.file.save(&error) : QByteArray();
				bool moved = false;
				ok = !bytes.isEmpty() && f.put(bytes, &moved, &error);
			}
		} else if (ok) {
			QFile in(f.path);
			if (!in.open(QIODevice::ReadOnly)) {
				error = tr("The password file could not be read: %1.").arg(in.errorString());
				ok    = false;
			} else {
				f.as_read = in.readAll();
				f.stamped();
				ok = f.file.open(f.as_read, *with, &error);
			}
		}
		const QList<kdbx::entry> all   = ok ? f.listed() : QList<kdbx::entry>();
		const QString            about = ok ? f.file.about() : QString();
		return [this, ok, error, all, about](bool still) {
			if (!still)
				return;
			if (ok) {
				m_was_open = true;
				qInfo("vault: open, %s, %lld entries", qPrintable(about), qint64(all.size()));
				m_state   = state::open;
				m_entries = all;
				m_about   = about;
				used();
			} else {
				qInfo("vault: not opened: %s", qPrintable(error));
				lock();
				m_error = error;
			}
			emit changed();
		};
	});
}

void vault::open(const QString &path, const QString &password, const QString &key_file) {
	begin(path, password, key_file, false);
}
void vault::create(const QString &path, const QString &password, const QString &key_file) {
	begin(path, password, key_file, true);
}

void vault::lock() {
	if (m_state == state::closed)
		return;
	++m_turn;
	m_idle.stop();
	m_file.reset();   // the thread's last use of it wipes it
	m_entries.clear();
	m_about.clear();
	m_error.clear();
	m_state = state::closed;
	emit changed();
}

void vault::refresh() {
	if (!is_open())
		return;
	run([this](open_file &f) -> std::function<void(bool)> {
		QString error;
		if (!f.moved_on())
			return {};
		const bool               ok  = f.read_again(&error);
		const QList<kdbx::entry> all = ok ? f.listed() : QList<kdbx::entry>();
		return [this, ok, all, error](bool still) {
			if (!still)
				return;
			if (ok)
				m_entries = all;
			m_error = error;
			emit changed();
		};
	});
}

void vault::password(const QByteArray &uuid, std::function<void(const QString &)> then) {
	if (!is_open())
		return;
	used();
	run([uuid, then](open_file &f) -> std::function<void(bool)> {
		QString error;
		if (f.moved_on())
			f.read_again(&error);
		const kdbx::entry e = f.file.find(uuid);
		const QString     p = e.uuid.isEmpty() ? QString() : e.password.isNull() ? QStringLiteral("") : e.password;
		return [then, p](bool still) {
			if (still)
				then(p);
		};
	});
}

void vault::write(edit what, answer then) {
	if (!is_open()) {
		then(false, tr("The password file is locked."));
		return;
	}
	used();
	run([this, what, then](open_file &f) -> std::function<void(bool)> {
		QString error;
		bool    ok = false, moved = true;
		for (int i = 0; i < 4 && moved; ++i) {
			moved = false;
			if (!f.read_again(&error))
				break;
			error = what(f.file);
			if (error.isEmpty()) {
				const QByteArray bytes = f.file.save(&error);
				ok = !bytes.isEmpty() && f.put(bytes, &moved, &error);
			}
			if (ok)
				break;
			// What is open must be what is in the file. Where it cannot be had
			// back now, the next to ask reads it, and does not go on from this.
			QString why;
			if (!f.file.reopen(f.as_read, &why)) {
				qWarning("vault: the file as it was does not open again: %s", qPrintable(why));
				f.as_read.clear();
				f.size = -1;
				break;
			}
			if (moved)
				qInfo("vault: the file was changed while a change was being written; once more");
		}
		if (!ok)
			qWarning("vault: a change was not written: %s", qPrintable(error));
		const bool               good = !f.as_read.isEmpty();
		const QList<kdbx::entry> all  = good ? f.listed() : QList<kdbx::entry>();
		// Told even if it was locked since: somebody believes it is saved.
		return [this, ok, good, error, all, then](bool still) {
			if (still && good)
				m_entries = all;
			if (ok)
				qInfo("vault: a change was written, %lld entries", qint64(all.size()));
			then(ok, error);
			if (still)
				emit changed();
		};
	});
}

void vault::add(const kdbx::entry &e, answer then) {
	write([e](kdbx::file &f) { return f.add(e).isEmpty() ? tr("The file has nowhere to put an entry.") : QString(); },
	      std::move(then));
}

void vault::change(const kdbx::entry &was, const kdbx::entry &now, answer then) {
	write([was, now](kdbx::file &f) {
		kdbx::entry there = f.find(was.uuid);
		if (there.uuid.isEmpty())
			return tr("That entry is not in the file any more.");
		for (const auto of : { &kdbx::entry::title, &kdbx::entry::login, &kdbx::entry::url, &kdbx::entry::notes }) {
			if (now.*of == was.*of || there.*of == now.*of)
				continue;
			if (there.*of != was.*of)
				return tr("Another program changed the same part of this entry meanwhile, so nothing was written. "
				          "Open it again to see it.");
			there.*of = now.*of;
		}
		if (!now.password.isEmpty())
			there.password = now.password;
		return f.change(there) ? QString() : tr("That entry is not in the file any more.");
	}, std::move(then));
}

void vault::remove(const QByteArray &uuid, answer then) {
	write([uuid](kdbx::file &f) { return f.remove(uuid) ? QString() : tr("That entry is not in the file any more."); },
	      std::move(then));
}

void vault::request_logins(const QString &origin, int request_tag) {
	if (!is_open())
		return;
	used();
	run([this, origin, request_tag](open_file &f) -> std::function<void(bool)> {
		QString error;
		if (f.moved_on())
			f.read_again(&error);   // the old answer is better than none
		QList<credential>        own, under;
		const QList<kdbx::entry> all = f.file.entries();
		for (const kdbx::entry &e : all) {
			if (e.in_bin || e.expired || e.hidden || e.password.isEmpty())
				continue;
			kdbx::whose best = kdbx::is_for(e.url, origin);
			for (const QString &more : e.more_urls)
				best = std::max(best, kdbx::is_for(more, origin));
			if (best != kdbx::whose::nobodys)
				(best == kdbx::whose::itself ? own : under)
				  << credential{ e.title, e.login, e.password, QString::fromLatin1(e.uuid.toHex()) };
		}
		const QList<kdbx::entry> list = f.listed();
		return [this, request_tag, own, under, list](bool still) {
			if (still)
				m_entries = list;
			emit logins(request_tag, still ? own : QList<credential>(), still ? under : QList<credential>(), !still);
		};
	});
}

void vault::save_login(const QString &origin, const QString &login, const QString &password,
                       const QString &uuid, int request_tag) {
	const auto said = [this, request_tag](bool ok, const QString &why) {
		emit login_saved(request_tag, ok, ok ? tr("Saved to %1.").arg(file_name()) : why);
	};
	const QByteArray id = QByteArray::fromHex(uuid.toLatin1());
	kdbx::entry      e;
	e.title    = QUrl(origin).host();
	e.login    = login;
	e.password = password;
	e.url      = origin;
	write([id, e](kdbx::file &f) {
		kdbx::entry there = f.find(id);
		// The one it was for is gone, and the password is wanted all the same.
		if (there.uuid.isEmpty() || there.in_bin)
			return f.add(e).isEmpty() ? tr("The file has nowhere to put an entry.") : QString();
		there.login    = e.login;
		there.password = e.password;
		return f.change(there) ? QString() : tr("That entry is not in the file any more.");
	}, said);
}

QString vault::new_password(int length) {
	// Without the four that are read for one another. A site that wants one of
	// each kind gets it: drawn again until it has.
	static const QString kinds[] = { QStringLiteral("abcdefghijkmnopqrstuvwxyz"), QStringLiteral("ABCDEFGHJKLMNPQRSTUVWXYZ"),
	                                 QStringLiteral("23456789"), QStringLiteral("!#%+-=?@_") };
	const QString all = kinds[0] + kinds[1] + kinds[2] + kinds[3];
	for (;;) {
		QString p;
		for (int i = 0; i < qMax(8, length); ++i)
			p += all[qsizetype(QRandomGenerator::system()->bounded(quint32(all.size())))];
		bool every = true;
		for (const QString &k : kinds)
			every = every && std::any_of(p.cbegin(), p.cend(), [&k](QChar c) { return k.contains(c); });
		if (every)
			return p;
	}
}
