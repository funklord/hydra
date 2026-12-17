// A KeePass file opened in Hydra (project.md #vault-file), in the real shell:
// Tools > Passwords > KeePass File, its window, and a page's login form filled
// from it and saved to it. The file is made here and dies with the run.
#include "kdbx_file.h"
#include "shell_fixture.h"
#include "vault_window.h"

#include <QAbstractButton>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QWebEngineView>
#include <functional>

using namespace shell;

int main(int argc, char **argv) {
	std::setvbuf(stdout, nullptr, _IOLBF, 0);
	QTemporaryDir dir;
	QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
	QApplication app(argc, argv);
	app.setApplicationName("Hydra");
	const auto until = [](const std::function<bool()> &done, int ms = 60000) {
		for (int waited = 0; waited < ms && !done(); waited += 50)
			spin(50);
		return done();
	};
	QTcpServer server;
	server.listen(QHostAddress::LocalHost);
	QObject::connect(&server, &QTcpServer::newConnection, [&] {
		QTcpSocket *s = server.nextPendingConnection();
		QObject::connect(s, &QTcpSocket::readyRead, s, [s] {
			s->readAll();
			const QByteArray body = "<title>Sign in</title><form onsubmit='return false'>"
			                        "<input type=text name=user autocomplete=username>"
			                        "<input type=password name=pass autocomplete=current-password>"
			                        "<button type=submit>Go</button></form>";
			s->write("HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nContent-Length: " + QByteArray::number(body.size()) +
			         "\r\nConnection: close\r\n\r\n" + body);
			s->disconnectFromHost();
		});
	});
	const QString origin = QString("http://127.0.0.1:%1").arg(server.serverPort());
	const QString path = dir.filePath("try.kdbx"), word = "throwaway fixture";
	{
		QString     error;
		kdbx::key   k;
		k.set_password(word);
		kdbx::file  f = kdbx::file::create(k, "Try", &error);
		kdbx::entry e;
		e.title = "The site"; e.login = "alice"; e.password = "from-the-file"; e.url = origin;
		f.add(e);
		e.title = "Another"; e.login = "carol"; e.password = "x"; e.url = "https://another.example";
		f.add(e);
		QFile out(path);
		if (!out.open(QIODevice::WriteOnly) || out.write(f.save(&error)) <= 0)
			check(false, "the file could not be made: " + error);
	}
	settings_store::set_autofill_https_only(false);   // a page on this machine has none

	policy_engine policy;
	request_filter filter(&policy);
	qtwebengine_factory factory(&filter, true);
	main_window w(&factory, &policy, &filter);
	w.load_tree(dir.filePath("tree.txt"));
	w.resize(1200, 750);
	w.show();
	const auto page = [&]() -> QWebEngineView * {
		for (QWebEngineView *v : w.findChildren<QWebEngineView *>())
			if (v->isVisible())
				return v;
		return nullptr;
	};
	const auto js = [&](const QString &code) {
		QString    out;
		QEventLoop loop;
		if (QWebEngineView *v = page())
			v->page()->runJavaScript(code, [&](const QVariant &r) { out = r.toString(); loop.quit(); });
		QTimer::singleShot(3000, &loop, &QEventLoop::quit);
		loop.exec();
		return out;
	};
	const auto in_form = [&] {
		return js("[...document.querySelectorAll('input')].map(i => i.value).join('|')");
	};

	section("opened");
	w.open_argument(QUrl(origin + "/login"));
	spin(2500);
	check(in_form() == "|", "a login form, and nothing open to fill it");
	auto *menu = w.findChild<QAction *>("keepass_file");
	check(menu && menu->isEnabled(), "Tools > Passwords > KeePass File");
	if (!menu)
		return report();
	menu->trigger();
	auto *win = w.findChild<vault_window *>();
	check(win && win->isVisible(), "its window");
	if (!win)
		return report();
	const auto button = [&](const char *name) { return win->findChild<QPushButton *>(name); };
	auto *list = win->findChild<QTreeWidget *>("vault_list");
	auto *said = win->findChild<QLabel *>("vault_said");
	const QString shots = qEnvironmentVariable("HYDRA_SHOTS");
	const auto shot = [&](const char *name) {
		if (!shots.isEmpty())
			win->grab().save(shots + "/" + name);
	};
	win->findChild<QLineEdit *>("vault_path")->setText(path);
	win->findChild<QLineEdit *>("vault_password")->setText("wrong");
	button("vault_open")->click();
	shot("vault-opening.png");
	check(until([&] { return said->text().contains("wrong password"); }), "a wrong password is said");
	check(win->findChild<QLineEdit *>("vault_password")->text().isEmpty(), "which the window does not keep");
	shot("vault-locked.png");
	win->findChild<QLineEdit *>("vault_password")->setText(word);
	button("vault_open")->click();
	check(until([&] { return list->isVisible() && list->topLevelItemCount() == 2; }), "the right one shows its entries");
	check(until([&] { return in_form() == "alice|from-the-file"; }, 15000), "and the form that waited is filled");
	check(vault_window::last_path() == path, "where the file is, is remembered");

	section("the window");
	shot("vault-list.png");
	win->findChild<QLineEdit *>("vault_find")->setText("carol");
	check(list->topLevelItemCount() == 1 && list->topLevelItem(0)->text(0) == "Another", "found by login");
	win->findChild<QLineEdit *>("vault_find")->clear();
	const auto choose = [&](const QString &title) {
		const QList<QTreeWidgetItem *> rows = list->findItems(title, Qt::MatchExactly, 0);
		list->clearSelection();
		if (!rows.isEmpty())
			rows.first()->setSelected(true);
		return !rows.isEmpty();
	};
	choose("The site");
	button("vault_copy_password")->click();
	check(until([] { return QGuiApplication::clipboard()->text() == "from-the-file"; }, 5000), "its password copied");
	// The editor is modal, so it is filled in from inside its own loop.
	QTimer::singleShot(400, [&] {
		auto *d = qobject_cast<QDialog *>(QApplication::activeModalWidget());
		if (!d)
			return;
		if (!shots.isEmpty())
			d->grab().save(shots + "/vault-entry.png");
		d->findChild<QLineEdit *>("entry_title")->setText("Added");
		d->findChild<QLineEdit *>("entry_password")->setText("added-one");
		d->accept();
	});
	button("vault_add")->click();
	check(until([&] { return list->topLevelItemCount() == 3 && said->text() == "Saved."; }), "one added");
	choose("Added");
	QTimer::singleShot(400, [] {
		if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
			box->button(QMessageBox::Yes)->click();
	});
	button("vault_remove")->click();
	check(until([&] { return list->topLevelItemCount() == 2 && said->text() == "Deleted."; }), "and deleted");

	section("a page saves to it");
	win->close();
	QString asked;
	QTimer  yes;
	yes.setInterval(200);
	QObject::connect(&yes, &QTimer::timeout, [&] {
		if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
			asked = box->text();
			box->button(QMessageBox::Yes)->click();
		}
	});
	yes.start();
	js("document.querySelector('[name=pass]').value='changed-here';document.querySelector('button').click();''");
	check(until([&] { return !asked.isEmpty(); }, 10000) && asked.contains("alice") && asked.contains("try.kdbx"), asked);
	yes.stop();
	const auto in_file = [&](const QString &title) {
		QFile f(path);
		kdbx::key k;
		k.set_password(word);
		kdbx::file file;
		QString error;
		if (f.open(QIODevice::ReadOnly) && file.open(f.readAll(), k, &error))
			for (const kdbx::entry &e : file.entries())
				if (e.title == title)
					return e.password;
		return QString("(none) ") + error;
	};
	check(until([&] { return in_file("The site") == "changed-here"; }, 30000), "the entry in the file has the new password");
	w.open_argument(QUrl(origin + "/again"));
	check(until([&] { return in_form() == "alice|changed-here"; }, 20000), "which the next page is filled with");

	section("locked");
	menu->trigger();
	button("vault_lock")->click();
	check(list->topLevelItemCount() == 0 && !list->isVisible(), "the window shows nothing of it");
	w.open_argument(QUrl(origin + "/third"));
	spin(3000);
	check(in_form() == "|", "and a page gets nothing: " + in_form());
	return report();
}
