// The key: the affordance sec 13.2 asks for, driven through the real shell.
//
// Nothing here needs KeePassXC, and that is the point of choosing this case.
// **Autofill is HTTPS-only by default**, so a login form served over plain HTTP
// is refused for a reason the shell knows on its own -- which makes the whole
// chain observable without a vault, a socket or a human confirming a pairing
// dialog: the page's script finds a password field, asks, the gate refuses, and
// the key has to appear carrying the reason.
//
// That last step is why this is a live driver rather than more assertions in
// `test_autofill`. The controller's decisions are covered there. What is not
// coverable there is whether a `QAction` ever becomes visible on a real toolbar
// and whether its tooltip says anything -- and "a review UI that is correct and
// never clicked" is the defect this project has shipped most often.
#include "main_window.h"

#include <QMenu>
#include "settings_dialog.h"
#include "theme.h"
#include "policy_engine.h"
#include "request_filter.h"
#include "qtwebengine_factory.h"
#include "web_view_backend.h"
#include "autofill_controller.h"
#include "credential_store.h"
#include "keepass_bridge.h"
#include "keepass_protocol.h"
#include "autofill_script.h"
#include "tab_tree_model.h"
#include "tab_tree_view.h"
#include "tree_sort_proxy.h"
#include "node.h"

#include <QAction>
#include <QStatusBar>
#include <QProcess>
#include <QImage>
#include <QPixmap>
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QLineEdit>
#include <QAbstractButton>
#include <QMessageBox>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QToolBar>
#include <QTreeView>
#include <QWebEngineView>
#include <QWebEnginePage>
#include <functional>
#include <cstdio>

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const QString &w) {
	if (ok) { ++g_pass; std::printf("  ok    %s\n", qPrintable(w)); }
	else    { ++g_fail; std::printf("  FAIL  %s\n", qPrintable(w)); }
}
static void section(const char *n) { std::printf("\n== %s ==\n", n); }
static void note(const QString &w) { std::printf("  --    %s\n", qPrintable(w)); }
static void spin(int ms) {
	QEventLoop l;
	QTimer::singleShot(ms, &l, &QEventLoop::quit);
	l.exec();
}

// Waits for the thing to happen rather than for a number of milliseconds. A
// fixed wait is an instrument that invents results -- this file's own project
// notes say so, having paid for it twice.
static bool wait_for(const std::function<bool()> &done, int max_ms = 8000) {
	QElapsedTimer t;
	t.start();
	while (!done() && t.elapsed() < max_ms)
		spin(25);
	return done();
}

// A login form, over plain HTTP on loopback.
class origin : public QTcpServer {
public:
	void incomingConnection(qintptr fd) override {
		auto *s = new QTcpSocket(this);
		s->setSocketDescriptor(fd);
		connect(s, &QTcpSocket::readyRead, this, [s] {
			s->readAll();
			const QByteArray body =
			  "<!doctype html><html><body><h1>Sign in</h1>"
			  "<form><input type=text name=user autocomplete=username>"
			  "<input type=password name=pass autocomplete=current-password>"
			  "<button type=submit>Go</button></form></body></html>";
			const QByteArray resp =
			  "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n"
			  "Content-Length: " + QByteArray::number(body.size()) +
			  "\r\nConnection: close\r\n\r\n" + body;
			s->write(resp);
			s->flush();
			s->disconnectFromHost();
		});
	}
};

