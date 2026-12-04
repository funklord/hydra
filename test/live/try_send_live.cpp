// The Messenger window's reply, tried against the real page, on a COPY of a
// logged-in profile (project.md #site-app-send). The holder asked for the
// first live try on 2026-12-04.
//
//   HYDRA_LIVE_OK=1 ./try_send_live                    # look, send nothing
//   HYDRA_LIVE_OK=1 HYDRA_SEND_OK=1 ./try_send_live    # and send one line
//
// **Who receives it: the account itself, and nobody else.** The one
// conversation this opens is the account's own -- its id is the `c_user`
// cookie, which the page can read -- so the line lands in a conversation only
// the holder sees. No other conversation is opened, and it refuses if that
// one reads as unread, as every live run here does.
//
// **What it prints: shapes and counts, never content.** No name, no
// message text other than its own test line, no id: labels are printed as
// shapes, letters as `a` and digits as `9`.
//
// Without HYDRA_SEND_OK=1 it stops before the window's Send, having only
// looked at the composer. Three looks besides, each by its own variable:
// HYDRA_SEND_E2EE=1 the same conversation at its encrypted address;
// HYDRA_SEND_OTHER=1 the newest other conversation with nothing unread,
// opened and its composer counted, nothing typed or sent there; and
// HYDRA_SEND_CONTINUE=1 presses the self-chat's Continue -- which changes
// the account, and so runs only on the holder's word (given 2026-12-04,
// for the self-chat); HYDRA_SEND_PROBE=1 measures how the editor there
// takes text, and clears it.
//
// **Measured 2026-12-04** (project.md #site-app-send): the self-chat has no
// message box here, at either address, only a notice and Continue; another
// conversation has the Lexical box labelled "Write to <name>". Continue
// leads to a new encrypted chat, which has the box; a line sent there from a
// profile copy was drawn and then marked "Couldn't send" by Messenger. It needs the profile copy laid down first, where
// live_paths.cpp's test mode looks for this driver's profile:
//   ~/.qttest/share/try_send_live/QtWebEngine/hydra
#include "message_store.h"
#include "messenger_app.h"
#include "messenger_window.h"
#include "policy_engine.h"
#include "qtwebengine_factory.h"
#include "request_filter.h"
#include "site_app.h"
#include "web_view_backend.h"

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimer>
#include <cstdio>
#include <functional>
#include <memory>

static void spin(int ms) {
	QEventLoop l;
	QTimer::singleShot(ms, &l, &QEventLoop::quit);
	l.exec();
}
static bool wait_for(const std::function<bool()> &done, int ms) {
	for (int waited = 0; waited < ms; waited += 250) {
		if (done())
			return true;
		spin(250);
	}
	return done();
}

// The answer in shared ownership: a late answer must not write into a
// finished frame (try_site_live.cpp says how that was learned).
static QString probe(web_view_backend *v, const QString &js) {
	struct answer { QString text; bool done = false; };
	auto a = std::make_shared<answer>();
	v->run_probe(js, [a](const QString &r) { a->text = r; a->done = true; });
	if (!wait_for([a] { return a->done; }, 30000))
		return QStringLiteral("(no answer in 30 s)");
	return a->text;
}

