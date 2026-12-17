#include "vault_window.h"

#include "empty_state.h"
#include "flow_layout.h"
#include "list_columns.h"
#include "settings_ui.h"
#include "vault.h"

#include <QClipboard>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFormLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QStackedWidget>
#include <QTextDocument>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace {

constexpr int k_default_minutes = 15;
constexpr int k_clipboard_ms    = 30000;

QSettings settings() {
	return QSettings(QSettings::IniFormat, QSettings::UserScope, QStringLiteral("hydra"), QStringLiteral("hydra"));
}

// On the clipboard for half a minute, and marked as a secret for the
// programs that keep a history of it.
void copy_secret(const QString &text) {
	auto *data = new QMimeData;
	data->setText(text);
	data->setData(QStringLiteral("x-kde-passwordManagerHint"), "secret");
	QGuiApplication::clipboard()->setMimeData(data);
	QTimer::singleShot(k_clipboard_ms, qApp, [text] {
		if (QGuiApplication::clipboard()->text() == text)
			QGuiApplication::clipboard()->clear();
	});
}

QToolButton *show_button(QLineEdit *of, QWidget *parent) {
	auto *b = new QToolButton(parent);
	b->setText(vault_window::tr("Show"));
	b->setCheckable(true);
	QObject::connect(b, &QToolButton::toggled, of, [of](bool on) {
		of->setEchoMode(on ? QLineEdit::Normal : QLineEdit::Password);
	});
	return b;
}

QWidget *beside(QWidget *wide, QList<QWidget *> others, QWidget *parent) {
	auto *w = new QWidget(parent);
	auto *h = new QHBoxLayout(w);
	h->setContentsMargins(0, 0, 0, 0);
	h->addWidget(wide, 1);
	for (QWidget *o : others)
		h->addWidget(o);
	w->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);   // a row takes no spare height
	return w;
}

}  // namespace

QString vault_window::last_path() { return settings().value("vault/path").toString(); }

int vault_window::lock_minutes() {
	return settings().value("vault/lock_after_minutes", k_default_minutes).toInt();
}

vault_window::vault_window(vault *v, QWidget *parent) : QDialog(parent), m_vault(v) {
	setObjectName("vault_window");
	setWindowTitle(tr("Passwords"));
	auto *box = new QVBoxLayout(this);
	m_pages = new QStackedWidget(this);
	m_pages->addWidget(made_lock_page());
	m_pages->addWidget(made_list_page());
	m_said = new QLabel(this);
	m_said->setObjectName("vault_said");
	m_said->setWordWrap(true);
	box->addWidget(m_said);
	box->addWidget(m_pages, 1);
	connect(m_vault, &vault::changed, this, &vault_window::follow);
	resize(760, 460);
	follow();
}

