#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QList>
#include <QString>

#include <memory>

// A KeePass database file: opened with its password and key file, changed,
// and written again (project.md, #vault-file). Versions 3.1 and 4, as KeePass,
// KeePassXC, KeePassDX and the rest read and write them.
//
// **Nothing is dropped that is not understood.** The XML is kept whole and
// only what is changed is touched, since another program's icons, history,
// auto-type and own data are in it too. A file is written in the version it
// was read in.
//
// No file and no window in here: bytes in, bytes out.
namespace kdbx {

// An element and what is in it. The format has no text beside elements.
struct element {
	QString                         name;
	QList<QPair<QString, QString>>  attributes;
	QString                         text;
	// A protected value that is no text, as version 3 may keep an attachment:
	// the bytes, since `text` would not give them back.
	QByteArray                      bytes;
	QList<std::shared_ptr<element>> children;

	element *child(const char *of) const;                 // the first, or null
	element *made(const char *of);                        // the first, or a new one last
	QString  text_of(const char *of) const;               // empty where there is none
	QString  attribute(const char *of) const;
	void     set_attribute(const char *of, const QString &value);
	std::shared_ptr<element> copy() const;
};

// What opens a file. Hashed at once; the password itself is not kept.
class key {
public:
	void set_password(const QString &password);
	// A key file as any of these programs makes them: KeePass's XML (1.0 and
	// 2.0), 32 bytes, 64 hexadecimal digits, or any other file, by its hash.
	// False with `error` where an XML one is damaged.
	bool set_key_file(const QByteArray &contents, QString *error);
	bool empty() const { return m_password.isEmpty() && m_file.isEmpty(); }
	QByteArray composite() const;
	~key();

private:
	QByteArray m_password, m_file;
};

struct entry {
	QByteArray uuid;
	QString    title, login, password, url, notes;
	QStringList more_urls;          // KeePassXC's and Keepass2Android's additional ones
	QString    group;               // the folders it is in, as "A / B"
	QDateTime  modified;
	bool       expired = false;
	bool       in_bin  = false;     // deleted, and still in the recycle bin
	bool       hidden  = false;     // KeePassXC's "hide from the browser", its own or its folder's
};

class file {
public:
	file();
	~file();
	file(file &&) noexcept;
	file &operator=(file &&) noexcept;

	// A new one, as KeePassXC makes them: version 4, AES-256, Argon2id.
	static file create(const key &with, const QString &name, QString *error);

	// Takes as long as the file's own key derivation asks, a second or so by
	// design: not for the window's thread. `error` is in words for a person;
	// a wrong password is only told from a damaged file where the format can.
	bool open(const QByteArray &bytes, const key &with, QString *error);
	// Again from new bytes of the same file, with what opened it before. Fast
	// unless its derivation was changed.
	bool reopen(const QByteArray &bytes, QString *error);
	// Empty with `error` where it could not. Read back and compared first.
	QByteArray save(QString *error);

	QString      name() const;
	QString      about() const;     // "KDBX 4.0, AES-256, Argon2d": for a person
	QList<entry> entries() const;   // the bin's too, marked
	entry        find(const QByteArray &uuid) const;
	// The document itself, for a test to look in.
	element     *document() const;

	// Each changes one entry as the other programs would: what it was goes to
	// its history, its times move, and a deleted one goes to the recycle bin
	// where the file has that on. False where there is no such entry.
	QByteArray add(const entry &e);             // its new uuid
	bool       change(const entry &e);          // by uuid: title, login, password, url, notes
	bool       remove(const QByteArray &uuid);

private:
	struct state;
	std::unique_ptr<state> m;
};

// Whether an entry with `entry_url` is for the page at `origin`: the same
// scheme and port, and its host (`itself`, with or without `www.`) or one
// under it. The second may be somebody else's, as every blog on one host is,
// so what is kept for the host goes there only when a person says so.
enum class whose { nobodys, under, itself };
whose is_for(const QString &entry_url, const QString &origin);

// New files with a key derivation that costs nothing, for a suite that makes
// and saves dozens. Never for a file anybody keeps.
void cheap_for_test(bool on);
// A block of version 3's inner keystream, for a suite to hold against another's.
QByteArray salsa20(const QByteArray &key, quint64 block);

// False where this build lacks what reading one takes.
bool supported();

}  // namespace kdbx