// The composer and what is in front of it, as shapes.
static const char *k_composer = R"JS(
  (function () {
    var shape = function (t) {
      return String(t || '').replace(/\p{L}+/gu, 'a').replace(/[0-9]+/g, '9')
        .replace(/[^\x00-\x7f]+/g, '*').slice(0, 60);
    };
    var out = [];
    var boxes = document.querySelectorAll('[role="textbox"][contenteditable="true"]');
    out.push('  editable textboxes: ' + boxes.length);
    for (var i = 0; i < boxes.length; ++i)
      out.push('    label "' + shape(boxes[i].getAttribute('aria-label')) + '", lexical ' +
               (boxes[i].hasAttribute('data-lexical-editor')) + ', holds text ' +
               !!(boxes[i].textContent || '').trim());
    var names = ['Press enter to send', 'Send', 'Press Enter to send'];
    for (var j = 0; j < names.length; ++j)
      out.push('  [aria-label="' + names[j] + '"]: ' +
               document.querySelectorAll('[aria-label="' + names[j] + '"]').length);
    var ds = document.querySelectorAll('[role="dialog"]');
    for (var k = 0; k < ds.length; ++k)
      out.push('  dialog: ' + ds[k].querySelectorAll('input').length + ' inputs, text "' +
               shape((ds[k].textContent || '').replace(/\s+/g, ' ').trim()) + '"');
    out.push('  address is e2ee: ' + /\/e2ee\//.test(location.pathname));
    out.push('  any [contenteditable]: ' + document.querySelectorAll('[contenteditable]').length +
             ', [role=textbox]: ' + document.querySelectorAll('[role="textbox"]').length +
             ', textarea: ' + document.querySelectorAll('textarea').length);
    var m = document.querySelector('[role="main"]');
    if (m) {
      var seen = {}, ls = [];
      var all = m.querySelectorAll('[aria-label], [role="button"]');
      for (var n = 0; n < all.length && ls.length < 25; ++n) {
        var l = all[n].getAttribute('aria-label') || ('button "' + (all[n].innerText || '').trim() + '"');
        // Named controls from a fixed list pass as they are; anything else,
        // a person's name included, as a shape.
        var known = ['Continue', 'Message actions', 'Send', 'Press enter to send', 'Close', 'Reply',
                     'React', 'More', 'Like', 'Learn more', 'Not now', 'Cancel', 'OK'];
        var bare = l.replace(/^button "|"$/g, '');
        var k = known.indexOf(bare) >= 0 ? l : shape(l);
        if (seen[k]) continue;
        seen[k] = 1;
        ls.push(k);
      }
      out.push('  main labels: ' + ls.join(' | '));
      // Which of a fixed list of notice words the tail holds: no text of
      // the conversation itself reaches the output.
      var tail = (m.innerText || '').replace(/\s+/g, ' ').trim().slice(-200).toLowerCase();
      var words = ['encrypted', 'end-to-end', 'moved', 'continue', "can't", 'cannot', 'unavailable',
                   'restore', 'pin', 'history', 'secured', 'chat', 'message', 'yourself', 'notes',
                   'upgrade', 'new', 'older', 'reply', 'request', 'blocked', 'only you', 'device'];
      out.push('  notice words in the tail: ' + words.filter(function (w) { return tail.indexOf(w) >= 0; }).join(', '));
      var cont = Array.prototype.filter.call(m.querySelectorAll('[aria-label="Continue"]'), function (e) { return true; })[0];
      if (cont) out.push('  Continue: tag ' + cont.tagName + ', role ' + cont.getAttribute('role') +
                         ', href ' + (cont.getAttribute('href') ? cont.getAttribute('href').replace(/[0-9]+/g, '9') : '-'));
      out.push('  main text tail: "' + shape((m.innerText || '').replace(/\s+/g, ' ').trim().slice(-200)) + '"');
    }
    return out.join('\n');
  })()
)JS";