QWidget *vault_window::made_lock_page() {
	auto *page = new QWidget(this);
	auto *v    = new QVBoxLayout(page);
	auto *why  = new QLabel(tr("A KeePass file, opened here without KeePassXC. KeePass, KeePassXC and the phone programs "
	                           "read and write the same file. Its password is asked for each time and never kept."), page);
	why->setWordWrap(true);
	v->addWidget(why);
	auto *form = new QFormLayout;
	m_path = new QLineEdit(page);
	m_path->setObjectName("vault_path");
	set_path(last_path());
	// Typed over, it is what it says again.
	connect(m_path, &QLineEdit::textEdited, this, [this] { m_document.clear(); });
	auto *browse = new QPushButton(tr("&Browse..."), page);
	browse->setAutoDefault(false);
	connect(browse, &QPushButton::clicked, this, [this] {
#ifdef Q_OS_ANDROID
		// The picker goes by kinds of file and knows none of this one.
		const QString kinds = tr("All files (*)");
#else
		const QString kinds = tr("KeePass files (*.kdbx);;All files (*)");
#endif
		const QString p = QFileDialog::getOpenFileName(this, tr("Open a KeePass file"), path(), kinds);
		if (!p.isEmpty())
			set_path(p);
	});
	form->addRow(tr("&File:"), beside(m_path, { browse }, page));
	m_password = new QLineEdit(page);
	m_password->setObjectName("vault_password");
	m_password->setEchoMode(QLineEdit::Password);
	form->addRow(tr("&Password:"), beside(m_password, { show_button(m_password, page) }, page));
	m_key_file = new QLineEdit(settings().value("vault/key_file").toString(), page);
	m_key_file->setObjectName("vault_key_file");
	m_key_file->setPlaceholderText(tr("None"));
	auto *browse_key = new QPushButton(tr("B&rowse..."), page);
	browse_key->setAutoDefault(false);
	connect(browse_key, &QPushButton::clicked, this, [this] {
		const QString p = QFileDialog::getOpenFileName(this, tr("The key file"), m_key_file->text());
		if (!p.isEmpty())
			m_key_file->setText(p);
	});
	form->addRow(tr("&Key file, if it has one:"), beside(m_key_file, { browse_key }, page));
	v->addLayout(form);
	auto *buttons = new QHBoxLayout;
	m_new = new QPushButton(tr("&New File..."), page);
	m_new->setObjectName("vault_new");
	m_new->setAutoDefault(false);
	connect(m_new, &QPushButton::clicked, this, [this] { open_or_create(true); });
	m_open = new QPushButton(tr("&Open"), page);
	m_open->setObjectName("vault_open");
	m_open->setDefault(true);
	connect(m_open, &QPushButton::clicked, this, [this] { open_or_create(false); });
	buttons->addWidget(m_new);
	m_earlier = new QPushButton(tr("Save the Earlier &Copy..."), page);
	m_earlier->setObjectName("vault_earlier");
	m_earlier->setAutoDefault(false);
	m_earlier->hide();
	connect(m_earlier, &QPushButton::clicked, this, [this] {
		const QString to = QFileDialog::getSaveFileName(this, tr("Save the earlier copy"),
		                                                QStringLiteral("passwords-earlier.kdbx"), tr("All files (*)"));
		if (to.isEmpty())
			return;
		QString why;
		if (m_vault->save_earlier(to, &why)) {
			set_path(to);
			say(tr("Saved. Its password is the one the file had then."));
		} else {
			say(tr("The earlier copy could not be saved: %1.").arg(why));
		}
	});
	buttons->addStretch(1);
	buttons->addWidget(m_open);
	v->addLayout(buttons);
	v->addStretch(1);
	return page;
}

QWidget *vault_window::made_list_page() {
	auto *page = new QWidget(this);
	auto *v    = new QVBoxLayout(page);
	m_about = new QLabel(page);
	m_about->setTextInteractionFlags(Qt::TextSelectableByMouse);
	v->addWidget(m_about);
	m_find = new QLineEdit(page);
	m_find->setObjectName("vault_find");
	m_find->setPlaceholderText(tr("Find by name, login, address or folder"));
	m_find->setClearButtonEnabled(true);
	connect(m_find, &QLineEdit::textChanged, this, &vault_window::fill);
	v->addWidget(m_find);
	m_list = new QTreeWidget(page);
	m_list->setObjectName("vault_list");
	m_list->setRootIsDecorated(false);
	m_list->setHeaderLabels({ tr("Name"), tr("Login"), tr("Address"), tr("Folder"), tr("Changed") });
	m_list->setSortingEnabled(true);
	m_list->sortByColumn(0, Qt::AscendingOrder);
#ifdef Q_OS_ANDROID
	// The two that find an entry; its editor has the rest.
	for (int column : { 2, 3, 4 })
		m_list->setColumnHidden(column, true);
	list_columns::resizable(m_list, 0);
#else
	list_columns::resizable(m_list, 2);
#endif
	connect(m_list, &QTreeWidget::itemDoubleClicked, this, [this] { edit(chosen()); });
	connect(m_list, &QTreeWidget::itemSelectionChanged, this, [this] {
		const bool one = !chosen().isEmpty() && m_vault->is_open();
		for (QPushButton *b : { m_edit, m_remove, m_copy_login, m_copy_password })
			b->setEnabled(one);
	});
	m_empty = new empty_state(m_list, this);
	v->addWidget(m_list, 1);
	// Onto a second line where a phone has no room for five.
	auto *row  = new flow_layout;
	const auto button = [&](const QString &text, const char *name, auto act) {
		auto *b = new QPushButton(text, page);
		b->setObjectName(name);
		b->setAutoDefault(false);
		connect(b, &QPushButton::clicked, this, act);
		row->addWidget(b);
		return b;
	};
	m_copy_login    = button(tr("Copy &Login"), "vault_copy_login", [this] { copy(false); });
	m_copy_password = button(tr("Copy &Password"), "vault_copy_password", [this] { copy(true); });
	m_add    = button(tr("&Add..."), "vault_add", [this] { edit({}); });
	m_edit   = button(tr("&Edit..."), "vault_edit", [this] { edit(chosen()); });
	m_remove = button(tr("&Delete"), "vault_remove", [this] { remove(); });
	for (QPushButton *b : { m_edit, m_remove, m_copy_login, m_copy_password })
		b->setEnabled(false);
	v->addLayout(row);
	auto *foot = new QHBoxLayout;
	auto *name = new QLabel(tr("Lock when &unused for:"), page);
	m_after = new QComboBox(page);
	m_after->setObjectName("vault_lock_after");
	name->setBuddy(m_after);
	for (const auto &[text, minutes] : { std::pair(tr("5 minutes"), 5), std::pair(tr("15 minutes"), 15),
	                                     std::pair(tr("1 hour"), 60), std::pair(tr("Until Hydra closes"), 0) })
		m_after->addItem(text, minutes);
	m_after->setCurrentIndex(qMax(0, m_after->findData(lock_minutes())));
	connect(m_after, &QComboBox::activated, this, [this] {
		const int minutes = m_after->currentData().toInt();
		settings().setValue("vault/lock_after_minutes", minutes);
		m_vault->set_lock_after(minutes);
	});
	auto *lock = new QPushButton(tr("Loc&k"), page);
	lock->setObjectName("vault_lock");
	lock->setAutoDefault(false);
	connect(lock, &QPushButton::clicked, m_vault, &vault::lock);
	foot->addWidget(name);
	foot->addWidget(m_after);
	foot->addStretch(1);
	foot->addWidget(lock);
	v->addLayout(foot);
	return page;
}