// **Pages for the vault sections**, by path: a login form, and a sign-up
// form whose password field asks for a new password. Listens on a fixed port,
// because the vault's entry is for that origin.
class vault_site : public QTcpServer {
public:
	void incomingConnection(qintptr fd) override {
		auto *s = new QTcpSocket(this);
		s->setSocketDescriptor(fd);
		connect(s, &QTcpSocket::readyRead, this, [s] {
			const QByteArray req = s->readAll();
			const bool signup = req.startsWith("GET /signup");
			// The two pages of an identifier-first sign-in, and the one-page
			// kind that swaps its username field for a password field.
			const QByteArray step1 =
			  "<!doctype html><html><body><h1>Who are you</h1>"
			  "<form onsubmit='return false'>"
			  "<input type=text name=user autocomplete=username>"
			  "<button type=submit>Next</button></form></body></html>";
			const QByteArray step2 =
			  "<!doctype html><html><body><h1>Password</h1>"
			  "<form onsubmit='return false'>"
			  "<input type=password name=pass autocomplete=current-password>"
			  "<button type=submit>Sign in</button></form></body></html>";
			const QByteArray onepage =
			  "<!doctype html><html><body><h1>Sign in</h1>"
			  "<form id=f onsubmit='return false'>"
			  "<input type=email name=user id=u>"
			  "<button type=button id=next onclick=\"var f=document.getElementById('f');"
			  "f.innerHTML='<input type=password name=pass>"
			  "<button type=submit>Sign in</button>';\">Next</button>"
			  "</form></body></html>";
			const QByteArray body = req.startsWith("GET /step1") ? step1
			  : req.startsWith("GET /step2") ? step2
			  : req.startsWith("GET /onepage") ? onepage
			  : signup
			  ? QByteArray("<!doctype html><html><body><h1>Sign up</h1>"
			               "<form><input type=text name=user autocomplete=username>"
			               "<input type=password name=pass autocomplete=new-password>"
			               "<button type=submit>Go</button></form></body></html>")
			  : QByteArray("<!doctype html><html><body><h1>Sign in</h1>"
			               "<form onsubmit='return false'>"
			               "<input type=text name=user autocomplete=username>"
			               "<input type=password name=pass autocomplete=current-password>"
			               "<button type=submit>Go</button></form></body></html>");
			s->write("HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n"
			         "Content-Length: " + QByteArray::number(body.size()) +
			         "\r\nConnection: close\r\n\r\n" + body);
			s->flush();
			s->disconnectFromHost();
		});
	}
};

// **By its placeholder, not by being the first one.** The sidebar has a search
// box, so `findChild<QLineEdit*>()` returns whichever Qt happens to hand back --
// and the first version of this driver navigated by typing a url into the search
// field, which filters the tree and loads nothing. Every check after it failed,
// blaming the feature.
static QLineEdit *address_bar(QWidget *w) {
	for (QLineEdit *e : w->findChildren<QLineEdit *>())
		if (e->placeholderText() == "Address")
			return e;
	return nullptr;
}

// The toolbar action by the text it carries. By name would be better and there
// is no object name to use; by position would break the moment another action
// is added, which is exactly how a harness in this project once reported the
// wrong pane for weeks.
// Tools > Passwords > Connect to KeePassXC, the way a person reaches it.
static void connect_keepass(QWidget &w) {
	if (auto *a = w.findChild<QAction *>("keepass_connect"))
		a->trigger();
	else
		qWarning("try_autofill: the window has no keepass_connect action");
}

static QAction *key_action(QWidget *w) {
	for (QToolBar *bar : w->findChildren<QToolBar *>())
		for (QAction *a : bar->actions())
			if (a->text().startsWith("Key"))
				return a;
	return nullptr;
}