// Where the log draws its messages, and where the test words are.
static const char *k_log = R"JS(
		  (function () {
		    var shape = function (t) { return String(t || '').replace(/\p{L}+/gu, 'a').replace(/[0-9]+/g, '9').slice(0, 100); };
		    var log = document.querySelector('[role="log"]');
		    if (!log) return '  no log';
		    var lr = log.getBoundingClientRect();
		    var out = ['  log ' + Math.round(lr.left) + '..' + Math.round(lr.right)];
		    var ms = log.querySelectorAll('[data-message-id]');
		    out.push('  [data-message-id]: ' + ms.length + ', [role=row]: ' + log.querySelectorAll('[role="row"]').length);
		    for (var i = 0; i < ms.length && i < 6; ++i) {
		      var r = ms[i].getBoundingClientRect(), t = (ms[i].innerText || '').trim();
		      var lab = ms[i].closest('[aria-label]');
		      out.push('  message ' + Math.round(r.left) + '..' + Math.round(r.right) + ' w' + Math.round(r.width) +
		               ', text ' + (t.indexOf('Hydra test reply') >= 0 ? JSON.stringify(t.slice(0, 120)) : '"' + shape(t) + '"') +
		               ', nearest label "' + (lab ? shape(lab.getAttribute('aria-label')) : '-') + '"');
		    }
		    // Where the test words are drawn, anywhere in the page.
		    var all = document.querySelectorAll('div, span');
		    var found = 0;
		    for (var k = 0; k < all.length && found < 3; ++k) {
		      var e = all[k];
		      if (e.children.length || (e.textContent || '').indexOf('Hydra test reply') < 0) continue;
		      ++found;
		      var chain = [];
		      for (var up = e, d = 0; up && d < 14; up = up.parentElement, ++d) {
		        var attrs = Array.prototype.map.call(up.attributes, function (a) { return a.name; })
		                      .filter(function (n) { return n !== 'class' && n !== 'style' && n !== 'dir'; });
		        chain.push(up.tagName.toLowerCase() + (up.getAttribute('role') ? '[' + up.getAttribute('role') + ']' : '') +
		                   (attrs.length ? '{' + attrs.join(',') + '}' : ''));
		      }
		      var rr = e.getBoundingClientRect();
		      out.push('  drawn at ' + Math.round(rr.left) + '..' + Math.round(rr.right) + ', in log ' + log.contains(e) + ': ' + chain.join(' < '));
		    }
		    out.push('  test words drawn ' + found + ' times');
		    var ls = log.querySelectorAll('[aria-label]');
		    for (var j = 0; j < ls.length && j < 12; ++j) {
		      var l = ls[j].getAttribute('aria-label');
		      if (/Hydra test reply/.test(l)) out.push('  label: ' + JSON.stringify(l.slice(0, 160)));
		    }
		    return out.join('\n');
		  })()
		)JS";