// A document of Android's has an address nobody can read; its name is shown.
void vault_window::set_path(const QString &path) {
	m_document = path.startsWith(QLatin1String("content:")) ? path : QString();
	m_path->setText(m_document.isEmpty() ? path : QFileInfo(path).fileName());
}

QString vault_window::path() const { return m_document.isEmpty() ? m_path->text().trimmed() : m_document; }

void vault_window::say(const QString &text) {
	m_said->setText(text);
	m_said->setVisible(!text.isEmpty());
}

void vault_window::open_or_create(bool make) {
	QString path = this->path();
	QString word = m_password->text();
	if (make) {
		path = QFileDialog::getSaveFileName(this, tr("A new KeePass file"), QStringLiteral("passwords.kdbx"),
		                                    tr("KeePass files (*.kdbx)"), nullptr, QFileDialog::DontConfirmOverwrite);
		if (path.isEmpty())
			return;
		if (!path.startsWith(QLatin1String("content:")) && !path.endsWith(QLatin1String(".kdbx"), Qt::CaseInsensitive))
			path += QLatin1String(".kdbx");
		QDialog d(this);
		d.setObjectName("vault_new_password");
		d.setWindowTitle(tr("New Password File"));
		auto *form = new QFormLayout(&d);
		auto *note = new QLabel(tr("This password opens the file, here and in any KeePass program. It is kept nowhere: "
		                           "forgotten, nobody can open the file again."), &d);
		note->setWordWrap(true);
		form->addRow(note);
		auto *one = new QLineEdit(&d), *two = new QLineEdit(&d);
		one->setObjectName("vault_first");
		two->setObjectName("vault_second");
		one->setEchoMode(QLineEdit::Password);
		two->setEchoMode(QLineEdit::Password);
		form->addRow(tr("&Password:"), beside(one, { show_button(one, &d) }, &d));
		form->addRow(tr("&Again:"), two);
		auto *bb = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &d);
		form->addRow(bb);
		const auto check = [one, two, bb] {
			bb->button(QDialogButtonBox::Save)->setEnabled(!one->text().isEmpty() && one->text() == two->text());
		};
		connect(one, &QLineEdit::textChanged, &d, check);
		connect(two, &QLineEdit::textChanged, &d, check);
		connect(bb, &QDialogButtonBox::accepted, &d, &QDialog::accept);
		connect(bb, &QDialogButtonBox::rejected, &d, &QDialog::reject);
		check();
		if (d.exec() != QDialog::Accepted)
			return;
		word = one->text();
		set_path(path);
		m_key_file->clear();
		m_vault->create(path, word, {});
	} else {
		if (path.isEmpty()) {
			say(tr("Choose a file first."));
			return;
		}
		// A null password is none at all, which a key file alone has.
		m_vault->open(path, word.isEmpty() && !m_key_file->text().trimmed().isEmpty() ? QString() : word,
		              m_key_file->text().trimmed());
	}
	m_password->clear();
}