int main(int argc, char *argv[]) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
	QApplication app(argc, argv);
	// **Start the way `main` starts.** This driver built its own window and
	// skipped the icon theme, so every `QIcon::fromTheme` came back null and
	// the toolbar it was asserting about was not the toolbar the application
	// draws. That is this project's recurring driver defect -- recorded once
	// already, for the screenshots that turned out to be of the harness -- and
	// it surfaced here as a key with no icon rather than as anything about
	// startup.
	theme::install_icon_style();
	theme::apply_icon_theme(theme::resolve(settings_store::appearance()));

	const QString out = qEnvironmentVariableIsSet("HYDRA_TEST_OUT")
	                        ? qgetenv("HYDRA_TEST_OUT") : QString("/tmp/hydra-autofill");
	QDir().mkpath(out);
	QDir(out + "/state").removeRecursively();
	QFile::remove(out + "/policy.ini");
	QFile::remove(out + "/policy.json");
	const QString tree = out + "/tree.txt";
	QFile tf(tree);
	if (!tf.open(QIODevice::WriteOnly | QIODevice::Truncate)) return 1;
	tf.write("- [f0] folder | Capture\n"
	          "  - [a1] unopened | Blank | about:blank | "
	          "created=2026-01-01T00:00:00 | seen=2026-01-01T00:00:00\n");
	tf.close();

	origin server;
	if (!server.listen(QHostAddress::LocalHost, 0)) return 1;
	const quint16 port = server.serverPort();

	policy_engine       policy;
	request_filter      filter(&policy);
	qtwebengine_factory factory(&filter);
	main_window w(&factory, &policy, &filter);
	w.load_tree(tree);
	w.resize(900, 600);
	w.show();
	spin(1500);

	// A node has to be opened before there is a view to navigate: the shell
	// starts on a placeholder, and an address typed with nothing open goes
	// nowhere. The first version of this driver skipped it and every navigation
	// silently did nothing.
	auto *tree_view = w.findChild<QTreeView *>();
	if (!tree_view) { std::printf("NO TREE\n"); return 1; }
	emit tree_view->activated(
	  tree_view->model()->index(0, 0, tree_view->model()->index(0, 0)));
	spin(1500);

	section("before any page has a login form");
	QAction *key = key_action(&w);
	check(key != nullptr, "the key exists on the toolbar");
	if (!key) {
		std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
		return 1;
	}
	// **Present, and greyed.** It used to be hidden until a page raised a
	// form, which made the feature invisible until the moment it was needed.
	// A control that appears unasked reads as a notification; one that is
	// always in the same place can be looked for.
	check(key->isVisible(),
	      "and is on the toolbar even though no page has asked for anything");
	check(!key->isEnabled(),
	      "greyed, because there is nothing on this page to fill");
	check(key->toolTip().contains("No login form") ||
	          key->toolTip().contains("KeePassXC"),
	      QString("and says which of the two reasons it is (%1)")
	          .arg(key->toolTip()));

	// **Dark enough to see.** The theme's key is drawn as a pale outline --
	// crystalsvg's measured 142 at its darkest against a toolbar around 240 --
	// which is legible once you know it is there and easy to miss otherwise.
	// The shape stays the desktop's; only the weight is adjusted, and only
	// where it is too light to read.
	//
	// Checked on the icon rather than on a screenshot so it holds without a
	// compositor, and guarded against the vacuous pass: an empty pixmap would
	// otherwise report a luminance of zero and sail through.
	{
		const QPixmap pm = key->icon().pixmap(22, 22);
		check(!pm.isNull() && !pm.size().isEmpty(),
		      QString("the key has an icon at all (%1x%2)")
		          .arg(pm.width()).arg(pm.height()));
		if (!pm.isNull() && !pm.size().isEmpty()) {
			const QImage img = pm.toImage().convertToFormat(QImage::Format_ARGB32);
			double sum = 0.0, weight = 0.0;
			int darkest = 255;
			for (int y = 0; y < img.height(); ++y)
				for (int x = 0; x < img.width(); ++x) {
					const QRgb px = img.pixel(x, y);
					const int a = qAlpha(px);
					if (!a)
						continue;
					sum    += double(qGray(px)) * a;
					weight += a;
					darkest = qMin(darkest, qGray(px));
				}
			const double mean = weight > 0.0 ? sum / weight : 255.0;
			check(weight > 0.0, "and the icon has pixels drawn in it");
			// The adjustment targets a mean of 110; allow room for the theme's
			// own shading and for a theme that was already dark enough.
			check(weight > 0.0 && mean <= 150.0,
			      QString("drawn dark enough to read on a light toolbar "
			               "(mean %1, darkest %2)")
			          .arg(int(mean)).arg(darkest));
		}
	}

	section("a login form raises it, even though the fill is refused");
	{
		QLineEdit *addr = address_bar(&w);
		check(addr != nullptr, "the address bar is reachable");
		if (addr) {
			addr->setText(QString("http://127.0.0.1:%1/login").arg(port));
			QMetaObject::invokeMethod(addr, "returnPressed");
		}
		const bool shown = wait_for([&] { return key->isEnabled(); });
		check(shown, "the key comes alive once the page's script finds a "
		              "password field");
		check(key->isVisible(), "having been there all along");

		// The reason, which is the whole reason the affordance exists. Over
		// plain HTTP the answer is knowable without a vault: filling a password
		// here would put it on the wire.
		check(shown && key->toolTip().contains("HTTPS"),
		      QString("and its tooltip says why it was refused (%1)")
		          .arg(key->toolTip()));
		check(shown && key->text().contains("✕"),
		      QString("and it reads as a refusal rather than a success (%1)")
		          .arg(key->text()));
		// **Said on the key, not on the status bar.** The page asks by itself
		// on load, so a refusal there answers a question nobody put; on the
		// status bar it flashed on every login page -- "KeePassXC is not
		// connected" for everybody who does not use it, and on Android, where
		// there is nothing to connect to.
		auto *bar = w.findChild<QStatusBar *>();
		check(bar && !bar->currentMessage().contains("HTTPS"),
		      QString("and the status bar is left alone, since nobody asked (%1)")
		          .arg(bar ? bar->currentMessage() : QString("(no status bar)")));
	}

	section("clicking it asks again, and gets the same honest answer");
	{
		// Clicked, not merely admired. The action is wired to re-run the whole
		// gate rather than to re-open a cached answer, so the same refusal is
		// the correct outcome -- and a click that did nothing at all would be
		// indistinguishable from one that silently succeeded.
		key->setToolTip("cleared, so the next tooltip is this run's");
		key->trigger();
		const bool answered =
		  wait_for([&] { return key->toolTip().contains("HTTPS"); });
		check(answered, "the click produces a fresh answer rather than nothing");
		auto *bar = w.findChild<QStatusBar *>();
		check(bar && bar->currentMessage().contains("HTTPS"),
		      QString("and a refusal somebody asked for is said on the status bar "
		              "too (%1)").arg(bar ? bar->currentMessage() : QString()));
	}

	section("navigating away puts it down");
	{
		QLineEdit *addr = address_bar(&w);
		if (addr) {
			addr->setText("about:blank");
			QMetaObject::invokeMethod(addr, "returnPressed");
		}
		const bool down = wait_for([&] { return !key->isEnabled(); });
		check(down,
		      "a page with no login form does not inherit the last page's key");
		check(key->isVisible(),
		      "though the button itself does not go anywhere");
		check(key->text() == "Key",
		      QString("and the tick or cross goes with it (%1)").arg(key->text()));
		check(key->toolTip().contains("No login form") ||
		          key->toolTip().contains("KeePassXC"),
		      QString("as does the reason from the page before (%1)")
		          .arg(key->toolTip()));
	}

	note("KeePassXC is not needed for any of the above, and is not exercised by");
	note("it: what a paired vault does with a real reply is try_keepass's job.");

	section("a filled credential must not reach a tab that did not ask");
	{
		// The finding in project.md, now the regression test for the fix.
		// Two real tabs on two different loopback hosts are opened through the
		// shell's own open_node, which creates one autofill_controller per
		// view. A delivery is forced on ONE tab's controller (offer_for_test,
		// which reaches deliver without the request gate); credentials_ready
		// is on that controller's own object, so it should reach only that
		// tab's QWebChannel. Both fields are read back: the OTHER tab filling
		// is the leak, and is what a single shared controller did -- confirmed
		// on device before the fix.
		origin srvA, srvB;
		srvA.listen(QHostAddress::LocalHost, 0);
		srvB.listen(QHostAddress("127.0.0.2"), 0);
		const QString urlA = QString("http://127.0.0.1:%1/").arg(srvA.serverPort());
		const QString urlB = QString("http://127.0.0.2:%1/").arg(srvB.serverPort());

		node *na = w.m_model->add_tab(nullptr, "A", urlA);
		node *nb = w.m_model->add_tab(nullptr, "B", urlB);
		auto open = [&](node *n) {
			emit w.m_tree->activated(
			  w.m_proxy->mapFromSource(w.m_model->index_for_node(n)));
			spin(400);
		};
		open(na);
		open(nb);
		web_view_backend *va = w.m_views_by_id.value(na->id, nullptr);
		web_view_backend *vb = w.m_views_by_id.value(nb->id, nullptr);
		check(va && vb, "two tabs opened through the shell");

		auto *ca = va ? va->findChild<autofill_controller *>() : nullptr;
		auto *cb = vb ? vb->findChild<autofill_controller *>() : nullptr;
		check(ca && cb && ca != cb,
		       "each view has its own autofill controller");

		auto pw = [](web_view_backend *v) -> QString {
			auto *view = qobject_cast<QWebEngineView *>(v->widget());
			if (!view || !view->page()) return QString("(no page)");
			QString out; QEventLoop loop;
			view->page()->runJavaScript(
			  "(document.querySelector('input[type=password]')||{}).value||''",
			  [&](const QVariant &r) { out = r.toString(); loop.quit(); });
			QTimer::singleShot(3000, &loop, &QEventLoop::quit);
			loop.exec();
			return out;
		};
		auto has_pw = [&](web_view_backend *v) {
			auto *view = qobject_cast<QWebEngineView *>(v->widget());
			if (!view || !view->page()) return false;
			bool got = false; QEventLoop loop;
			view->page()->runJavaScript(
			  "!!document.querySelector('input[type=password]')",
			  [&](const QVariant &r) { got = r.toBool(); loop.quit(); });
			QTimer::singleShot(2000, &loop, &QEventLoop::quit);
			loop.exec();
			return got;
		};
		const bool loaded = va && vb &&
		  wait_for([&] { return has_pw(va) && has_pw(vb); });
		check(loaded, "both login pages loaded");
		spin(700);   // let each per-view script connect credentials_ready

		if (ca) {
			const QString secret = "s3cr3t-should-stay-in-one-tab";
			ca->offer_for_test({ credential{ "acct", "alice", secret, QString() } });
			spin(900);
			const QString a = pw(va), b = pw(vb);
			note(QString("delivered on A: A field=%1").arg(a.isEmpty() ? "(empty)" : a));
			note(QString("                B field=%1").arg(b.isEmpty() ? "(empty)" : b));
			check(a == secret, "the tab it was delivered to is filled");
			check(b != secret,
			       "and the other tab is NOT -- delivery is per view, not a "
			       "broadcast");
		}
	}

	section("a view deleted with a probe in flight says nothing");
	{
		// **The exit crash, deterministically.** Deleting the widget destroys
		// the page while the backend is alive, and the engine answers pending
		// scripts as it goes. The callback does what the shell's do, asking
		// the view for its url, which is what crashed.
		web_view_backend *v = factory.create_view(nullptr);
		v->load(QUrl(QString("http://127.0.0.1:%1/login").arg(port)));
		spin(1500);
		bool called = false;
		v->run_probe(QStringLiteral("1 + 1"), [&](const QString &) {
			called = true;
			(void)v->url();
		});
		delete v->widget();
		spin(500);
		check(!called, "the callback does not run, so nothing touches the dead view");
	}

	// ---- Against a real vault -------------------------------------------------
	//
	// **Only in a machine that has one**, under HYDRA_VAULT=1: the hull rig
	// (`make hull-keepass`) runs this after try_keepass has paired with a
	// throwaway KeePassXC and stored the pairing. Never against the holder's
	// own vault, which this would read from and write to.
	if (qEnvironmentVariableIntValue("HYDRA_VAULT") != 1) {
		note("vault sections skipped: they need the hull rig's throwaway vault");
	} else {
		// Plain http on loopback is what the fixture is, so the HTTPS rule
		// that the sections above prove is lifted for the tabs opened below.
		settings_store::set_autofill_https_only(false);

		auto field = [](web_view_backend *v, const char *css) -> QString {
			auto *view = v ? qobject_cast<QWebEngineView *>(v->widget()) : nullptr;
			if (!view || !view->page()) return QString("(no page)");
			QString out; QEventLoop loop;
			view->page()->runJavaScript(
			  QString("(document.querySelector('%1')||{}).value||''").arg(css),
			  [&](const QVariant &r) { out = r.toString(); loop.quit(); });
			QTimer::singleShot(3000, &loop, &QEventLoop::quit);
			loop.exec();
			return out;
		};
		auto run = [](web_view_backend *v, const QString &js) {
			auto *view = v ? qobject_cast<QWebEngineView *>(v->widget()) : nullptr;
			if (view && view->page())
				view->page()->runJavaScript(js);
		};
		auto open_url = [&](const QString &url) -> web_view_backend * {
			node *n = w.m_model->add_tab(nullptr, "vault", url);
			emit w.m_tree->activated(
			  w.m_proxy->mapFromSource(w.m_model->index_for_node(n)));
			wait_for([&] { return w.m_views_by_id.value(n->id, nullptr) != nullptr; });
			return w.m_views_by_id.value(n->id, nullptr);
		};
		QAction *gen = nullptr;
		for (QAction *a : w.findChildren<QAction *>())
			if (QString(a->text()).remove('&') == "Generate Password")
				gen = a;

		vault_site site;
		const bool listening = site.listen(QHostAddress::LocalHost, 9931);
		vault_site other;
		const bool other_up = other.listen(QHostAddress::LocalHost, 9934);
		check(listening && other_up, "the vault's site is served on its own origin");

		// **Nothing is pressed here, and that is the test.** This is a browser
		// just started on a stored pairing, and the holder's report: the
		// connection did not survive a restart, because only Connect made one.
		section("after a restart, a login form brings the pairing back by itself");
		auto *bridge = w.findChild<keepass_bridge *>();
		check(bridge != nullptr, "the shell has a bridge");
		check(bridge && !bridge->connected() && !bridge->associated(),
		      "a browser just started holds no connection");
		web_view_backend *login = open_url("http://127.0.0.1:9931/login");
		const bool paired = bridge && wait_for([&] {
			return bridge->connected() && bridge->associated();
		}, 20000);
		check(paired, "the form connects and takes the stored pairing, asking nobody");

		section("a login form is filled from the vault");
		// **Either state is the key coming alive**, because a paired shell
		// fills on load (sec 13.2: the script asks as soon as it sees a
		// password field). With a vault that answers fast the key can pass
		// "has a login form" and reach "filled" before this looks -- the
		// second hull run did, and the check failed on a fill that worked.
		// Pressing it then is "fill again", which is still the path tested.
		const bool asked = wait_for([&] {
			return key->isEnabled() && (key->toolTip().contains("login form") ||
			                            key->text().contains("✓"));
		}, 15000);
		check(asked, QString("the key comes alive for a vault site (%1)").arg(key->toolTip()));
		if (paired && asked) {
			key->trigger();
			const bool filled = wait_for([&] {
				return field(login, "input[type=password]").size() > 0;
			}, 20000);
			check(filled, "pressing it fills the password field");
			check(field(login, "input[name=user]") == "alice",
			      QString("with the vault's username (%1)").arg(field(login, "input[name=user]")));
			check(field(login, "input[type=password]").size() == 16,
			      QString("and its password, %1 characters, not shown here")
			          .arg(field(login, "input[type=password]").size()));
			check(key->text().contains("✓"), QString("and the key says so (%1)").arg(key->text()));

			// **Signing in with what was filled is not a new login.** It used
			// to be offered for saving, on every sign-in, because what the
			// vault returned was kept without its passwords and so could not
			// be recognised. Any prompt is dismissed and counted.
			int asked_again = 0;
			QTimer refuse;
			refuse.setInterval(200);
			QObject::connect(&refuse, &QTimer::timeout, [&] {
				auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
				if (!box || !box->text().contains("Save the password")) return;
				++asked_again;
				if (QAbstractButton *no = box->button(QMessageBox::No)) no->click();
			});
			refuse.start();
			run(login, "document.querySelector('button').click();");
			spin(4000);
			refuse.stop();
			check(asked_again == 0,
			      QString("and submitting the filled login does not ask to save "
			              "what the vault already has (%1 prompts)").arg(asked_again));
		}

		section("a new-password field gets a generated password");
		web_view_backend *signup = open_url("http://127.0.0.1:9931/signup");
		wait_for([&] { return field(signup, "input[type=password]") == ""; }, 8000);
		spin(1500);
		check(gen && gen->isEnabled(), "Passwords > Generate Password is offered");
		if (gen && paired) {
			gen->trigger();
			const bool made = wait_for([&] {
				return field(signup, "input[type=password]").size() >= 8;
			}, 20000);
			check(made, QString("and puts a password into the new-password field "
			                    "(%1 characters, not shown here)")
			                .arg(field(signup, "input[type=password]").size()));
		}

		section("a login typed into a page is offered to the vault, and saved");
		web_view_backend *fresh = open_url("http://127.0.0.1:9934/login");
		spin(2500);
		// The prompt is modal, so it is answered from inside its own loop --
		// and the answerer runs to the end of the section rather than stopping
		// at the first prompt, so a second one is counted instead of hanging
		// the run. The first hull run did hang there: the click and the submit
		// watchers each offered the login, and the second prompt opened inside
		// the first's loop with nobody left to answer it.
		int prompts = 0;
		QTimer answer;
		answer.setInterval(200);
		QObject::connect(&answer, &QTimer::timeout, [&] {
			auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
			if (!box || !box->text().contains("Save the password")) return;
			++prompts;
			if (QAbstractButton *yes = box->button(QMessageBox::Yes)) yes->click();
		});
		answer.start();
		run(fresh, "document.querySelector('input[name=user]').value='bob';"
		           "document.querySelector('input[type=password]').value='typed-by-try-autofill';"
		           "document.querySelector('button').click();");
		const bool offered = wait_for([&] { return prompts > 0; }, 15000);
		check(offered, "submitting the form asks whether to save it");
		bool listed = false;
		QList<credential> found;
		if (bridge && offered) {
			QObject::connect(bridge, &keepass_bridge::logins, &app,
			                 [&](int tag, const QList<credential> &e) {
				if (tag != 99) return;
				found = e;
				listed = true;
			});
			spin(2000);
			bridge->request_logins("http://127.0.0.1:9934", 99);
			wait_for([&] { return listed; }, 15000);
		}
		check(prompts == 1, QString("once, though the button's click and the "
		                            "form's submit both report it (%1)").arg(prompts));
		// And the same login submitted again, once KeePassXC has said it is
		// stored, is not asked about a second time.
		const int saved_prompts = prompts;
		if (offered) {
			run(fresh, "document.querySelector('button').click();");
			spin(4000);
		}
		answer.stop();
		check(offered && prompts == saved_prompts,
		      QString("and submitting it again does not ask again (%1 more)")
		          .arg(prompts - saved_prompts));
		check(listed && found.size() == 1 && found.first().login == "bob",
		      QString("and the vault then has it (%1 entr%2%3)")
		          .arg(found.size()).arg(found.size() == 1 ? "y" : "ies")
		          .arg(found.isEmpty() ? QString() : ", " + found.first().login));

		// ---- Multi-step sign-ins (sec 13.2) ---------------------------------
		//
		// Every modal from here to the lock is answered and counted, so a
		// picker that should not appear is a failure rather than a hang: a
		// save prompt is answered yes and its words kept, and anything else
		// -- the "Which login?" picker -- is cancelled.
		int pickers = 0;
		QStringList save_texts;
		QTimer sweep;
		sweep.setInterval(200);
		QObject::connect(&sweep, &QTimer::timeout, [&] {
			QWidget *m = QApplication::activeModalWidget();
			if (!m) return;
			if (auto *box = qobject_cast<QMessageBox *>(m)) {
				if (box->text().contains("Save the password")) {
					save_texts << box->text();
					if (QAbstractButton *yes = box->button(QMessageBox::Yes)) yes->click();
					return;
				}
			}
			if (m->windowTitle().contains("Which login")) {
				++pickers;
				qobject_cast<QDialog *>(m)->reject();
			}
		});
		sweep.start();

		// Step two in the SAME tab, as a sign-in does it: what page one said
		// is kept by that tab's controller, and a new tab has its own.
		auto go = [&](web_view_backend *v, const QString &path) {
			run(v, QString("location.href='%1';").arg(path));
			spin(3000);
		};

		section("a sign-in that asks who you are first");
		web_view_backend *step1 = open_url("http://127.0.0.1:9931/step1");
		const bool id_filled = wait_for([&] {
			return field(step1, "input[name=user]") == "alice";
		}, 20000);
		check(id_filled, QString("the username page is filled with the login (%1)")
		                     .arg(field(step1, "input[name=user]")));
		run(step1, "document.querySelector('button').click();");
		spin(1500);
		go(step1, "/step2");
		web_view_backend *step2 = step1;
		const bool pw_filled = wait_for([&] {
			return field(step2, "input[type=password]").size() == 16;
		}, 20000);
		check(pw_filled, QString("and the password page after it with the password "
		                         "(%1 characters, not shown here)")
		                     .arg(field(step2, "input[type=password]").size()));

		section("one page that swaps the username for a password");
		web_view_backend *one = open_url("http://127.0.0.1:9931/onepage");
		const bool one_id = wait_for([&] {
			return field(one, "input[name=user]") == "alice";
		}, 20000);
		check(one_id, QString("the username is filled (%1)").arg(field(one, "input[name=user]")));
		run(one, "document.getElementById('next').click();");
		const bool one_pw = wait_for([&] {
			return field(one, "input[type=password]").size() == 16;
		}, 20000);
		check(one_pw, QString("and the password field that replaces it, without a "
		                      "reload (%1 characters, not shown here)")
		                  .arg(field(one, "input[type=password]").size()));

		section("a two-page sign-in is saved under the login from page one");
		web_view_backend *d1 = open_url("http://127.0.0.1:9934/step1");
		spin(2500);
		run(d1, "document.querySelector('input[name=user]').value='dave';"
		        "document.querySelector('button').click();");
		spin(1500);
		go(d1, "/step2");
		web_view_backend *d2 = d1;
		// The vault holds bob here and nobody called dave yet, so page two
		// must stay empty rather than take bob's password.
		check(field(d2, "input[type=password]").isEmpty() &&
		          key->toolTip().contains("dave"),
		      QString("page two is not filled with another account's password "
		              "(%1 characters; %2)")
		          .arg(field(d2, "input[type=password]").size()).arg(key->toolTip()));
		run(d2, "document.querySelector('input[type=password]').value='typed-for-dave';"
		        "document.querySelector('button').click();");
		const bool dave_asked = wait_for([&] { return !save_texts.isEmpty(); }, 15000);
		check(dave_asked && save_texts.first().contains("dave"),
		      QString("the save prompt names the login typed on page one (%1)")
		          .arg(save_texts.value(0)));

		section("and page two fills the account page one named, of several");
		// The vault holds bob and now dave for :9934, so page two has a
		// choice to make; page one has already made it.
		spin(2000);
		web_view_backend *e1 = open_url("http://127.0.0.1:9934/step1");
		spin(2500);
		// The picker for page one's own fill is expected and cancelled; the
		// count that matters is page two's.
		run(e1, "document.querySelector('input[name=user]').value='dave';"
		        "document.querySelector('button').click();");
		spin(1500);
		const int pickers_before = pickers;
		go(e1, "/step2");
		web_view_backend *e2 = e1;
		const bool dave_filled = wait_for([&] {
			return field(e2, "input[type=password]") == "typed-for-dave";
		}, 20000);
		check(dave_filled && pickers == pickers_before,
		      QString("dave's password, without asking which (%1 pickers)")
		          .arg(pickers - pickers_before));
		sweep.stop();

		// The holder's second report: with the pairing gone from KeePassXC's side,
		// Connect said "Already paired" and there was no way to link again.
		section("a pairing KeePassXC refuses is linked again by Connect");
		{
			const QString stale = QStringLiteral("no-such-connection");
			const QString stale_key = QString::fromLatin1(QByteArray(32, 'k').toBase64());
			credential_store::save(stale, stale_key);
			bridge->set_association(stale, stale_key);
			connect_keepass(w);
			const bool again = wait_for([&] {
				return bridge->association_id() != stale;
			}, 40000);
			check(again, QString("Connect asks KeePassXC again (%1)").arg(bridge->association_id()));
			check(!bridge->pairing_refused(), "and the refusal is over");
			QString kept_id, kept_key;
			check(credential_store::load(&kept_id, &kept_key) &&
			      kept_id == bridge->association_id() && kept_key != stale_key,
			      "and the new pairing is what is stored, with a key of its own");
			bool accepted = false;
			QObject scope;
			QObject::connect(bridge, &keepass_bridge::associated_changed, &scope,
			                 [&accepted](bool ok, const QString &) { accepted = ok; });
			connect_keepass(w);
			check(wait_for([&] { return accepted; }, 15000),
			      "and Connect after that finds it accepted, asking nobody");
		}

		// **The menu says it is connected** (the holder, 2026-11-12: "it still
		// says connect to keepassxc, nothing indicates if I'm connected"). Read
		// as a person would see it, with the menu opened the way Qt opens it.
		section("the Passwords menu says it is connected, and as whom");
		{
			QMenu *pw = nullptr;
			for (QMenu *m : w.findChildren<QMenu *>())
				if (QString(m->title()).remove('&') == "Passwords")
					pw = m;
			QAction *link = nullptr, *forget = nullptr;
			for (QAction *a : pw ? pw->actions() : QList<QAction *>()) {
				const QString t = QString(a->text()).remove('&');
				if (t.startsWith("Connect"))
					link = a;
				if (t == "Forget Pairing")
					forget = a;
			}
			if (pw)
				emit pw->aboutToShow();
			const QString shown = link ? QString(link->text()).remove('&') : QString();
			check(link && link->isChecked() &&
			          shown == QString("Connected to KeePassXC as \u201c%1\u201d")
			                     .arg(bridge->association_id()),
			      QString("the entry reads as connected, named, and ticked (%1)").arg(shown));
			check(forget && forget->isEnabled(),
			      "and Forget Pairing is offered for the pairing made in this run");
		}

		section("a locked vault is said to be locked, on the key");
		// Locked the way the holder's would be, from KeePassXC itself; its
		// D-Bus method rather than a keystroke, which needs a window manager
		// this machine has not got.
		const int rc = QProcess::execute("dbus-send",
		  { "--session", "--print-reply", "--dest=org.keepassxc.KeePassXC.MainWindow",
		    "/keepassxc", "org.keepassxc.KeePassXC.MainWindow.lockAllDatabases" });
		check(rc == 0, QString("KeePassXC was asked to lock (dbus-send %1)").arg(rc));
		open_url("http://127.0.0.1:9931/login");
		const bool said_locked = wait_for([&] {
			return key->toolTip().contains("locked");
		}, 15000);
		check(said_locked, QString("the key says the vault is locked rather than "
		                           "offering a fill that cannot come (%1, %2)")
		                       .arg(key->text(), key->toolTip()));
	}

	std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
	return g_fail == 0 ? 0 : 1;
}
