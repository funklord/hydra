// Moving between pages: what the toolbar offers, and whether it is true.
//
// Back, Forward and Reload were permanently enabled, including on an empty tab
// where none of them did anything at all -- the same defect the Media button
// had, with a better cure available: a navigation button does not need a status
// message explaining why it did nothing, it needs to look unavailable.
//
// **Driven with real pages, from local files.** History is Chromium's, not
// ours, and the only way to find out whether `canGoBack` says what the toolbar
// claims is to navigate. Two `file://` documents build exactly the history a
// person builds by following a link.
//
// What the window *says* about a page lives in `try_chrome`; the tools that act
// on one live in `try_pagetools`.
#include "shell_fixture.h"

#include "node.h"
#include "settings_dialog.h"
#include "policy.h"
#include "tab_tree_model.h"
#include "tree_sort_proxy.h"
#include "tab_tree_view.h"
#include <QAbstractButton>
#include <QAction>
#include "web_view_backend.h"

#include <QFile>
#include <QHostInfo>
#include <QAbstractItemView>
#include <QCompleter>
#include <QKeyEvent>
#include <QSortFilterProxyModel>
#include <QApplication>
#include <QMouseEvent>
#include <QEnterEvent>
#include <QCursor>
#include <QStatusBar>

#ifndef HYDRA_SRC_DIR
#define HYDRA_SRC_DIR "../src"
#endif