void vault_window::follow() {
	const bool busy = m_vault->now() == vault::state::busy, open = m_vault->is_open();
	m_pages->setCurrentIndex(open ? 1 : 0);
	for (QWidget *w : std::initializer_list<QWidget *>{ m_open, m_new, m_path, m_password, m_key_file })
		w->setEnabled(!busy);
	say(busy ? tr("Opening it, which takes a moment by design...") : m_vault->last_error());
	m_earlier->setVisible(!busy && m_vault->has_earlier());
	if (m_vault->has_earlier())
		say(m_vault->last_error() + QLatin1Char(' ') +
		    tr("If the password is right, the file may be damaged: Hydra has a copy of it from before its last change, %1.")
		      .arg(QLocale().toString(m_vault->earlier_from(), QLocale::ShortFormat)));
	if (open) {
		m_about->setText(QStringLiteral("%1  (%2)").arg(m_vault->path().startsWith(QLatin1String("content:"))
		                                                  ? m_vault->file_name() : m_vault->path(), m_vault->about()));
		fill();
	} else {
		m_list->clear();
		m_find->clear();
		if (!busy && isVisible())
			m_password->setFocus();
	}
	if (open && !m_was_open) {
		QSettings s = settings();
		s.setValue("vault/path", m_vault->path());
		const QString key = m_key_file->text().trimmed();
		if (key.isEmpty())
			s.remove("vault/key_file");
		else
			s.setValue("vault/key_file", key);
		m_vault->set_lock_after(lock_minutes());
		m_find->setFocus();
		emit opened();
	}
	m_was_open = open;
}

QByteArray vault_window::chosen() const {
	const QList<QTreeWidgetItem *> rows = m_list->selectedItems();
	return rows.isEmpty() ? QByteArray() : rows.first()->data(0, Qt::UserRole).toByteArray();
}

void vault_window::fill() {
	const QByteArray keep   = chosen();
	const QString    wanted = m_find->text().trimmed();
	m_list->setSortingEnabled(false);
	m_list->clear();
	int in_bin = 0;
	const QList<kdbx::entry> all = m_vault->entries();
	for (const kdbx::entry &e : all) {
		in_bin += e.in_bin;
		if (e.in_bin || (!wanted.isEmpty() && !e.title.contains(wanted, Qt::CaseInsensitive) &&
		                 !e.login.contains(wanted, Qt::CaseInsensitive) && !e.url.contains(wanted, Qt::CaseInsensitive) &&
		                 !e.group.contains(wanted, Qt::CaseInsensitive)))
			continue;
		auto *row = new QTreeWidgetItem(m_list, { e.title, e.login, e.url, e.group,
		                                          e.modified.toLocalTime().toString(QStringLiteral("yyyy-MM-dd")) });
		row->setData(0, Qt::UserRole, e.uuid);
		if (e.expired) {
			row->setToolTip(0, tr("Expired: it is not filled into pages."));
			QFont f = row->font(0);
			f.setStrikeOut(true);
			row->setFont(0, f);
		}
		if (e.uuid == keep)
			row->setSelected(true);
	}
#ifdef Q_OS_ANDROID
	m_list->setColumnWidth(1, m_list->viewport()->width() * 2 / 5);
#endif
	m_list->setSortingEnabled(true);
	m_empty->set_text(!wanted.isEmpty() ? tr("Nothing matches.")
	                  : in_bin ? tr("No passwords but deleted ones, which KeePassXC can bring back.")
#ifdef Q_OS_ANDROID
	                           : tr("No passwords yet."));
#else
	                           : tr("No passwords yet. Add one, or sign in somewhere and let Hydra save it."));
#endif
}

void vault_window::copy(bool the_password) {
	const QByteArray uuid = chosen();
	if (!the_password) {
		for (const kdbx::entry &e : m_vault->entries())
			if (e.uuid == uuid)
				QGuiApplication::clipboard()->setText(e.login);
		say(tr("Login copied."));
		return;
	}
	m_vault->password(uuid, [this](const QString &p) {
		if (p.isNull()) {
			say(tr("That entry is not in the file any more."));
			return;
		}
		copy_secret(p);
		say(tr("Password copied, for %1 seconds.").arg(k_clipboard_ms / 1000));
	});
}