int main(int argc, char **argv) {
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	if (qgetenv("HYDRA_LIVE_OK") != "1") {
		std::printf("refusing: set HYDRA_LIVE_OK=1 -- this opens a real account\n");
		return 2;
	}
	const bool may_send = qgetenv("HYDRA_SEND_OK") == "1";
	QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
	QApplication app(argc, argv);
	const QString profile = QDir(QStandardPaths::writableLocation(
	                           QStandardPaths::AppDataLocation)).filePath("QtWebEngine/hydra");
	if (!QFile::exists(profile + "/Cookies")) {
		std::printf("no profile copy at %s\n", qPrintable(profile));
		return 2;
	}

	policy_engine       policy;
	request_filter      filter(&policy);
	qtwebengine_factory factory(&filter);
	message_store       store;
	messenger_app       messenger(&store);
	site_app_host       host(&factory, &messenger);
	messenger_window    w(&host, &messenger, &store);
	w.set_leave_after(10 * 60 * 1000);
	w.resize(900, 700);
	w.show();
	host.start();
	const bool on_site = wait_for([&] { return host.current() == site_app_host::state::reading ||
	                                           host.current() == site_app_host::state::needs_you; },
	                              60000);
	if (!on_site || host.current() != site_app_host::state::reading) {
		std::printf("site app did not reach reading (state %d)\n", int(host.current()));
		host.stop();
		return 1;
	}
	spin(15000);
	host.command("scan");
	spin(2000);

	const QString self = probe(host.view(), QStringLiteral(
	  "(function () { var m = /(?:^|; )c_user=(\\d+)/.exec(document.cookie); return m ? m[1] : ''; })()"));
	if (self.isEmpty() || self.startsWith('(')) {
		std::printf("the account's own id is not readable from the page: stopping\n");
		host.stop();
		return 1;
	}
	const QList<site_thread> threads = store.threads("messenger");
	int unread = 0;
	for (const site_thread &t : threads)
		unread += t.unread;
	const site_thread mine = store.thread("messenger", self);
	const bool listed = !mine.id.isEmpty();
	std::printf("conversations read: %d (%d unread); the account's own %s\n",
	            int(threads.size()), unread, listed ? "is in the list" : "is not in the list");
	if (listed && mine.unread) {
		std::printf("the account's own conversation reads as unread: not opening it\n");
		host.stop();
		return 1;
	}

	w.show_thread(self);
	const bool there = wait_for([&] { return messenger_app::thread_of(host.page_url()) == self; }, 30000);
	spin(8000);
	host.command("scan");
	spin(2000);
	std::printf("opened the account's own conversation: %s\n",
	            there ? "on its address" : qPrintable("NOT on its address (" +
	                                                  QString(host.page_url().path()).replace(self, "<self>") + ")"));
	std::printf("composer:\n%s\n", qPrintable(probe(host.view(), QString::fromUtf8(k_composer))));
	{
		bool told = false;
		for (QLabel *l : w.findChildren<QLabel *>())
			told |= l->text().startsWith("Messenger takes no reply");
		w.set_sending(true);
		for (QLabel *l : w.findChildren<QLabel *>())
			told |= l->isVisible() && l->text().startsWith("Messenger takes no reply");
		w.set_sending(false);
		wait_for([&] { return !messenger.writable(self); }, 10000);
		told = false;
		w.set_sending(true);
		for (QLabel *l : w.findChildren<QLabel *>())
			told |= l->isVisible() && l->text().startsWith("Messenger takes no reply");
		w.set_sending(false);
		std::printf("the app reads it as %s; the window, sending on, %s\n",
		            messenger.writable(self) ? "taking a reply" : "taking no reply",
		            told ? "says it takes no reply" : "offers a box");
	}
	// Where the line goes: the self-chat, or the encrypted one its Continue
	// leads to, which has an id of its own (measured 2026-12-04).
	QString target = self;
	// **The self-chat's Continue, pressed** (HYDRA_SEND_CONTINUE=1; the
	// holder's word, 2026-12-04): the one button its notice offers, in the
	// account's own conversation. What follows is counted; a prompt it
	// raises is reported and never answered.
	if (qgetenv("HYDRA_SEND_CONTINUE") == "1") {
		std::printf("pressing Continue: %s\n", qPrintable(probe(host.view(), QStringLiteral(R"JS(
		  (function () {
		    var m = document.querySelector('[role="main"]');
		    var b = m && m.querySelector('[aria-label="Continue"]');
		    if (!b) return 'no Continue';
		    var r = b.getBoundingClientRect(), x = r.left + r.width / 2, y = r.top + r.height / 2;
		    var o = { bubbles: true, cancelable: true, clientX: x, clientY: y, button: 0, view: window };
		    b.dispatchEvent(new PointerEvent('pointerdown', o));
		    b.dispatchEvent(new MouseEvent('mousedown', o));
		    b.dispatchEvent(new PointerEvent('pointerup', o));
		    b.dispatchEvent(new MouseEvent('mouseup', o));
		    b.dispatchEvent(new MouseEvent('click', o));
		    return 'pressed';
		  })()
		)JS"))));
		spin(12000);
		host.command("scan");
		spin(3000);
		if (host.page_url().path().contains("/e2ee/") && !messenger_app::thread_of(host.page_url()).isEmpty())
			target = messenger_app::thread_of(host.page_url());
		wait_for([&] { return messenger.writable(target); }, 10000);
		std::printf("after Continue: %s, same id %s, the app reads it as %s\ncomposer:\n%s\n",
		            host.page_url().path().contains("/e2ee/") ? "e2ee address" : "plain address",
		            messenger_app::thread_of(host.page_url()) == self ? "yes" : "no",
		            messenger.writable(target) ? "taking a reply" : "taking no reply",
		            qPrintable(probe(host.view(), QString::fromUtf8(k_composer))));
		// Chosen in the window as a person would, from where the page is:
		// the window asks for the conversation's own (encrypted) address.
		w.show_thread(target);
		const bool at = wait_for([&] { return messenger_app::thread_of(host.page_url()) == target; }, 30000);
		spin(8000);
		std::printf("chosen in the window: %s, %s, the app reads it as %s\n",
		            at ? "on its address" : "NOT on its address",
		            host.page_url().path().contains("/e2ee/") ? "encrypted" : "plain",
		            messenger.writable(target) ? "taking a reply" : "taking no reply");
	}
	if (qgetenv("HYDRA_SEND_E2EE") == "1") {
		host.command("list");
		spin(8000);
		std::printf("list links: %s\n", qPrintable(probe(host.view(), QStringLiteral(
		  "(function () { var a = document.querySelectorAll('a[href*=\"/t/\"]'), e = 0;"
		  " for (var i = 0; i < a.length; ++i) e += /\\/e2ee\\//.test(a[i].getAttribute('href'));"
		  " return a.length + ' rows, ' + e + ' to an e2ee address'; })()"))));
		probe(host.view(), QStringLiteral("location.assign('/messages/e2ee/t/%1/'), 'ok'").arg(self));
		const bool e2ee = wait_for([&] { return host.page_url().path().contains("/e2ee/t/"); }, 30000);
		spin(10000);
		host.command("scan");
		spin(2000);
		std::printf("at the e2ee address: %s (%s)\ncomposer:\n%s\n", e2ee ? "yes" : "no",
		            messenger_app::thread_of(host.page_url()) == self ? "same id" : "other id",
		            qPrintable(probe(host.view(), QString::fromUtf8(k_composer))));
	}
	// **Another conversation, looked at only** (HYDRA_SEND_OTHER=1): the
	// newest with nothing unread, opened as a person choosing it does, its
	// composer counted. Nothing is sent there, ever.
	if (qgetenv("HYDRA_SEND_OTHER") == "1") {
		QString other;
		for (const site_thread &t : store.threads("messenger"))
			if (!t.unread && t.id != self) {
				other = t.id;
				break;
			}
		if (!other.isEmpty()) {
			host.command("list");
			spin(8000);
			w.show_thread(other);
			const bool at = wait_for([&] { return messenger_app::thread_of(host.page_url()) == other; }, 30000);
			spin(10000);
			std::printf("another conversation, nothing unread: %s, e2ee %s\ncomposer:\n%s\n",
			            at ? "opened" : "NOT opened",
			            host.page_url().path().contains("/e2ee/") ? "yes" : "no",
			            qPrintable(probe(host.view(), QString::fromUtf8(k_composer))));
			host.stop();
			return 0;
		}
	}
	// **How the real editor takes text** (HYDRA_SEND_PROBE=1), in the
	// conversation the line would go to and nowhere else: a word put in with
	// execCommand, the events the box saw, what it holds over two seconds,
	// then cleared. Nothing is pressed.
	if (qgetenv("HYDRA_SEND_PROBE") == "1" && target != self &&
	    messenger_app::thread_of(host.page_url()) == target) {
		probe(host.view(), QStringLiteral(R"JS(
		  (function () {
		    var box = document.querySelector('[role="textbox"][contenteditable="true"]');
		    var r = window.__hydraProbe = { events: {}, samples: [], ok: '' };
		    if (!box) { r.ok = 'no box'; return 'no box'; }
		    ['beforeinput', 'input', 'keydown', 'compositionstart', 'textInput'].forEach(function (k) {
		      box.addEventListener(k, function (e) {
		        var key = k + (e.inputType ? '/' + e.inputType : '') + (e.defaultPrevented ? '/prevented' : '');
		        r.events[key] = (r.events[key] || 0) + 1;
		      }, true);
		    });
		    box.focus();
		    r.focus = document.activeElement === box || box.contains(document.activeElement);
		    r.has_focus = document.hasFocus();
		    var sel = getSelection();
		    r.sel_in_box = sel.rangeCount > 0 && box.contains(sel.anchorNode);
		    var state = function () { var t = (box.innerText || '').trim(); return t === 'probe' ? 'the word' : (t ? 'other text' : 'empty'); };
		    var clear = function () { box.focus(); document.execCommand('selectAll'); document.execCommand('delete'); };
		    var ways = [
		      ['beforeinput', function () {
		        box.dispatchEvent(new InputEvent('beforeinput', { inputType: 'insertText', data: 'probe',
		                                                           bubbles: true, cancelable: true, composed: true }));
		      }],
		      ['paste', function () {
		        var dt = new DataTransfer();
		        dt.setData('text/plain', 'probe');
		        box.dispatchEvent(new ClipboardEvent('paste', { clipboardData: dt, bubbles: true, cancelable: true }));
		      }]
		    ];
		    var i = 0;
		    var next = function () {
		      if (i >= ways.length) return;
		      var w = ways[i++];
		      box.focus();
		      w[1]();
		      setTimeout(function () {
		        r.samples.push(w[0] + ': ' + state());
		        clear();
		        setTimeout(function () { r.samples.push(w[0] + ' cleared: ' + state()); next(); }, 400);
		      }, 400);
		    };
		    next();
		    return 'started';
		  })()
		)JS"));
		spin(9000);
		std::printf("editor probe: %s\n", qPrintable(probe(host.view(), QStringLiteral(
		  "JSON.stringify(window.__hydraProbe || {})"))));
	}
	const int before = int(store.lines("messenger", target).size());
	int out_before = 0;
	for (const site_line &l : store.lines("messenger", target))
		out_before += l.outgoing;
	if (target != self)
		spin(20000);
	std::printf("lines in it: %d (%d outgoing)\n", before, out_before);
	// **How the target's lines read** -- only in the chat the self-chat's
	// Continue led to, where every line is this driver's own or the page's:
	// a line holding the test words is printed as it is, anything else as a
	// shape.
	if (target != self) {
		auto shape = [](const QString &t) {
			QString o;
			for (const QChar c : t)
				o += c.isDigit() ? QLatin1Char('9') : c.isLetter() ? QLatin1Char('a') : c;
			return o.left(120);
		};
		for (const site_line &l : store.lines("messenger", target)) {
			const bool ours = l.text.contains("Hydra test reply");
			std::printf("  line: outgoing %s, sender \"%s\", text \"%s\"\n", l.outgoing ? "yes" : "no",
			            qPrintable(shape(l.sender)), qPrintable(ours ? l.text : shape(l.text)));
		}
		std::printf("the log as drawn:\n%s\n", qPrintable(probe(host.view(), QString::fromUtf8(k_log))));
	}
	if (!there) {
		host.stop();
		return 1;
	}
	if (!may_send) {
		std::printf("HYDRA_SEND_OK is not 1: sending nothing\n");
		host.stop();
		return 0;
	}

	int records = 0;
	QString last_why;
	QObject::connect(&messenger, &messenger_app::sent, &messenger,
	                 [&](const QString &, bool ok, const QString &why) {
		++records;
		last_why = ok ? QStringLiteral("ok") : why;
	});
	w.set_sending(true);
	spin(300);
	QPlainTextEdit *box = nullptr;
	for (QPlainTextEdit *e : w.findChildren<QPlainTextEdit *>())
		if (e->accessibleName() == "Reply")
			box = e;
	QPushButton *send = nullptr;
	for (QPushButton *b : w.findChildren<QPushButton *>())
		if (b->text() == "&Send")
			send = b;
	if (!box || !send || !send->isEnabled()) {
		std::printf("the window offers no reply box or Send\n");
		host.stop();
		return 1;
	}
	const QString text = QStringLiteral("Hydra test reply, sent from its Messenger window (%1)")
	                       .arg(QDateTime::currentDateTime().toString("yyyy-MM-dd hh:mm"));
	box->setPlainText(text);
	send->click();
	QLabel *status = nullptr;
	for (QLabel *l : w.findChildren<QLabel *>())
		if (l->text().startsWith("Sending"))
			status = l;
	const bool settled = wait_for([&] { return status && !status->text().startsWith("Sending"); },
	                              messenger_window::k_send_wait_ms + 10000);
	std::printf("the window says: %s (%s)\n", status ? qPrintable(status->text()) : "no status",
	            settled ? "settled" : "still waiting");
	std::printf("page's answer: %d record(s), last: %s\n", records, qPrintable(last_why));
	spin(5000);
	host.command("scan");
	spin(2000);
	int out_after = 0, matching = 0;
	auto bare = [](QString t) { return t.remove(QRegularExpression(QStringLiteral("\\s+"))); };
	for (const site_line &l : store.lines("messenger", target)) {
		out_after += l.outgoing;
		matching  += l.outgoing && bare(l.text) == bare(text);
	}
	for (int at : { 5, 15, 30 }) {
		std::printf("log, about %d s after:\n%s\n", at, qPrintable(probe(host.view(), QString::fromUtf8(k_log))));
		spin(at == 5 ? 10000 : 15000);
	}
	probe(host.view(), QStringLiteral("location.reload(), 'ok'"));
	spin(25000);
	host.command("scan");
	spin(3000);
	std::printf("log, after a reload:\n%s\n", qPrintable(probe(host.view(), QString::fromUtf8(k_log))));
	std::printf("lines now: %d (%d outgoing); lines with the test text: %d\n",
	            int(store.lines("messenger", target).size()), out_after, matching);
	std::printf("composer after:\n%s\n", qPrintable(probe(host.view(), QString::fromUtf8(k_composer))));
	host.stop();
	return 0;
}
