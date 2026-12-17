#pragma once

#include "kdbx_file.h"
#include "keepass_protocol.h"

#include <QObject>
#include <QThreadPool>
#include <QTimer>

#include <functional>
#include <memory>

// A KeePass file a person has opened in Hydra, with no KeePassXC running
// (project.md, #vault-file). It answers what `keepass_bridge` answers -- the
// logins for a page, a login to keep -- and what the Passwords window asks.
//
// **Nothing is opened unless somebody types its password here**, and it is
// locked again after a while without use and when Hydra ends. The file stays
// the truth: each change reads it again first, so what another program wrote
// meanwhile is kept, and replaces it whole.
//
// The slow part runs on a thread of its own, one thing at a time, and what
// is open lives there. This side has the entries without their passwords.
class vault : public QObject {
	Q_OBJECT
public:
	enum class state { closed, busy, open };

	explicit vault(QObject *parent = nullptr);
	~vault() override;

	static bool supported() { return kdbx::supported(); }

	state   now() const { return m_state; }
	bool    is_open() const { return m_state == state::open; }
	// Not open now, and was in this run: what a page saves can wait for it.
	bool    was_open() const { return m_was_open && m_state != state::open; }
	QString path() const { return m_path; }
	QString file_name() const;
	QString about() const { return m_about; }
	QString last_error() const { return m_error; }
	// Without their passwords; `password` has one.
	QList<kdbx::entry> entries() const { return m_entries; }

	// `password` null is none, which a key file alone is. Each ends in
	// `changed`, open or with `last_error` said.
	void open(const QString &path, const QString &password, const QString &key_file);
	// A new file, where there must be none.
	void create(const QString &path, const QString &password, const QString &key_file);
	// **A document that does not open may have been cut off while it was
	// written**, and Hydra keeps the one before of each (Android; project.md,
	// #vault-file). Where there is one after `open` has failed, and a place to
	// put it: the document itself is left alone, since what failed may be the
	// password.
	bool has_earlier() const { return !m_earlier.isEmpty(); }
	QDateTime earlier_from() const;
	bool save_earlier(const QString &path, QString *why) const;
	void lock();
	// After this long without use; 0 is never.
	void set_lock_after(int minutes);
	// Read again if another program has changed it.
	void refresh();
	// While somebody is in the middle of something -- an entry being written,
	// a question about saving one -- it does not lock by itself.
	void hold();
	void let_go();
	void used();

	using answer = std::function<void(bool ok, const QString &said)>;
	// Null where the entry is gone.
	void password(const QByteArray &uuid, std::function<void(const QString &)> then);
	void add(const kdbx::entry &e, answer then);
	// What differs between `was`, as it was shown, and `now`; the password too
	// where `now` has one. A field another program has changed meanwhile is
	// left as it is, and where both did, nothing is written and that is said.
	void change(const kdbx::entry &was, const kdbx::entry &now, answer then);
	void remove(const QByteArray &uuid, answer then);

	// As `keepass_bridge` has them, for the page's side.
	void request_logins(const QString &origin, int request_tag);
	void save_login(const QString &origin, const QString &login, const QString &password,
	                const QString &uuid, int request_tag);
	// Letters, digits and marks, from the system's own randomness.
	static QString new_password(int length = 20);

signals:
	void changed();
	// `entries` are the host's own; `under` are for a host this one is under
	// (kdbx::whose). Neither, and `locked`, where it was locked meanwhile.
	void logins(int request_tag, const QList<credential> &entries, const QList<credential> &under, bool locked);
	void login_saved(int request_tag, bool ok, const QString &message);

private:
	struct open_file;
	// Empty, or why not.
	using edit = std::function<QString(kdbx::file &)>;
	void begin(const QString &path, const QString &password, const QString &key_file, bool make);
	void write(edit what, answer then);
	// On the vault's thread, and back in this one, told whether the same file
	// is still open.
	void run(std::function<std::function<void(bool)>(open_file &)> job);

	state                      m_state = state::closed;
	QString                    m_path, m_about, m_error, m_earlier;
	QList<kdbx::entry>         m_entries;
	std::shared_ptr<open_file> m_file;
	int                        m_turn = 0;   // moves on at each lock
	int                        m_held = 0;
	bool                       m_was_open = false;
	QThreadPool                m_thread;
	QTimer                     m_idle;
};