void vault_window::edit(const QByteArray &uuid) {
	if (!m_vault->is_open())
		return;
	kdbx::entry was;
	for (const kdbx::entry &e : m_vault->entries())
		if (e.uuid == uuid)
			was = e;
	const bool fresh = uuid.isEmpty();
	if (!fresh && was.uuid.isEmpty())
		return;
	QDialog d(this);
	d.setObjectName("vault_entry");
	d.setWindowTitle(fresh ? tr("Add a Password") : tr("Edit a Password"));
	auto *outer = new QVBoxLayout(&d);
	auto *form  = new QFormLayout;
	outer->addLayout(form, 1);
	auto *title = new QLineEdit(was.title, &d), *login = new QLineEdit(was.login, &d);
	auto *word  = new QLineEdit(&d), *url = new QLineEdit(was.url, &d);
	title->setObjectName("entry_title");
	login->setObjectName("entry_login");
	word->setObjectName("entry_password");
	url->setObjectName("entry_url");
	word->setEchoMode(QLineEdit::Password);
	// What is kept is not brought into the window unless it is changed.
	if (!fresh)
		word->setPlaceholderText(tr("Unchanged"));
	auto *show = show_button(word, &d);
	auto *make = new QPushButton(tr("&Generate"), &d);
	make->setAutoDefault(false);
	connect(make, &QPushButton::clicked, &d, [word, show] {
		word->setText(vault::new_password());
		show->setChecked(true);
	});
	auto *notes = new QPlainTextEdit(was.notes, &d);
	notes->setTabChangesFocus(true);
#ifdef Q_OS_ANDROID
	// Or it takes the screen, and Save lies under the keyboard.
	notes->setMaximumHeight(notes->fontMetrics().lineSpacing() * 4);
#endif
	form->addRow(tr("&Name:"), title);
	form->addRow(tr("&Login:"), login);
	form->addRow(tr("&Password:"), beside(word, { show, make }, &d));
	form->addRow(tr("&Address:"), url);
	form->addRow(tr("N&otes:"), notes);
	auto *bb = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &d);
	connect(bb, &QDialogButtonBox::accepted, &d, &QDialog::accept);
	connect(bb, &QDialogButtonBox::rejected, &d, &QDialog::reject);
	// Locked meanwhile, there is nothing to save it to.
	connect(m_vault, &vault::changed, &d, [this, &d] {
		if (!m_vault->is_open())
			d.reject();
	});
	outer->addWidget(bb);
#ifdef Q_OS_ANDROID
	outer->addStretch(1000);   // all at the top, above the keyboard
#endif
	d.resize(460, 320);
	m_vault->hold();   // what is being written here may be nowhere else
	const bool keep = d.exec() == QDialog::Accepted;
	m_vault->let_go();
	if (!keep || !m_vault->is_open())
		return;
	kdbx::entry now = was;
	now.title    = title->text();
	now.login    = login->text();
	now.password = word->text();
	now.url      = url->text().trimmed();
	if (notes->document()->isModified())   // its line ends are not the file's
		now.notes = notes->toPlainText();
	say(tr("Saving..."));
	const auto done = [this](bool ok, const QString &why) {
		// After `changed`, which follows this and shows the vault's own word.
		QTimer::singleShot(0, this, [this, ok, why] { say(ok ? tr("Saved.") : why); });
	};
	if (fresh)
		m_vault->add(now, done);
	else
		m_vault->change(was, now, done);
}

void vault_window::remove() {
	const QByteArray uuid = chosen();
	QString          title;
	for (const kdbx::entry &e : m_vault->entries())
		if (e.uuid == uuid)
			title = e.title.isEmpty() ? e.url : e.title;
	if (uuid.isEmpty() ||
	    QMessageBox::question(this, tr("Delete Password"),
	                          tr("Delete \"%1\"? It goes to the file's recycle bin where it has one, and KeePassXC can "
	                             "bring it back from there.").arg(title)) != QMessageBox::Yes)
		return;
	say(tr("Saving..."));
	m_vault->remove(uuid, [this](bool ok, const QString &why) {
		QTimer::singleShot(0, this, [this, ok, why] { say(ok ? tr("Deleted.") : why); });
	});
}
