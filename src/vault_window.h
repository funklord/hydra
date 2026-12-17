#pragma once

#include <QDialog>

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QStackedWidget;
class QTreeWidget;
class empty_state;
class vault;
namespace kdbx { struct entry; }

// Tools > Passwords > KeePass File: a password file opened in Hydra, its
// entries found, copied, added, changed and deleted (vault.h, project.md
// #vault-file). Closing the window leaves the file open, for pages; Lock, or
// a while without use, closes that.
class vault_window : public QDialog {
	Q_OBJECT
public:
	explicit vault_window(vault *v, QWidget *parent = nullptr);

	// The file opened last, for the menu and for a page that asks while it is
	// locked. Only its place is kept, never what opens it.
	static QString last_path();
	static int     lock_minutes();

signals:
	// The page in front may have a form that was waiting for this.
	void opened();

private:
	QWidget *made_lock_page();
	QWidget *made_list_page();
	void     follow();              // the vault's state, shown
	void     fill();
	void     open_or_create(bool make);
	void     edit(const QByteArray &uuid);   // empty for a new one
	void     remove();
	void     copy(bool the_password);
	void     say(const QString &text);
	QByteArray chosen() const;
	void     set_path(const QString &path);
	QString  path() const;

	vault          *m_vault;
	QString         m_document;   // the address behind the name shown, on Android
	QStackedWidget *m_pages    = nullptr;
	QLineEdit      *m_path     = nullptr, *m_password = nullptr, *m_key_file = nullptr;
	QPushButton    *m_open     = nullptr, *m_new = nullptr, *m_earlier = nullptr;
	QLabel         *m_said     = nullptr;
	QLabel         *m_about    = nullptr;
	QLineEdit      *m_find     = nullptr;
	QTreeWidget    *m_list     = nullptr;
	empty_state    *m_empty    = nullptr;
	QPushButton    *m_add = nullptr, *m_edit = nullptr, *m_remove = nullptr;
	QPushButton    *m_copy_login = nullptr, *m_copy_password = nullptr;
	QComboBox      *m_after    = nullptr;
	bool            m_was_open = false;
};