int main(int argc, char *argv[]) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
	QApplication app(argc, argv);
	using namespace shell;

	fixture f("/tmp/hydra-navigate");
	main_window &w   = f.window;
	QAction   *back  = f.back, *fwd = f.fwd, *reload = f.reload;
	QLineEdit *address = f.address;
	QTreeView *tv    = f.tv;
	policy_engine &policy = f.policy;
	const QString out = f.out, one = f.one, two = f.two;
	(void)fwd; (void)back; (void)reload; (void)tv; (void)policy;
	(void)one; (void)two;

	if (!back || !fwd || !reload || !address || !tv) {
		std::printf("the window did not come up as expected\n");
		return 1;
	}

	section("the three buttons exist and can be read");
	check(back && fwd && reload && address,
	      "Back, Forward, Reload and the address bar are all there");
	if (!back || !fwd || !reload || !address) {
		std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
		return 1;
	}

	section("with no page open");
	{
		// The case that started this. All three were enabled on an empty tab,
		// and pressing any of them did nothing whatsoever.
		check(!back->isEnabled(),   "Back is greyed");
		check(!fwd->isEnabled(),    "Forward is greyed");
		check(!reload->isEnabled(), "Reload is greyed -- there is nothing to reload");
	}

	check(f.open_tab(0, "one.html"), "the first page loads");
	section("on the first page of a tab");
	{
		settle(reload, true);
		check(reload->isEnabled(), "Reload works now that there is a page");
		check(!back->isEnabled(),  "Back is still greyed -- nothing precedes it");
		check(!fwd->isEnabled(),   "and so is Forward");
	}

	section("after going somewhere else");
	{
		address->setText(QUrl::fromLocalFile(two).toString());
		emit address->returnPressed();
		check(wait_for(address, "two.html"), "the second page loads");
		settle(back, true);
		check(back->isEnabled(), "Back comes alive");
		check(!fwd->isEnabled(), "Forward stays greyed -- nothing was undone yet");
	}

	section("after going back");
	{
		back->trigger();
		check(wait_for(address, "one.html"), "the first page returns");
		settle(fwd, true);
		check(fwd->isEnabled(),   "Forward comes alive");
		check(!back->isEnabled(), "and Back goes grey at the start of history");
	}

	section("the Reload button becomes Stop while a page is arriving");
	{
		// **Watched rather than sampled.** Even a local file goes through
		// loadStarted and loadFinished, so the button is Stop for a moment
		// too short to catch by looking; recording every change to the action
		// catches it however fast the page arrives.
		check(reload->text().contains("Reload"),
		      QString("it is Reload while nothing is loading (%1)").arg(reload->text()));

		QStringList seen;
		auto conn = QObject::connect(reload, &QAction::changed, reload,
		                              [&seen, reload] { seen << reload->text(); });
		address->setText(QUrl::fromLocalFile(two).toString());
		emit address->returnPressed();
		check(wait_for(address, "two.html"), "a page loads");
		spin(600);
		QObject::disconnect(conn);

		check(seen.filter("Stop").size() > 0,
		      QString("it offered Stop while the page was on its way (%1)")
		          .arg(seen.join(", ").left(48)));
		check(reload->text().contains("Reload"),
		      QString("and it is Reload again once the page arrived (%1)")
		          .arg(reload->text()));

		// Back to the first page, so the sections after this one still find
		// what they expect.
		back->trigger();
		wait_for(address, "one.html");
		spin(300);
	}

	section("a page asking for another window");
	{
		// **Unhandled is not the same as refused.** With nothing implementing
		// this, a target="_blank" link did nothing whatsoever -- and a blocked
		// popup looked exactly the same, which is how the gap survived beside
		// a popup setting that appeared to work.
		//
		// Driven directly: what is worth checking is the decision and where
		// the tab lands, and Qt's own signal is one line of wiring.
		auto *model = w.findChild<tab_tree_model *>();
		node *folder = model->root()->children.first();
		// The tab the driver opened at the start, which is the one that will
		// be asking: `open_new_window` parents onto whatever view is current.
		node *asking = folder->children.first();
		const int before = folder->children.size();
		const int under_asking = asking->children.size();

		// A click. Chromium's rule and the right one: the popup setting exists
		// to stop pages opening windows nobody asked for, not to break links.
		// `background=false`: this case is about a link that TAKES you to the
		// new tab, which is what a `target="_blank"` click does. The
		// background destination has its own case in `test_rotation`.
		node *made = w.open_new_window(QUrl("https://example.test/clicked"),
		                                /*user_initiated=*/true,
		                                /*background=*/false);
		spin(400);
		check(made != nullptr, "a clicked link opens even with popups blocked");
		// **This used to assert the opposite, and its own message said so.**
		// It checked that the new tab arrived beside the asking one, under the
		// folder, while the message read "under the tab that asked, where the
		// tree shows the relationship" -- the same contradiction the shell
		// carried, where the comment described the design and the code
		// described a restriction. A tab can hold children now (sec 5.5), so the
		// relationship is recorded where both always said it should be.
		check(folder->children.size() == before,
		      QString("not beside the tab that asked (%1 -> %2)")
		          .arg(before).arg(folder->children.size()));
		check(asking->children.size() == under_asking + 1,
		      QString("but under it, as a sub-tab (%1 -> %2)")
		          .arg(under_asking).arg(asking->children.size()));
		if (made)
			check(made->parent == asking,
			      "under the tab that asked, where the tree shows the relation");

		// A script, with the default policy, which blocks popups.
		// Counted where the tabs now land, which is under the asking tab
		// rather than beside it.
		const int after_click = asking->children.size();
		QStatusBar *sb = w.findChild<QStatusBar *>();
		node *blocked = w.open_new_window(QUrl("https://example.test/popup"),
		                                   /*user_initiated=*/false,
		                                   /*background=*/false);
		spin(300);
		check(blocked == nullptr, "a script-opened window is refused");
		check(asking->children.size() == after_click,
		      "and leaves no tab behind");
		check(sb && sb->currentMessage().contains("Blocked"),
		      QString("out loud, not silently (%1)")
		          .arg(sb ? sb->currentMessage() : QString()));

		// The same request once the site is allowed popups.
		policy.set_setting("*", policy::feature::popups, policy::setting::allow);
		node *allowed = w.open_new_window(QUrl("https://example.test/allowed"),
		                                   /*user_initiated=*/false,
		                                   /*background=*/false);
		spin(300);
		check(allowed != nullptr, "allowing popups lets one through");
		policy.set_setting("*", policy::feature::popups, policy::setting::block);
	}

	section("a new tab is the tab the address bar is talking to");
	{
		// The reported defect, and both of its symptoms from one cause.
		// `add_tab` makes a row with no address -- that is what a new tab *is*
		// -- and `open_node` refused any node whose url was empty, so nothing
		// was ever shown for it and the stack went on showing the tab before.
		//
		// From there the tree gained a row that never loaded and so never
		// changed the title `add_tab` gave it, while `current_view()` -- which
		// reads the stack, not the tree -- still answered with the previous
		// tab. `new_tab` then focuses the address bar, inviting an address, and
		// `navigate_to_address` loaded it into whatever was showing. One defect,
		// wearing "the tab doesn't update its text" and "it opens the wrong
		// page" at the same time.
		auto *model = w.findChild<tab_tree_model *>();
		node *folder = model->root()->children.first();

		check(f.open_tab(0, "one.html"), "the first tab is showing page one");
		const int before = folder->children.size();

		// Through the menu entry, which is the way a person reaches it.
		QAction *new_tab_action = nullptr;
		for (QAction *a : w.findChildren<QAction *>())
			if (QString(a->text()).remove('&') == "New Tab")
				new_tab_action = a;
		check(new_tab_action != nullptr, "the menu offers New Tab");
		if (new_tab_action) {
			new_tab_action->trigger();
			spin(1500);
			check(folder->children.size() == before + 1,
			      QString("which adds a row beside the tab that was showing "
			               "(%1 -> %2)").arg(before)
			          .arg(folder->children.size()));
			node *fresh = folder->children.last();

			// The tree has to agree about which row is current, because that is
			// what the shell reads to decide where the *next* tab is filed.
			node *current = nullptr;
			if (tv->currentIndex().isValid()) {
				auto *proxy = qobject_cast<QSortFilterProxyModel *>(tv->model());
				const QModelIndex src = proxy
				  ? proxy->mapToSource(tv->currentIndex()) : tv->currentIndex();
				current = model->node_for_index(src);
			}
			check(current == fresh,
			      QString("and highlights it in the tree (%1)")
			          .arg(current ? current->title : QString("nothing")));

			// Now the gesture the address bar was just focused for.
			address->setText(QUrl::fromLocalFile(two).toString());
			emit address->returnPressed();
			check(wait_for(address, "two.html"),
			      "typing an address after New Tab loads it");
			f.wait_idle();

			// Loaded into the *new* tab. The old one is still on page one, and
			// under the defect it was the old one that moved.
			check(f.open_tab(0, "one.html"),
			      "and the tab that was showing before is still on page one");

			// The new row wears the page's title rather than the placeholder
			// `add_tab` gave it -- which is only possible because a page loaded
			// into it at all.
			check(fresh->title != "New tab",
			      QString("and the new row took the page's title (%1)")
			          .arg(fresh->title));
		}
	}

	section("a redirect does not eat what somebody is typing");
	{
		// A page that moves on its own -- a meta refresh, a JavaScript
		// redirect, a slow load that commits late -- emits `url_changed`
		// whenever it gets there, and `update_address` wrote that straight
		// into the field. If the person is in the middle of typing an address
		// when it lands, their text is gone mid-keystroke.
		//
		// Written by hand rather than through `write_page`, which builds the
		// whole document from its argument and uses it as the title too.
		const QString slow = f.out + "/slow.html";
		QFile sf(slow);
		if (sf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
			sf.write(QString("<!doctype html><html><head><title>slow</title>"
			                    "<meta http-equiv=\"refresh\" "
			                    "content=\"2;url=%1\"></head>"
			                    "<body><p>slow</p></body></html>\n")
			               .arg(QUrl::fromLocalFile(two).toString()).toUtf8());
			sf.close();
		}

		w.open_url(QUrl::fromLocalFile(slow));
		check(wait_for(address, "slow.html"), "a self-redirecting page is open");
		// The row `open_url` filed under the root, so the redirect can be
		// observed on the view itself rather than on the field under test.
		auto *nav_model = w.findChild<tab_tree_model *>();
		node *redirecting = nav_model->root()->children.last();

		// Typed, not assigned: `setText` clears the modified flag, and what
		// separates "somebody is editing this" from "the browser filled it in"
		// is exactly that flag.
		address->setFocus();
		address->clear();
		address->insert("example.or");
		check(address->text() == "example.or",
		       "with a half-typed address in the bar");

		// Long enough for the refresh to fire and commit.
		for (int waited = 0; waited < 6000 && !address->text().isEmpty() &&
		                      address->text() == "example.or"; waited += 200)
			spin(200);
		// It arrived, so the check below is about what the field kept rather
		// than about a redirect that never happened.
		web_view_backend *v =
		  w.m_views_by_id.value(redirecting->id, nullptr);
		const QString now = v ? v->url().toString() : QString();
		check(now.contains("two.html"),
		       QString("the redirect arrived (%1)").arg(now));
		check(address->text() == "example.or",
		       QString("and the half-typed address survived it (%1)")
		           .arg(address->text()));

		// **The other half, and it is what keeps the guard from stranding the
		// bar.** Leaving a half-typed address alone is only right while the
		// person is still on that page: moving to another tab is a different
		// address and a question they just asked, so the field has to catch
		// up. Without this the guard would be a hang -- the typed text would
		// sit there through every tab switch, describing nothing.
		check(f.open_tab(0, "one.html"),
		       "switching to another tab loads it");
		check(address->text().contains("one.html"),
		       QString("and the bar follows rather than keeping the typing "
		                "(%1)").arg(address->text()));

		// **And Escape, which the guard above makes necessary.** Leaving a
		// modified field alone means nothing puts the true address back
		// either, so an abandoned edit would sit there describing a page the
		// window is not on. Every browser answers that with Escape, and this
		// one now does.
		address->setFocus();
		address->clear();
		address->insert("half-typed nonsense");
		check(address->text() == "half-typed nonsense",
		       "with something half-typed in the bar again");
		QKeyEvent esc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
		QApplication::sendEvent(address, &esc);
		spin(100);
		check(address->text().contains("one.html"),
		       QString("Escape puts the page's own address back (%1)")
		           .arg(address->text()));
		check(!address->isModified(),
		       "and the field is no longer an edit in progress, so the next "
		       "navigation may write to it");
	}

	// **What the page said to its own console**, which nothing in this program
	// could see until now.
	//
	// Added for a player that fails only when embedded: it printed "Failed to
	// setup player" and never issued its first API call. Blocked requests
	// still reach the observers, so the request log said nothing -- the call
	// was absent rather than refused, and no request log can show a script
	// deciding not to ask.
	//
	// **Asserted because the failure mode is silence.** `HYDRA_CONSOLE`
	// printing nothing and a page saying nothing are the same thing from
	// outside, so a signal that quietly never fires would send the next
	// person looking in the wrong place with more confidence than before.
	section("the page's own console reaches us");
	{
		node *talker = w.m_model->add_tab(nullptr, "talker", QString());
		check(talker != nullptr, "a tab to talk from");
		if (talker) {
			const QModelIndex idx =
			  w.m_proxy->mapFromSource(w.m_model->index_for_node(talker));
			emit w.m_tree->activated(idx);
			spin(600);

			web_view_backend *v = w.m_views_by_id.value(talker->id, nullptr);
			check(v != nullptr, "with a view behind it");
			if (v) {
				QStringList heard;
				int worst = -1;
				QObject::connect(v, &web_view_backend::console_message,
				                  [&](int level, const QString &text, int,
				                      const QString &) {
					heard << text;
					worst = qMax(worst, level);
				});
				// `error`, so the level travels as well as the text -- the
				// engine's enum does not cross the seam and an int that is
				// always zero would look exactly like one that works.
				v->load(QUrl("data:text/html,<script>"
				              "console.error('hydra-console-probe')"
				              "</script>"));
				for (int waited = 0; waited < 8000 && heard.isEmpty();
				     waited += 200)
					spin(200);

				check(heard.contains("hydra-console-probe"),
				       QString("a console.error arrives (%1)")
				         .arg(heard.isEmpty() ? QStringLiteral("nothing heard")
				                               : heard.join("; ")));
				check(worst == 2,
				       QString("at the level the page used (%1, error is 2)")
				         .arg(worst));
			}
		}
	}

	// **The bar suggests from the tree while somebody types**, and choosing a
	// suggestion goes there (`address_suggest.h`). Typed key by key, because
	// setText is not an edit and the suggestions answer edits only.
	section("typing offers the tree's pages, and choosing one goes there");
	{
		auto *completer = address->completer();
		check(completer != nullptr, "the bar has a completer");
		if (completer) {
			address->setFocus();
			address->selectAll();
			for (const QChar c : QStringLiteral("tw")) {
				QKeyEvent press(QEvent::KeyPress, 0, Qt::NoModifier, QString(c));
				QApplication::sendEvent(address, &press);
			}
			spin(300);
			QAbstractItemModel *m = completer->model();
			QStringList offered;
			for (int r = 0; m && r < m->rowCount(); ++r)
				offered << m->index(r, 0).data(Qt::EditRole).toString();
			check(completer->popup()->isVisible() && offered.size() == 1 &&
			        offered.first() == QUrl::fromLocalFile(two).toString(),
			      QString("\"tw\" offers the page titled Two (%1)").arg(offered.join(' ')));
			if (!offered.isEmpty()) {
				emit completer->activated(m->index(0, 0));
				spin(1500);
				web_view_backend *v = nullptr;
				for (web_view_backend *x : w.findChildren<web_view_backend *>())
					if (x->widget() && x->widget()->isVisible())
						v = x;
				check(v && v->url() == QUrl::fromLocalFile(two),
				      QString("and choosing it goes there (%1)")
				          .arg(v ? v->url().toString() : QStringLiteral("no view")));
			}
			address->clear();
			QKeyEvent press(QEvent::KeyPress, 0, Qt::NoModifier, QStringLiteral("q"));
			QApplication::sendEvent(address, &press);
			spin(200);
			check(!completer->popup()->isVisible(), "and nothing is offered for what matches nothing");
		}
	}

	// **What was typed is where Return goes**, though a page in the tree starts
	// with it: the completer made that page current and Return took it
	// (main_window::refresh_suggestions). **And Escape closes the list
	// first** and keeps the typing; the second Escape puts the address back.
	// Keys go to the popup, which holds the keyboard while it shows.
	section("Return goes where was typed, and Escape closes the list first");
	{
		auto *completer = address->completer();
		const QString full = QUrl::fromLocalFile(two).toString();
		const QString typed = full.left(full.size() - 4);   // ".../two."
		auto type_in = [&](const QString &text) {
			address->setFocus();
			address->selectAll();
			for (const QChar c : text) {
				QKeyEvent press(QEvent::KeyPress, 0, Qt::NoModifier, QString(c));
				QApplication::sendEvent(address, &press);
			}
			spin(300);
		};
		auto key = [&](Qt::Key k) {
			QWidget *to = completer && completer->popup()->isVisible()
			                ? static_cast<QWidget *>(completer->popup()) : address;
			QKeyEvent press(QEvent::KeyPress, k, Qt::NoModifier);
			QApplication::sendEvent(to, &press);
			spin(100);
		};
		if (completer) {
			type_in(typed);
			check(completer->popup()->isVisible() &&
			        !completer->popup()->currentIndex().isValid(),
			      "the page that starts with it is offered, and not chosen");
			key(Qt::Key_Escape);
			check(!completer->popup()->isVisible() && address->text() == typed,
			      QString("the first Escape closes the list and keeps the typing (%1)")
			          .arg(address->text()));
			key(Qt::Key_Escape);
			check(address->text() != typed, "the second puts the address back");

			type_in(typed);
			key(Qt::Key_Return);
			spin(1500);
			check(address->text() == typed,
			      QString("Return goes to what was typed (%1)").arg(address->text()));

			type_in(typed);
			key(Qt::Key_Down);
			const QModelIndex chosen = completer->popup()->currentIndex();
			const QString row = chosen.data(Qt::EditRole).toString();
			check(chosen.isValid() && address->text() == row && address->isModified(),
			      QString("Down chooses a row, and the bar holds it as typed (%1; %2 %3 %4)")
			          .arg(row, address->text()).arg(chosen.isValid()).arg(address->isModified()));
			key(Qt::Key_Escape);
			key(Qt::Key_Escape);
		}
	}

	// **A page hidden under the pointer is told the pointer left**, and shown
	// under it again is told where it is (`qtwebengine_view::eventFilter`).
	// Switching tabs from the keyboard left a video preview's page believing
	// the pointer was still on it, so the preview played on and came back
	// playing (the holder, 2026-12-12). The page writes what it was last told
	// into the DOM, which the isolated world reads.
	section("a page hidden under the pointer hears it leave, and shown hears it back");
	{
		const QString page = out + "/hover.html";
		{
			QFile f(page);
			f.open(QIODevice::WriteOnly);
			f.write("<!doctype html><html><body style='margin:0'>"
			        "<div id=box style='position:fixed;inset:0;background:#335'></div>"
			        "<script>var b=document.getElementById('box');"
			        "b.addEventListener('mouseenter',function(){document.body.dataset.h='in'});"
			        "b.addEventListener('mouseleave',function(){document.body.dataset.h='out'});"
			        "</script></body></html>");
		}
		address->setText(QUrl::fromLocalFile(page).toString());
		emit address->returnPressed();
		wait_for(address, "hover.html");
		spin(800);
		web_view_backend *v = nullptr;
		for (web_view_backend *x : w.findChildren<web_view_backend *>())
			if (x->widget() && x->widget()->isVisible())
				v = x;
		QWidget *input = v && v->widget() ? v->widget()->focusProxy() : nullptr;
		auto said = [&]() {
			QString got = QStringLiteral("(no answer)");
			bool back = false;
			v->run_probe("document.body.dataset.h || 'none'",
			             [&](const QString &a) { got = a; back = true; });
			for (int i = 0; i < 40 && !back; ++i)
				spin(50);
			return got;
		};
		check(input != nullptr, "the page has a widget taking its input");
		if (input) {
			const QPoint mid = input->rect().center();
			QEnterEvent enter(mid, input->mapTo(input->window(), mid), input->mapToGlobal(mid));
			QApplication::sendEvent(input, &enter);
			QMouseEvent move(QEvent::MouseMove, mid, input->mapTo(input->window(), mid),
			                 input->mapToGlobal(mid), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
			QApplication::sendEvent(input, &move);
			spin(400);
			check(said() == "in", QString("the pointer is on the page (%1)").arg(said()));
			v->widget()->hide();
			spin(400);
			check(said() == "out",
			      QString("hidden, the page is told the pointer left (%1)").arg(said()));
			// Shown again under the pointer: only where the pointer can be
			// put somewhere, which offscreen it cannot.
			if (QGuiApplication::platformName() != QLatin1String("offscreen")) {
				QCursor::setPos(input->mapToGlobal(mid));
				spin(200);
				v->widget()->show();
				spin(600);
				check(said() == "in",
				      QString("and shown under the pointer, that it is back (%1)").arg(said()));
			} else {
				v->widget()->show();
				std::printf("  --    the show half needs a display: the pointer cannot be placed offscreen\n");
			}
		}
	}

	// **`nas/share` or `AC/DC` is the network's to decide** (`host_to_ask`).
	// This machine's own name, which the resolver knows, with a path, goes to
	// that machine; a made-up word with a path is searched. The search engine
	// is pointed at a port nothing listens on, so no search leaves the machine
	// -- what is read is the address each was sent to.
	section("a single-label host with a path is looked up before it is searched");
	{
		const QString saved = settings_store::search_engine();
		settings_store::set_search_engine("http://127.0.0.1:1/search?q=%1");
		auto sent_to = [&](const QString &typed) {
			address->setText(typed);
			emit address->returnPressed();
			web_view_backend *v = nullptr;
			for (int i = 0; i < 50; ++i) {
				spin(100);
				for (web_view_backend *x : w.findChildren<web_view_backend *>())
					if (x->widget() && x->widget()->isVisible())
						v = x;
				if (v && v->url().toString().contains(typed.section('/', 0, 0)))
					break;
			}
			return v ? v->url() : QUrl();
		};
		const QString me = QHostInfo::localHostName();
		const QHostInfo known = QHostInfo::fromName(me);
		if (me.contains('.') || known.error() != QHostInfo::NoError || known.addresses().isEmpty()) {
			std::printf("  --    not checked: this machine's name (%s) is not a single "
			            "label the resolver knows\n", qPrintable(me));
		} else {
			const QUrl u = sent_to(me + "/share");
			check(u.host() == me.toLower() && u.path() == "/share",
			      QString("%1/share went to that machine (%2)").arg(me, u.toString()));
		}
		const QUrl s = sent_to("nosuchhostzq/share");
		check(s.host() == "127.0.0.1" && s.toString().contains("nosuchhostzq"),
		      QString("a word nothing answers to was searched for (%1)").arg(s.toString()));
		settings_store::set_search_engine(saved);
	}

	section("a video file opened as a page is not a failed load");
	{
		// **Chromium stops the navigation and plays the file itself**:
		// ERR_ABORTED, then the video plays. The window said "could not be
		// loaded" over a video that was playing (2026-12-11, the example
		// tree's own video page). A file that is not there still fails, and
		// says so -- the control that this checks the message at all.
		// **Not offscreen**: there Chromium's in-process GPU thread segfaults
		// at exit once a video document has been shown -- measured with and
		// without the fix, inside libQt6WebEngineCore, and not on X -- and a
		// crash at exit would read as this driver failing. On a display the
		// check fails without the fix and passes with it (2026-12-11, Xvfb).
		if (QGuiApplication::platformName() == QLatin1String("offscreen")) {
			std::printf("  --    not checked offscreen: the engine crashes at exit "
			            "after a video document; run with a display\n");
		} else {
			QStatusBar *bar = w.findChild<QStatusBar *>();
			const auto said_after = [&](const QUrl &u) {
				if (bar)
					bar->clearMessage();
				address->setText(u.toString());
				emit address->returnPressed();
				wait_for(address, u.fileName());
				spin(1500);
				return bar ? bar->currentMessage() : QString("(no status bar)");
			};
			const QString video = QString::fromUtf8(HYDRA_SRC_DIR "/../test/fixture/media/tiny.webm");
			const QString played = said_after(QUrl::fromLocalFile(video));
			check(QFile::exists(video) && !played.contains("could not be loaded"),
			      QString("the video's page is not called a failure (%1)").arg(played));
			const QString missing = said_after(QUrl::fromLocalFile(out + "/no-such-page.html"));
			check(missing.contains("could not be loaded"),
			      QString("and a page that is not there still is (%1)").arg(missing));
		}
	}

	return report();
}
