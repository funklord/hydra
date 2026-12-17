// **Guarded here, not only by the build system.** `hydra.pro` drops this file
// outside `android {}`, and until it also said so itself the file depended on a
// build file to be correct: anything reading the tree rather than the build --
// an indexer, a language server, a static analyser, `fmake` -- reached
// `<QJniEnvironment>` on a desktop and stopped. Measured, not imagined.
//
// `<QtGlobal>` first, and it is load-bearing: the compiler defines `__ANDROID__`
// but **`Q_OS_ANDROID` is Qt's**, so testing it before any Qt header is included
// is false everywhere -- including on Android, where it would empty this file in
// the one build that needs it.
#include <QtGlobal>
#ifdef Q_OS_ANDROID

#include "unsent_script.h"
#include "android_view.h"
#include "android_downloads.h"
#include "page_key.h"

#include <QPixmap>
#include "link_menu.h"
#include "network_rules.h"
#include "request_filter.h"
#include "permissions_shim.h"
#include "scheme_rules.h"
#include "user_agent.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QDialog>
#include <QFileDialog>
#include <QLabel>
#include <QJniEnvironment>
#include <QJniObject>
#include <QPermissions>
#include <QGuiApplication>
#include <QResizeEvent>
#include <QTimer>
#include <QSemaphore>
#include <functional>
#include <memory>

namespace {

const char *k_cls = "se/vibes/hydra/HydraWebView";

// The page global the shell's signals are delivered through: random per
// process, from the same stem the frame messages use (`page_key.h`).
QString signal_key() {
	return QStringLiteral("_") + page_key::stem() + QStringLiteral("sig");
}

// The page-side half of the bridge: the same `window.hydraChannel(cb)` the
// desktop's QWebChannel bootstrap provides, so every injected script runs
// unmodified on both engines.
//
// The desktop's proxies are asynchronous -- a call takes a trailing callback and
// the answer arrives later -- because QWebChannel talks over a transport.
// `hydraNative` is a synchronous Java call, so the callback is invoked inline.
// That difference is invisible to a script written against the desktop shape,
// which is the point: the scripts are the contract, not the transport.
const char *k_bridge_bootstrap = R"JS(
(function () {
  if (window.hydraChannel || !window.hydraNative) return;
  var objects = {};
  var listeners = {};
  try {
    Object.defineProperty(window, '__H_SIGKEY__', { value: function (n, s, a) {
      var l = listeners[n + '\n' + s] || [];
      for (var i = 0; i < l.length; i++) { try { l[i].apply(null, a); } catch (e) {} }
    } });
  } catch (e) {}
  var build = function (name) {
    var d;
    try { d = JSON.parse(window.hydraNative.describe(name)); } catch (e) { return null; }
    if (!d || !d.ok) return null;
    var proxy = {};
    d.value.methods.forEach(function (m) {
      proxy[m.name] = function () {
        var args = Array.prototype.slice.call(arguments);
        // A trailing function is the desktop's result callback, not an argument.
        var cb = (args.length > m.args && typeof args[args.length - 1] === 'function')
                   ? args.pop() : null;
        var out;
        try {
          out = JSON.parse(window.hydraNative.call(name, m.name, JSON.stringify(args)));
        } catch (e) { out = { ok: false }; }
        // A failed call calls nothing back, exactly as a dropped transport
        // message would: a script waiting on an answer waits, rather than
        // acting on a value the shell never produced.
        if (cb && out && out.ok) { try { cb(out.value); } catch (e) {} }
        return out && out.ok ? out.value : undefined;
      };
    });
    (d.value.signals || []).forEach(function (s) {
      proxy[s.name] = { connect: function (fn) {
        (listeners[name + '\n' + s.name] = listeners[name + '\n' + s.name] || []).push(fn);
      } };
    });
    return proxy;
  };
  window.hydraChannel = function (cb) {
    try { cb(objects); } catch (e) {}
  };
  window.hydraRegisterBridge = function (name) {
    var p = build(name);
    if (p) objects[name] = p;
  };
})();
)JS";


// **The document-start bundle: hydra's scripts with the bridge kept out of
// the page.** Android has no isolated world, so `addJavascriptInterface`
// puts `hydraNative` in the page's own globals, in every frame, a
// third-party one included -- and a `@JavascriptInterface` method cannot
// tell which frame called it. Measured 2026-10-25 through the WebView's
// DevTools: every page could see it, and any frame could call any bridge
// through it, one consent call writing a lasting rule that allows cookies
// for the tab's site.
//
// So where the WebView runs document-start scripts, every script hydra
// injects runs in this one evaluation per frame, before any of the page's:
// the bridge object is taken and deleted from `window` (it is configurable,
// and a reference taken first keeps working -- both measured on the phone),
// the channel is a local of this closure, and the scripts are handed it
// lexically. Nothing of it is left where a page could find it. The locals
// carry a `__h_` prefix so a script's own variables cannot shadow them.
const char *k_bundle_open = R"JS(
(function () {
  var __h_native = window.hydraNative;
  try { delete window.hydraNative; } catch (e) {}
  if (!__h_native) return;
  var __h_top = window.top === window;
  var __h_private = {};
  var __h_objects = {};
  // **Signals from the shell**, run in by `evaluateJavascript` under a name
  // made at random per process: nothing a page can read names this browser,
  // and the listeners themselves stay in this closure.
  var __h_listeners = {};
  try {
    Object.defineProperty(window, '__H_SIGKEY__', { value: function (n, s, a) {
      var l = __h_listeners[n + '\n' + s] || [];
      for (var i = 0; i < l.length; i++) { try { l[i].apply(null, a); } catch (e) {} }
    } });
  } catch (e) {}
  var hydraChannel = function (cb) {
    try { cb(__h_objects); } catch (e) {}
  };
  var hydraRegisterBridge = function (name) {
    var d;
    try { d = JSON.parse(__h_native.describe(name)); } catch (e) { return; }
    if (!d || !d.ok) return;
    var proxy = {};
    d.value.methods.forEach(function (m) {
      proxy[m.name] = function () {
        var args = Array.prototype.slice.call(arguments);
        // A trailing function is the desktop's result callback, not an argument.
        var cb = (args.length > m.args && typeof args[args.length - 1] === 'function')
                   ? args.pop() : null;
        var out;
        try {
          out = JSON.parse(__h_native.call(name, m.name, JSON.stringify(args)));
        } catch (e) { out = { ok: false }; }
        if (cb && out && out.ok) { try { cb(out.value); } catch (e) {} }
        return out && out.ok ? out.value : undefined;
      };
    });
    (d.value.signals || []).forEach(function (s) {
      proxy[s.name] = { connect: function (fn) {
        (__h_listeners[name + '\n' + s.name] = __h_listeners[name + '\n' + s.name] || []).push(fn);
      } };
    });
    __h_objects[name] = proxy;
  };
  /*BUNDLE*/
})();
)JS";

// What tells the shell a page is playing, so the media notification can
// follow it. The Java side injected this late, through the global; in the
// bundle it uses the captured bridge. Listeners on the capture phase,
// because media events do not bubble.
const char *k_bundle_media = R"JS(
(function () {
    if (!__h_top) return;
    var s = function () {
      try {
        var m = document.querySelectorAll('video,audio'), a = false;
        for (var i = 0; i < m.length; i++) {
          var e = m[i];
          if (!e.paused && !e.ended && !e.muted && e.readyState > 2) a = true;
        }
        __h_native.mediaState(a);
      } catch (x) {}
    };
    ['playing', 'pause', 'ended', 'emptied', 'volumechange'].forEach(function (n) {
      document.addEventListener(n, s, true);
    });
    s(); setTimeout(s, 700); setTimeout(s, 3000);
  })();
)JS";


// A script written for the desktop's isolated world, made to run in the
// bundle: its window globals become locals of the closure. `hydraChannel`
// and `hydraRegisterBridge` are the bundle's; every `__hydra` guard and
// handle goes into a private object, so separately written scripts still
// find each other there and nowhere a page can look.
QString bundled(const QString &source) {
	QString s = source;
	s.replace(QLatin1String("window.hydraChannel"), QLatin1String("hydraChannel"));
	s.replace(QLatin1String("window.hydraRegisterBridge"),
	          QLatin1String("hydraRegisterBridge"));
	s.replace(QLatin1String("window.__hydra"), QLatin1String("__h_private.__hydra"));
	return s;
}

// A Java string as a QString, a null one as empty.
QString java_string(JNIEnv *env, jstring j) {
	if (!j)
		return QString();
	const char *utf = env->GetStringUTFChars(j, nullptr);
	const QString s = QString::fromUtf8(utf);
	env->ReleaseStringUTFChars(j, utf);
	return s;
}

// One id per view, so the Java side can keep more than one WebView and the C++
// side never holds a Java reference across threads.
qint64 next_id() {
	static qint64 n = 0;
	return ++n;
}

}  // namespace

// Called from Java when a load starts. Static, because JNI has nowhere to put a
// `this`, so the id is the handle back to the view that asked.
extern "C" JNIEXPORT void JNICALL
Java_se_vibes_hydra_HydraWebView_onUrlChanged(JNIEnv *env, jclass,
                                                            jlong id, jstring url) {
	const char *utf = env->GetStringUTFChars(url, nullptr);
	const QString s = QString::fromUtf8(utf);
	env->ReleaseStringUTFChars(url, utf);
	android_view::report_url(id, s);
}

extern "C" JNIEXPORT void JNICALL
Java_se_vibes_hydra_HydraWebView_onNavState(JNIEnv *, jclass, jlong id,
                                             jboolean back, jboolean forward) {
	android_view::report_nav_state(id, back == JNI_TRUE, forward == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_se_vibes_hydra_HydraWebView_onRenderGone(JNIEnv *, jclass, jlong id,
                                               jboolean crashed) {
	android_view::report_render_gone(id, crashed == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_se_vibes_hydra_HydraWebView_onFullscreen(JNIEnv *, jclass, jlong id,
                                               jboolean on) {
	android_view::report_fullscreen(id, on == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_se_vibes_hydra_HydraWebView_onProbeResult(JNIEnv *env, jclass, jlong id,
                                               jint token, jstring json) {
	const char *utf = json ? env->GetStringUTFChars(json, nullptr) : nullptr;
	const QString s = QString::fromUtf8(utf ? utf : "");
	if (utf)
		env->ReleaseStringUTFChars(json, utf);
	android_view::report_probe(id, int(token), s);
}

extern "C" JNIEXPORT void JNICALL
Java_se_vibes_hydra_HydraWebView_onConsole(JNIEnv *env, jclass, jlong id, jstring text) {
	const char *utf = text ? env->GetStringUTFChars(text, nullptr) : nullptr;
	const QString s = QString::fromUtf8(utf ? utf : "");
	if (utf)
		env->ReleaseStringUTFChars(text, utf);
	android_view::report_console(id, s);
}

// What a long press on this link or image offers, as `link_menu::encode`
// writes it. Pure, so it is answered here on Android's UI thread: Java has
// to know before returning from the press whether to take it from the page.
extern "C" JNIEXPORT jstring JNICALL
Java_se_vibes_hydra_HydraWebView_linkMenu(JNIEnv *env, jclass, jstring link,
                                          jstring image) {
	const QString spec = link_menu::encode(
	  link_menu::entries(QUrl(java_string(env, link)), QUrl(java_string(env, image))));
	return env->NewStringUTF(spec.toUtf8().constData());
}

extern "C" JNIEXPORT void JNICALL
Java_se_vibes_hydra_HydraWebView_onNewWindow(JNIEnv *env, jclass, jlong id,
                                             jstring url, jboolean user, jlong held) {
	android_view::report_new_window(id, java_string(env, url), user, held);
}

extern "C" JNIEXPORT void JNICALL
Java_se_vibes_hydra_HydraWebView_onCertificateRejected(JNIEnv *env, jclass, jlong id,
                                                       jstring url, jstring reason) {
	android_view::report_certificate_rejected(id, java_string(env, url),
	                                          java_string(env, reason));
}

extern "C" JNIEXPORT void JNICALL
Java_se_vibes_hydra_HydraWebView_onCloseRequested(JNIEnv *, jclass, jlong id) {
	android_view::report_close_requested(id);
}

extern "C" JNIEXPORT void JNICALL
Java_se_vibes_hydra_HydraWebView_onLinkMenu(JNIEnv *env, jclass, jlong id,
                                            jstring action, jstring value) {
	android_view::report_link_menu(id, java_string(env, action),
	                               java_string(env, value));
}

extern "C" JNIEXPORT void JNICALL
Java_se_vibes_hydra_HydraWebView_onDownload(JNIEnv *env, jclass, jlong id, jstring url,
                                            jstring cookie, jstring user_agent,
                                            jstring referer, jstring file_name) {
	android_view::report_download(id, java_string(env, url), java_string(env, cookie),
	                              java_string(env, user_agent),
	                              java_string(env, referer),
	                              java_string(env, file_name));
}

extern "C" JNIEXPORT void JNICALL
Java_se_vibes_hydra_HydraWebView_onPageSaved(JNIEnv *env, jclass, jlong id, jstring path) {
	android_view::report_saved(id, java_string(env, path));
}

extern "C" JNIEXPORT void JNICALL
Java_se_vibes_hydra_HydraWebView_onPrintFinished(JNIEnv *, jclass, jlong id, jboolean ok) {
	android_view::report_print(id, ok == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_se_vibes_hydra_HydraWebView_onFindResult(JNIEnv *, jclass, jlong id,
                                               jint matches, jint active) {
	android_view::report_find(id, int(matches), int(active));
}

extern "C" JNIEXPORT void JNICALL
Java_se_vibes_hydra_HydraWebView_onLoadProgress(JNIEnv *, jclass, jlong id,
                                                 jint percent) {
	android_view::report_progress(id, int(percent));
}

extern "C" JNIEXPORT void JNICALL
Java_se_vibes_hydra_HydraWebView_onLoadFinished(JNIEnv *, jclass, jlong id,
                                                 jboolean ok) {
	android_view::report_load_finished(id, ok == JNI_TRUE);
}

extern "C" JNIEXPORT void JNICALL
Java_se_vibes_hydra_HydraWebView_onTitleChanged(JNIEnv *env, jclass, jlong id,
                                                 jstring title) {
	const char *utf = env->GetStringUTFChars(title, nullptr);
	const QString s = QString::fromUtf8(utf);
	env->ReleaseStringUTFChars(title, utf);
	android_view::report_title(id, s);
}

// Called from Java on the WebView's network thread, once per request. Returning
// true makes the Java side answer with an empty response, which is how a
// WebView blocks: there is no "cancel this request" to call.
extern "C" JNIEXPORT jboolean JNICALL
Java_se_vibes_hydra_HydraWebView_shouldBlock(JNIEnv *env, jclass,
                                                           jstring url, jstring accept,
                                                           jstring page_url) {
	const auto pull = [env](jstring s) {
		if (!s)
			return QString();
		const char *utf = env->GetStringUTFChars(s, nullptr);
		const QString out = QString::fromUtf8(utf);
		env->ReleaseStringUTFChars(s, utf);
		return out;
	};
	return android_view::should_block(pull(url), pull(accept), pull(page_url))
	           ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_se_vibes_hydra_HydraWebView_allowThirdPartyCookies(JNIEnv *env, jclass,
                                                                      jstring page_url) {
	QString host;
	if (page_url) {
		const char *utf = env->GetStringUTFChars(page_url, nullptr);
		host = QString::fromUtf8(utf);
		env->ReleaseStringUTFChars(page_url, utf);
	}
	return android_view::allow_third_party_cookies(host) ? JNI_TRUE : JNI_FALSE;
}


namespace {

// Runs `fn` on the Qt thread and waits for its answer -- **but not for ever, and
// the old comment here claimed a safety that does not hold.**
//
// It said: "No deadlock: the Qt thread never blocks waiting on a binder thread."
// Two things were wrong with that. Some of these calls arrive on Android's *UI*
// thread rather than a binder thread, and the Qt thread does block on the UI
// thread -- inside ordinary repainting, where `QOpenGLContext::makeCurrent`
// waits for a surface the UI thread services. A navigation landing while Qt was
// mid-flush left each waiting for the other, and ten seconds later Android put
// up "Hydra isn't responding". The ANR trace showed both halves.
//
// So: posted, then waited on with a deadline. A caller that times out gets its
// own safe default rather than the browser's input queue. The result is held by
// `shared_ptr` because the lambda may still run after the wait gives up, and it
// must not write into a stack frame that has gone.
//
// **A deadline is a mitigation, not a fix.** The fix is not to ask, which is
// what `takeExternalUrl` now does -- see `claims_external_url`. This exists for
// the questions that genuinely need the Qt thread's state.
bool on_qt_thread(std::function<QString()> fn, QString *out, int ms = 2000) {
	auto done = std::make_shared<QSemaphore>();
	auto res  = std::make_shared<QString>();
	QMetaObject::invokeMethod(
	  qApp, [fn, done, res] { *res = fn(); done->release(); },
	  Qt::QueuedConnection);
	if (!done->tryAcquire(1, ms))
		return false;
	if (out)
		*out = *res;
	return true;
}

// A QString as a javascript string literal, quoted and escaped by the JSON
// writer rather than by hand: these names come from the shell, but building
// javascript by concatenation is how the next one gets in.
QString js_literal(const QString &s) {
	const QByteArray j = QJsonDocument(QJsonArray{s}).toJson(QJsonDocument::Compact);
	return QString::fromUtf8(j.mid(1, j.size() - 2));   // drop the [ ]
}

QString from_java(JNIEnv *env, jstring s) {
	if (!s)
		return QString();
	const char *utf = env->GetStringUTFChars(s, nullptr);
	const QString out = QString::fromUtf8(utf);
	env->ReleaseStringUTFChars(s, utf);
	return out;
}

}  // namespace

extern "C" JNIEXPORT jstring JNICALL
Java_se_vibes_hydra_HydraWebView_bridgeDescribe(JNIEnv *env, jclass,
                                                              jlong id, jstring name) {
	const QString n = from_java(env, name);
	QString r;
	// An empty description on timeout, which is what a bridge that does not
	// exist already returns -- so the page sees "no such bridge" rather than
	// hanging on a promise nothing will resolve.
	on_qt_thread([id, n] { return android_view::describe_bridge(id, n); }, &r);
	return env->NewStringUTF(r.toUtf8().constData());
}

// The same, with the redirect: see `android_view::request_verdict`.
extern "C" JNIEXPORT jstring JNICALL
Java_se_vibes_hydra_HydraWebView_requestVerdict(JNIEnv *env, jclass, jstring url,
                                                jstring accept, jstring page_url,
                                                jstring method) {
	const QString v = android_view::request_verdict(from_java(env, url),
	                                                from_java(env, accept),
	                                                from_java(env, page_url),
	                                                from_java(env, method));
	return env->NewStringUTF(v.toUtf8().constData());
}

// A navigation's clean address: see `android_view::clean_url`.
extern "C" JNIEXPORT jstring JNICALL
Java_se_vibes_hydra_HydraWebView_cleanUrl(JNIEnv *env, jclass, jstring url) {
	const QString v = android_view::clean_url(from_java(env, url));
	return env->NewStringUTF(v.toUtf8().constData());
}

// A redirect resource's type and bytes, for Java to answer a request with.
extern "C" JNIEXPORT jstring JNICALL
Java_se_vibes_hydra_HydraWebView_resourceMime(JNIEnv *env, jclass, jstring name) {
	redirect_resources::resource r;
	if (!redirect_resources::find(from_java(env, name), &r))
		return env->NewStringUTF("");
	return env->NewStringUTF(r.mime.constData());
}

extern "C" JNIEXPORT jbyteArray JNICALL
Java_se_vibes_hydra_HydraWebView_resourceBody(JNIEnv *env, jclass, jstring name) {
	redirect_resources::resource r;
	redirect_resources::find(from_java(env, name), &r);
	jbyteArray out = env->NewByteArray(jsize(r.body.size()));
	if (out && !r.body.isEmpty())
		env->SetByteArrayRegion(out, 0, jsize(r.body.size()),
		                        reinterpret_cast<const jbyte *>(r.body.constData()));
	return out;
}

extern "C" JNIEXPORT jstring JNICALL
Java_se_vibes_hydra_HydraWebView_bridgeCall(JNIEnv *env, jclass, jlong id,
                                                          jstring name, jstring method,
                                                          jstring args) {
	const QString n = from_java(env, name), m = from_java(env, method),
	              a = from_java(env, args);
	QString r;
	on_qt_thread([id, n, m, a] { return android_view::call_bridge(id, n, m, a); }, &r);
	return env->NewStringUTF(r.toUtf8().constData());
}

// Called from Java on the UI thread, before every navigation the WebView is
// about to make. True means the shell took it.
// Called from Java on the UI thread when a page's file input is used. Posted
// rather than waited on: the picker Qt is about to show needs that same UI
// thread, so blocking here would deadlock the two against each other.
// Queued, exactly like `requestCapture` and for the same reason: answering may
// put a dialog on the screen, and this arrives on Android's UI thread.
extern "C" JNIEXPORT void JNICALL
Java_se_vibes_hydra_HydraWebView_requestGeolocation(JNIEnv *env, jclass, jlong id,
                                                                  jstring origin,
                                                                  jlong token) {
	const QString o = from_java(env, origin);
	const qint64 vid = id, tok = token;
	QMetaObject::invokeMethod(qApp, [vid, o, tok] {
		android_view::request_geolocation(vid, o, tok);
	}, Qt::QueuedConnection);
}

// Queued for the same reason as the two above, and one more: answering runs a
// modal dialog on the Qt thread. Blocking Android's UI thread on that would
// deadlock the pair the moment the dialog wanted anything from it.
extern "C" JNIEXPORT void JNICALL
Java_se_vibes_hydra_HydraWebView_requestHttpAuth(JNIEnv *env, jclass, jlong id,
                                                  jstring host, jstring realm,
                                                  jboolean secure, jlong token) {
	const QString h = from_java(env, host), r = from_java(env, realm);
	const qint64 vid = id, tok = token;
	const bool enc = secure == JNI_TRUE;
	QMetaObject::invokeMethod(qApp, [vid, h, r, enc, tok] {
		android_view::request_http_auth(vid, h, r, enc, tok);
	}, Qt::QueuedConnection);
}

extern "C" JNIEXPORT void JNICALL
Java_se_vibes_hydra_HydraWebView_chooseFile(JNIEnv *env, jclass, jlong id,
                                                          jboolean multiple,
                                                          jstring accept) {
	const QString a = from_java(env, accept);
	const bool many = multiple == JNI_TRUE;
	QMetaObject::invokeMethod(
	  qApp, [id, many, a] { android_view::choose_file(id, many, a); },
	  Qt::QueuedConnection);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_se_vibes_hydra_HydraWebView_takeExternalUrl(JNIEnv *env, jclass,
                                                               jstring url) {
	const QString u = from_java(env, url);
	// **Answered here, acted on there.** This used to hop to the Qt thread and
	// wait, on the UI thread, which is half of a deadlock -- see the note on
	// `claims_external_url`. The decision reads only the url, so it needs no
	// hop; the handler does, and is posted.
	if (!android_view::claims_external_url(u))
		return JNI_FALSE;
	QMetaObject::invokeMethod(
	  qApp, [u] { android_view::hand_to_external(u); }, Qt::QueuedConnection);
	return JNI_TRUE;
}

// Asked on Android's UI thread, once per main-frame navigation. The answer has
// to come from the Qt thread because the decider reads the tab tree and may
// queue a sub-tab, so it goes through `on_qt_thread` like the external-url
// question above it.
extern "C" JNIEXPORT jboolean JNICALL
Java_se_vibes_hydra_HydraWebView_allowNavigation(JNIEnv *env, jclass, jlong id,
                                                  jstring url, jboolean gesture) {
	const QString u = from_java(env, url);
	const bool user = gesture == JNI_TRUE;
	QString r;
	// **Allowed if the answer does not arrive**, which is the same default the
	// decider itself documents for a view with nobody listening: a refusal
	// nobody asked for is a browser that will not browse. This one still has to
	// ask -- the decision reads the tab tree and may queue a sub-tab -- so it
	// gets the deadline rather than the split.
	if (!on_qt_thread([id, u, user] {
		    return android_view::allow_navigation(id, u, user)
		               ? QStringLiteral("1")
		               : QString();
	    }, &r))
		return JNI_TRUE;
	return r.isEmpty() ? JNI_FALSE : JNI_TRUE;
}

// **Queued, not blocking, unlike every other entry point here.** Answering may
// put an Android permission dialog in front of the user, and `on_qt_thread`
// holds the calling binder thread until its answer arrives -- which for a
// dialog is until somebody taps it. The Java side was written to be answered
// later for exactly this reason, so nothing waits.
extern "C" JNIEXPORT void JNICALL
Java_se_vibes_hydra_HydraWebView_requestCapture(JNIEnv *env, jclass, jlong id,
                                                 jstring origin, jboolean video,
                                                 jboolean audio, jlong token) {
	const QString o     = from_java(env, origin);
	const bool    wantv = video == JNI_TRUE;
	const bool    wanta = audio == JNI_TRUE;
	const qint64  vid = id, tok = token;
	QMetaObject::invokeMethod(qApp, [vid, o, wantv, wanta, tok] {
		android_view::request_capture(vid, o, wantv, wanta, tok);
	}, Qt::QueuedConnection);
}

// The user agent, corrected by the same function the desktop uses.
//
// **No thread hop, and that is not an oversight.** `user_agent::corrected` is a
// pure function of the string it is given -- it touches no view, no shell and no
// Qt object -- so it can answer on whatever thread Java asks from. Every other
// entry point here either posts or waits with a deadline; this one needs
// neither, which is the cheapest kind of correct.
extern "C" JNIEXPORT jstring JNICALL
Java_se_vibes_hydra_HydraWebView_correctedUserAgent(JNIEnv *env, jclass,
                                                                  jstring offered) {
	const QString in = from_java(env, offered);
	if (in.isEmpty())
		return env->NewStringUTF("");
	return env->NewStringUTF(user_agent::engine_corrected(in).toUtf8().constData());
}

// The full version the corrected string claims, for the WebView's client-hint
// metadata to agree with it. Pure, like the correction beside it.
extern "C" JNIEXPORT jstring JNICALL
Java_se_vibes_hydra_HydraWebView_claimedFullVersion(JNIEnv *env, jclass,
                                                                jstring offered) {
	const QString full = user_agent::engine_full_version(from_java(env, offered));
	return env->NewStringUTF(full.toUtf8().constData());
}

// The desktop form of the string, for "request desktop site". Pure, like the
// correction beside it, so it needs no thread hop either.
extern "C" JNIEXPORT jstring JNICALL
Java_se_vibes_hydra_HydraWebView_desktopUserAgent(JNIEnv *env, jclass,
                                                                jstring mobile) {
	const QString in = from_java(env, mobile);
	if (in.isEmpty())
		return env->NewStringUTF("");
	return env->NewStringUTF(user_agent::desktop_form(in).toUtf8().constData());
}

extern "C" JNIEXPORT jstring JNICALL
Java_se_vibes_hydra_HydraWebView_injectedScripts(JNIEnv *env, jclass,
                                                               jlong id) {
	QString r;
	// Empty on timeout, which reads as "this view injects nothing" -- the same
	// answer a view with no scripts gives, and the safe one: a page that gets no
	// bridge script fails to find it, rather than the browser failing to draw.
	on_qt_thread([id] { return android_view::injected_scripts(id); }, &r);
	return env->NewStringUTF(r.toUtf8().constData());
}

std::function<void(const QUrl &)> android_view::s_external;

void android_view::set_external_handler(std::function<void(const QUrl &)> fn) {
	s_external = std::move(fn);
}

bool android_view::claims_external_url(const QString &url) {
	const QUrl u(url);
	if (u.isEmpty() || renders_as_page(u))
		return false;
	// Nothing to hand it to; let the WebView fail visibly rather than claim a
	// url and drop it.
	return s_external != nullptr;
}

void android_view::hand_to_external(const QString &url) {
	// Asked again rather than trusted: this runs later than the decision, on
	// another thread, and the handler could in principle have gone. Cheap, and
	// the alternative is calling through a null std::function.
	if (s_external && claims_external_url(url))
		s_external(QUrl(url));
}

bool android_view::allow_navigation(qint64 id, const QString &url,
                                     bool user_initiated) {
	android_view *v = s_views.value(id, nullptr);
	// **Allowed when nobody is listening**, in both senses: a view that has
	// gone away between the question being asked and reaching here, and a view
	// whose shell never set a decider. Refusing either would turn a missing
	// answer into a browser that will not browse.
	if (!v || !v->m_navigation_decider)
		return true;
	// Always the main frame: the Java side asks about nothing else, because a
	// subframe navigating itself is not the page going anywhere.
	return v->m_navigation_decider(QUrl(url), true, user_initiated);
}

void android_view::request_capture(qint64 id, const QString &origin,
                                    bool video, bool audio, qint64 token) {
	// One place that answers, however the question ends. Every early return
	// below goes through it, because a `PermissionRequest` that is never
	// answered leaves the page's promise pending for ever -- which looks to a
	// user exactly like a camera that is slow to start.
	// Behind the same switch the desktop's permission handler uses, and for the
	// same reason it gives: without it "we refused" and "we granted and the
	// engine could not deliver" look identical from the page's side. Off by
	// default because the origin is in the message, and logcat is not a private
	// place to put the address of every page that asks for a camera.
	const bool debug = qEnvironmentVariableIsSet("HYDRA_PERM_DEBUG");
	auto answer = [token, debug](bool granted) {
		if (debug)
			qWarning("capture: token %lld -> %s", (long long)token,
			          granted ? "granted" : "denied");
		QJniObject::callStaticMethod<void>(k_cls, "onCaptureDecision", "(JZ)V",
		                                    jlong(token), jboolean(granted));
	};
	if (debug)
		qWarning("capture: asked for %s%s by %s", video ? "video " : "",
		          audio ? "audio" : "", qPrintable(origin));

	android_view *v = s_views.value(id, nullptr);
	// **Refused when nobody is listening, which is the opposite of
	// `allow_navigation` above and deliberately so.** A missing navigation
	// decider must not stop the browser browsing; a missing permission decider
	// must not hand a page the camera. The safe direction is not a property of
	// the pattern, it is a property of what is being asked for.
	if (!v || !v->m_decider) {
		if (debug)
			qWarning("capture: no view (%d) or no decider (%d)", v == nullptr,
			          v && !v->m_decider);
		answer(false);
		return;
	}

	const QUrl o(origin);
	const permission_decider decider = v->m_decider;
	// Copied out with the decider, and for the same reason: the answer may
	// arrive after a dialog, by which time the view could be gone.
	const capability_note note = v->m_capability_note;

	// The operating system is a separate question from the site policy, with a
	// separate answer, and it is asked second. A user who denied this
	// application the camera has said something no per-site rule may override
	// -- but there is no point spending that dialog on a site the shield was
	// going to refuse anyway.
	//
	// Asked one after the other rather than together: each is a dialog, and two
	// at once is a stack of them in front of somebody trying to join a call.
	std::function<void()> os_stage = [answer, video, audio, note, o] {
		// **The operating system's answer, written down where a person can read
		// it.** The shield's answer is already recorded; without this one a
		// report cannot separate "Android refused" from "everything allowed and
		// the page is still saying it has no camera", which are different faults
		// with different owners.
		auto say = [note, o](policy::feature f, bool ok) {
			if (note)
				note(o, f, ok ? QStringLiteral("the system granted it")
				               : QStringLiteral("the system refused it"));
		};
		auto then_audio = [answer, audio, say](bool ok) {
			if (!ok)     { answer(false); return; }
			if (!audio)  { answer(true);  return; }
			qApp->requestPermission(QMicrophonePermission{}, qApp,
			                         [answer, say](const QPermission &p) {
				const bool got = p.status() == Qt::PermissionStatus::Granted;
				say(policy::feature::microphone, got);
				answer(got);
			});
		};
		if (!video) {
			then_audio(true);
			return;
		}
		qApp->requestPermission(QCameraPermission{}, qApp,
		                         [then_audio, say](const QPermission &p) {
			const bool got = p.status() == Qt::PermissionStatus::Granted;
			say(policy::feature::camera, got);
			then_audio(got);
		});
	};

	// **The policy stage is a chain now, not two `if`s.** It read
	// `if (video && !decider(o, camera))`, which was only possible while the
	// decider answered from a table; it can now put a dialog on the screen, and
	// a question that has to wait for a person cannot be asked inside a
	// condition.
	//
	// A call wanting both, on a site never asked about, can therefore cost four
	// prompts in a row: camera and microphone from the shield, then the same
	// two from Android. Only the first time -- Android remembers its own
	// answers, and the shield's prompt offers to. Worth it in exchange for the
	// two questions staying separate answers, which is what lets somebody grant
	// a meeting a microphone and not a camera.
	auto policy_audio = [decider, o, audio, answer, os_stage](bool ok) {
		if (!ok) { answer(false); return; }
		if (!audio) { os_stage(); return; }
		decider(o, policy::feature::microphone,
		         [answer, os_stage](bool granted) {
			if (!granted) { answer(false); return; }
			os_stage();
		});
	};
	if (!video) {
		policy_audio(true);
		return;
	}
	decider(o, policy::feature::camera, policy_audio);
}

void android_view::request_http_auth(qint64 id, const QString &host,
                                      const QString &realm, bool secure,
                                      qint64 token) {
	// One place that answers, however this ends -- the same rule geolocation
	// keeps below. A parked `HttpAuthHandler` holds the load behind it, so a
	// path that returns without answering is not a refusal: it is a page that
	// waits for ever.
	auto answer = [token](const QString &user, const QString &password) {
		QJniObject::callStaticMethod<void>(
		  k_cls, "onHttpAuthDecision", "(JLjava/lang/String;Ljava/lang/String;)V",
		  jlong(token), QJniObject::fromString(user).object<jstring>(),
		  QJniObject::fromString(password).object<jstring>());
	};

	android_view *v = s_views.value(id, nullptr);
	if (!v || !v->m_authenticator) {
		// Declining is what happened before this existed, so a view with no
		// authenticator is no worse off -- and it is the safe direction.
		answer(QString(), QString());
		return;
	}

	// The scheme carries the one thing the dialog needs beyond the host: it
	// warns when credentials would travel in the clear, and `secure` is
	// answered conservatively on the Java side.
	QUrl url;
	url.setScheme(secure ? QStringLiteral("https") : QStringLiteral("http"));
	url.setHost(host);

	QString user, password;
	if (!v->m_authenticator(url, realm, &user, &password) || user.isEmpty()) {
		// **An empty username is a decline, not an attempt.** Sending one is a
		// real and wrong login, which on some servers counts against a
		// lockout, and the Java side reads it as cancel for that reason.
		answer(QString(), QString());
		return;
	}
	answer(user, password);
}

void android_view::request_geolocation(qint64 id, const QString &origin,
                                        qint64 token) {
	const bool debug = qEnvironmentVariableIsSet("HYDRA_PERM_DEBUG");
	// One place that answers, however this ends. A geolocation callback that is
	// never invoked is not a refusal: the page waits, and its error handler
	// eventually reports a denial it was never actually given -- which is the
	// state this whole path was in before it existed.
	auto answer = [token, debug](bool granted) {
		if (debug)
			qWarning("geolocation: token %lld -> %s", (long long)token,
			          granted ? "granted" : "denied");
		QJniObject::callStaticMethod<void>(k_cls, "onGeolocationDecision", "(JZ)V",
		                                    jlong(token), jboolean(granted));
	};

	android_view *v = s_views.value(id, nullptr);
	// Refused when nobody is listening, as with capture and for the same reason:
	// a missing decider must not hand a page somebody's whereabouts.
	if (!v || !v->m_decider) {
		answer(false);
		return;
	}

	const QUrl o(origin);
	const capability_note note = v->m_capability_note;
	// The shield first, then Android. Asking the operating system for a
	// permission the shield was going to refuse spends a dialog on nothing.
	v->m_decider(o, policy::feature::geolocation,
	              [answer, debug, note, o](bool granted) {
		if (!granted) {
			answer(false);
			return;
		}
		// **Precise or nothing is not the ask.** `QLocationPermission` defaults
		// to approximate accuracy, and that is the right default for a browser:
		// a page wanting a city does not need a doorstep, and Android lets the
		// person downgrade a precise request anyway. A page that needs better
		// will say so, and this is the layer that would have to grow an option
		// for it rather than the one that assumes.
		qApp->requestPermission(QLocationPermission{}, qApp,
		                         [answer, debug, note, o](const QPermission &p) {
			const bool ok = p.status() == Qt::PermissionStatus::Granted;
			if (debug)
				qWarning("geolocation: the OS %s", ok ? "granted" : "refused");
			if (note)
				note(o, policy::feature::geolocation,
				      ok ? QStringLiteral("the system granted it")
				         : QStringLiteral("the system refused it"));
			answer(ok);
		});
	});
}

void android_view::choose_file(qint64 id, bool multiple, const QString &accept) {
	QStringList picked;
	{
		QFileDialog dialog(nullptr);
		dialog.setFileMode(multiple ? QFileDialog::ExistingFiles
		                             : QFileDialog::ExistingFile);
		dialog.setAcceptMode(QFileDialog::AcceptOpen);
		// `accept` is what the page put in its input: a comma-separated mix of
		// mime types and extensions. Only the mime types are passed on -- Qt's
		// Android dialog turns those into the picker's own filter -- and a list
		// with none is left unfiltered rather than filtered by a guess.
		QStringList mimes;
		for (const QString &one : accept.split(',', Qt::SkipEmptyParts)) {
			const QString t = one.trimmed();
			if (t.contains('/'))
				mimes << t;
		}
		if (!mimes.isEmpty())
			dialog.setMimeTypeFilters(mimes);
		if (dialog.exec() == QDialog::Accepted)
			picked = dialog.selectedFiles();
	}

	// Always answered, cancel included. An unanswered chooser callback is not a
	// no-op: the WebView keeps it, and every later file input on every later page
	// silently does nothing.
	QJniObject::callStaticMethod<void>(
	  k_cls, "deliverFiles", "(JLjava/lang/String;)V", jlong(id),
	  QJniObject::fromString(picked.join('\n')).object<jstring>());
}

QString android_view::describe_bridge(qint64 id, const QString &name) {
	android_view *v = s_views.value(id);
	return v ? v->m_bridges.describe(name)
	         : QStringLiteral(R"({"ok":false,"error":"no such view"})");
}

QString android_view::call_bridge(qint64 id, const QString &name, const QString &method,
                                   const QString &args_json) {
	android_view *v = s_views.value(id);
	return v ? v->m_bridges.invoke(name, method, args_json)
	         : QStringLiteral(R"({"ok":false,"error":"no such view"})");
}

namespace {

// The Permissions API, answered honestly, because Android's WebView will not
// answer it at all.
//
// **`navigator.permissions.query({name:"camera"})` is how a conferencing site
// decides whether to bother.** Teams asks it, gets something other than
// `granted`, and never calls `getUserMedia` -- so nothing reaches this
// browser's permission handler, the camera is never opened, and the message it
// shows names the mechanism exactly: *"To give access, select the site
// information icon in your browser's address bar and turn on your mic."* That
// icon is the browser's own permission state, and in a WebView it is not wired
// to anything.
//
// Every other layer was measured working first: `enumerateDevices` reports
// devices before and after a grant, the shield allows, Android grants, and a
// page that simply calls `getUserMedia` gets two tracks. The only broken link
// was the one a polite page checks before asking.
//
// **This reports what would actually happen, which is why it is a shim and not
// a lie.** Three states, combined from the two gates that really decide:
//
//   * the shield says block            -> "denied"
//   * the shield says ask              -> "prompt"
//   * the shield allows, OS granted    -> "granted"
//   * the shield allows, OS has not    -> "prompt", because asking raises
//                                          Android's dialog and might be refused
//
// Built per navigation rather than registered once, because the shield's answer
// is per site and a script injected at view creation would carry the answer for
// whatever page happened to be open first.
QString build_permissions_shim(android_view *v, const QUrl &origin) {
	if (!v || !v->peek() || origin.isEmpty())
		return QString();

	auto state_for = [&](policy::feature f, Qt::PermissionStatus os) {
		const policy::setting s = v->peek()(origin, f);
		if (s == policy::setting::block)
			return QStringLiteral("denied");
		if (s != policy::setting::allow)
			return QStringLiteral("prompt");
		return os == Qt::PermissionStatus::Granted ? QStringLiteral("granted")
		                                            : QStringLiteral("prompt");
	};
	// **Both halves of the answer, on request.** The shim reported `granted`
	// for the microphone and `prompt` for the camera on a handset whose OS had
	// granted both and whose shield allowed both -- which is impossible from
	// the code above, so one of the two inputs is not what it looks like. The
	// answer is a function of exactly two things; logging them is the whole
	// diagnosis, and guessing between them is not.
	const Qt::PermissionStatus cam_os = qApp->checkPermission(QCameraPermission{});
	const Qt::PermissionStatus mic_os = qApp->checkPermission(QMicrophonePermission{});
	const QString cam = state_for(policy::feature::camera, cam_os);
	const QString mic = state_for(policy::feature::microphone, mic_os);
	if (qEnvironmentVariableIsSet("HYDRA_PERM_DEBUG"))
		qWarning("hydra-perm: origin=%s camera shield=%d os=%d -> %s | "
		          "microphone shield=%d os=%d -> %s",
		          qPrintable(origin.toString()),
		          int(v->peek()(origin, policy::feature::camera)), int(cam_os),
		          qPrintable(cam),
		          int(v->peek()(origin, policy::feature::microphone)), int(mic_os),
		          qPrintable(mic));
	// **The third input, logged unconditionally, and it earned that.** The two
	// above are logged behind an environment variable, which on Android is a
	// variable nobody can set: `am start` has no way to pass one to a Qt
	// application, so the one diagnostic this subsystem has is unavailable on
	// the only platform that has needed it.
	//
	// Whether this view is claiming to be a desktop decides whether the camera
	// shape shim goes in, and an evening was spent inferring its value from
	// the *length* of the armed script -- 2957 characters against an expected
	// 4043 -- because nothing said it out loud. `qDebug` reaches logcat under
	// the application's own tag and costs one line per navigation.
	qDebug("hydra-shim: origin=%s desktop=%d cam=%s mic=%s",
	        qPrintable(origin.toString()), int(v->desktop_site()),
	        qPrintable(cam), qPrintable(mic));

	// The device names go in beside the permission answers, and for the same
	// reason: a site that cannot name a speaker cannot offer one.
	//
	return permissions_shim::source(cam, mic) + permissions_shim::device_labels();
}

}  // namespace

QString android_view::document_start_script(qint64 id, const QUrl &url) {
	android_view *v = s_views.value(id);
	// Says which precondition failed, because "empty" has three causes here and
	// they want different repairs: no view under this id, no capability peek
	// installed yet, or a url with nothing to key a site rule on.
	// **Two of these three are ordinary and one is not.** No view and no peek
	// yet are both startup facts -- the first load is `about:blank` before the
	// shell has installed anything -- so they are debug-only, or every launch
	// prints a warning about a page with no site to have an opinion about.
	const bool debug = qEnvironmentVariableIsSet("HYDRA_PERM_DEBUG");
	if (!v) {
		if (debug)
			qWarning("document-start: no view for id %lld", (long long)id);
		return QString();
	}
	if (!v->peek()) {
		if (debug)
			qWarning("document-start: no capability peek yet for %s",
			          qPrintable(url.toString()));
		return QString();
	}
	return build_permissions_shim(v, url);
}

extern "C" JNIEXPORT jstring JNICALL
Java_se_vibes_hydra_HydraWebView_documentStartScript(JNIEnv *env, jclass,
                                                                   jlong id,
                                                                   jstring url) {
	// **The destination, not the current page.** A document-start script is
	// registered before the load begins, so `v->url()` is still the page being
	// left -- and the shield's answer is per site. Registering the old page's
	// answer for the new page is the bug this whole path exists to fix, in a
	// subtler form.
	const char *raw = url ? env->GetStringUTFChars(url, nullptr) : nullptr;
	const QUrl dest = QUrl(QString::fromUtf8(raw ? raw : ""));
	if (raw)
		env->ReleaseStringUTFChars(url, raw);
	QString r;
	if (!on_qt_thread([id, dest] {
		        return android_view::document_start_script(id, dest); }, &r))
		// **Loud, and deliberately not behind the debug flag.** This is the
		// failure that made the shim silently absent on every launch: the page
		// loads, nothing is injected early, and the only symptom is a site
		// believing it has no camera. If it ever happens again it should say
		// so without anybody having to know which variable to set.
		qWarning("document-start: the Qt thread did not answer in time for %s",
		          qPrintable(dest.toString()));
	return env->NewStringUTF(r.toUtf8().constData());
}

QString android_view::injected_scripts(qint64 id) {
	android_view *v = s_views.value(id);
	if (!v)
		return QString();
	// Shim first, then the registered bridges, then the scripts that use them.
	// A script that ran before its bridge existed would see hydraChannel hand it
	// an object without the method it wants, which is the kind of failure that
	// looks like a bug in the script.
	// **Where the bundle runs, only the permissions shim is left here**: it
	// is built per address, uses no bridge, and the bridge is no longer in
	// the page for anything here to reach.
	if (document_start_supported())
		return build_permissions_shim(v, v->url());
	QString out = QString::fromUtf8(k_bridge_bootstrap)
	                .replace(QLatin1String("__H_SIGKEY__"), signal_key());
	for (const QString &name : v->m_bridges.names())
		out += QStringLiteral("\nwindow.hydraRegisterBridge(%1);\n").arg(js_literal(name));
	// **Everything except what the document-start channel is carrying.**
	// Including a frame script here as well would give the top frame two
	// copies: two message listeners, two runs of `begin()`. Where the provider
	// has no document-start support nothing is carried there, and this is the
	// whole set exactly as before.
	for (int i = 0; i < v->m_script_sources.size(); ++i) {
		if (v->m_script_frames.value(i, false) && document_start_supported())
			continue;
		out += "\n;(function(){\n" + v->m_script_sources[i] + "\n})();\n";
	}
	// Last, so it overrides anything a page script may have captured first.
	out += build_permissions_shim(v, v->url());
	return out;
}

QHash<qint64, android_view *> android_view::s_views;
qint64 android_view::s_held_window = 0;
request_filter *android_view::s_filter = nullptr;

bool android_view::should_block(const QString &url, const QString &accept,
                                 const QString &page_url) {
	return !request_verdict(url, accept, page_url).isEmpty();
}

QString android_view::request_verdict(const QString &url, const QString &accept,
                                      const QString &page_url, const QString &method) {
	if (!s_filter)
		return QString();

	request_context ctx;
	ctx.url          = QUrl(url);
	ctx.request_host = ctx.url.host();
	// The page's own host. Java reads it from the WebView on the UI thread and
	// caches it, because this call arrives on a thread that may not touch the
	// view at all. A blank one means a request racing the first navigation, and
	// leaving site_host empty is right: no per-site rule matches, so only the
	// rules that key off the request host apply, which is the safe subset.
	ctx.site_host    = QUrl(page_url).host();
	ctx.page         = QUrl(page_url);
	ctx.method       = method.toUpper();
	ctx.kind         = kind_from_hints(accept, ctx.url);
	// Only what the hints can say: a script, an image or a font is told apart
	// and anything else is `unknown`, which any type option accepts.
	ctx.type = ctx.kind == resource_kind::script ? request_type::script
	         : ctx.kind == resource_kind::image  ? request_type::image
	         : ctx.kind == resource_kind::font   ? request_type::font
	                                             : request_type::unknown;

	const request_decision d = s_filter->decide(ctx);
	// Observers see every request here too, exactly as on the desktop: the media
	// detector wants what loaded and filter-evolution wants what got through.
	s_filter->notify(ctx, d);
	// d.strip_referer is deliberately dropped. See android_view.h: this hook can
	// replace a response but not edit a request, and silently doing nothing is
	// better than pretending. It is not lost -- the desktop honours it, and the
	// decision is one struct for both.
	if (!d.block)
		return QString();
	return d.redirect.isEmpty() ? QStringLiteral("block") : d.redirect;
}

QString android_view::clean_url(const QString &url) {
	if (!s_filter)
		return QString();
	const QUrl clean = s_filter->clean_navigation(QUrl(url));
	return clean.isValid() ? clean.toString(QUrl::FullyEncoded) : QString();
}

// **The page's picture, taken just before it stepped aside** (Java's
// `setVisible`): shown in its place while something covers it, so a menu or
// the address editor opens over the page rather than over grey. Dropped if
// the page is back by the time it arrives.
extern "C" JNIEXPORT void JNICALL
Java_se_vibes_hydra_HydraWebView_onSnapshot(JNIEnv *env, jclass, jlong id, jobject pixels,
                                            jint width, jint height) {
	const void *from = pixels ? env->GetDirectBufferAddress(pixels) : nullptr;
	if (!from || width <= 0 || height <= 0)
		return;
	// Copied, since the buffer is Java's and is gone once this returns. Android
	// lays an ARGB_8888 bitmap out as RGBA bytes, and a page has no alpha.
	android_view::deliver_snapshot(
	  id, QImage(static_cast<const uchar *>(from), width, height, width * 4,
	             QImage::Format_RGBX8888).copy());
}

void android_view::deliver_snapshot(qint64 id, const QImage &picture) {
	QMetaObject::invokeMethod(qApp, [id, picture] {
		if (android_view *v = s_views.value(id))
			v->show_snapshot(picture);
	}, Qt::QueuedConnection);
}

bool android_view::any_view_open() {
	return !s_views.isEmpty();
}

bool android_view::allow_third_party_cookies(const QString &page_url) {
	// No filter yet means the first navigation is racing startup. Answering
	// "allowed" would hand a page the permissive case by accident; the shell's
	// own default for the feature is to block, so match it.
	if (!s_filter)
		return false;
	return s_filter->allow_cookie(QUrl(page_url).host(), true);
}

void android_view::report_url(qint64 id, const QString &url) {
	// Onto the Qt thread: this arrives on Android's UI thread.
	QMetaObject::invokeMethod(qApp, [id, url] {
		if (android_view *v = s_views.value(id))
			v->on_url_from_java(url);
	}, Qt::QueuedConnection);
}

void android_view::report_nav_state(qint64 id, bool back, bool forward) {
	// Onto the Qt thread, like report_url: this arrives on Android's UI thread.
	QMetaObject::invokeMethod(qApp, [id, back, forward] {
		if (android_view *v = s_views.value(id))
			v->on_nav_state_from_java(back, forward);
	}, Qt::QueuedConnection);
}

void android_view::report_title(qint64 id, const QString &title) {
	// Onto the Qt thread, like the reports either side of it.
	QMetaObject::invokeMethod(qApp, [id, title] {
		android_view *v = s_views.value(id);
		if (!v || v->m_title == title)
			return;
		v->m_title = title;
		emit v->title_changed(title);
	}, Qt::QueuedConnection);
}

void android_view::report_progress(qint64 id, int percent) {
	QMetaObject::invokeMethod(qApp, [id, percent] {
		if (android_view *v = s_views.value(id))
			emit v->load_progress(percent);
	}, Qt::QueuedConnection);
}

void android_view::report_load_finished(qint64 id, bool ok) {
	QMetaObject::invokeMethod(qApp, [id, ok] {
		if (android_view *v = s_views.value(id))
			emit v->load_finished(ok);
	}, Qt::QueuedConnection);
}

// **The base class's was empty here**, so the shell offered Stop, hid the
// progress bar and said "Stopped." while the page carried on loading. That
// was invisible only because the progress signals above were missing and the
// button never became Stop -- adding those without this would have turned a
// latent lie into one somebody could watch.
void android_view::stop() {
	if (!m_native)
		return;
	QJniObject::callStaticMethod<void>(k_cls, "stopLoading", "(J)V",
	                                    jlong(m_id));
}

void android_view::report_fullscreen(qint64 id, bool on) {
	QMetaObject::invokeMethod(qApp, [id, on] {
		if (android_view *v = s_views.value(id))
			emit v->fullscreen_requested(on);
	}, Qt::QueuedConnection);
}

// **The shell's way of refusing, or of being told to give the screen back.**
// `present_fullscreen` calls this when it could not present, so a page that
// asked and was declined is put back rather than left laid out for a screen
// it never got.
void android_view::exit_fullscreen() {
	if (!m_native)
		return;
	QJniObject::callStaticMethod<void>(k_cls, "exitFullscreen", "(J)V",
	                                    jlong(m_id));
}

void android_view::print() {
	if (!m_native)
		return;
	QJniObject::callStaticMethod<void>(
	  k_cls, "print", "(JLjava/lang/String;)V", jlong(m_id),
	  QJniObject::fromString(page_title()).object<jstring>());
}

void android_view::show_html(const QString &html, const QUrl &base) {
	if (!m_native)
		return;
	push_frame_scripts();
	QJniObject::callStaticMethod<void>(
	  k_cls, "showHtml", "(JLjava/lang/String;Ljava/lang/String;)V", jlong(m_id),
	  QJniObject::fromString(html).object<jstring>(),
	  QJniObject::fromString(base.toString(QUrl::FullyEncoded)).object<jstring>());
}

// **Save Page, as the WebView saves one: a web archive.** Written into the
// app's own download folder under the page's title, then published into the
// shared Downloads as every finished download is, so a file manager finds it
// where the desktop's MHTML would have gone (2026-11-02; until then the entry
// was greyed on Android).
void android_view::save_page() {
	if (!m_native)
		return;
	QString name = page_title().trimmed();
	name.replace(QRegularExpression(QStringLiteral("[\\\\/:*?\"<>|\\x00-\\x1f]+")), QStringLiteral(" "));
	name = name.simplified().left(80);
	if (name.isEmpty())
		name = QStringLiteral("page");
	const QString dir = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
	QDir().mkpath(dir);
	QString path = dir + QLatin1Char('/') + name + QStringLiteral(".mht");
	for (int n = 2; QFile::exists(path) && n < 1000; ++n)
		path = QString("%1/%2 (%3).mht").arg(dir, name).arg(n);
	QJniObject::callStaticMethod<void>(
	  k_cls, "savePage", "(JLjava/lang/String;)V", jlong(m_id),
	  QJniObject::fromString(path).object<jstring>());
}

void android_view::report_saved(qint64 id, const QString &path) {
	QMetaObject::invokeMethod(qApp, [id, path] {
		android_view *v = s_views.value(id);
		if (!v)
			return;
		QString where;
		if (!path.isEmpty() && QFile::exists(path)) {
			QString error;
			const QString uri = android_downloads::publish(path, QStringLiteral("multipart/related"),
			                                               &error);
			where = uri.isEmpty() ? path : uri;
		}
		emit v->page_saved(where);
	}, Qt::QueuedConnection);
}

void android_view::report_print(qint64 id, bool ok) {
	QMetaObject::invokeMethod(qApp, [id, ok] {
		if (android_view *v = s_views.value(id))
			emit v->print_finished(ok);
	}, Qt::QueuedConnection);
}

// **The base class reports no matches and does nothing**, so before this the
// menu offered Find on Page, the bar opened, and it answered "0 of 0" about
// every term on every page -- a control that looks like it works and cannot,
// which is the shape this project keeps removing.
//
// `fresh` decides which Android call is used, and the two are not
// interchangeable: `findAllAsync` restarts the search, `findNext` walks what
// the last search found. Restarting on every press of Next would put the
// highlight back on the first match each time.
void android_view::find_text(const QString &text, bool forward, bool fresh,
                              bool case_sensitive) {
	// The system WebView's findAllAsync has no case option, so the desktop's
	// Match case toggle is not offered on Android and this never receives a
	// true; accepted rather than passed on, for lack of anywhere to pass it.
	Q_UNUSED(case_sensitive)
	if (!m_native) {
		// Same answer the base class gives, so a view with no WebView behind
		// it still leaves the bar saying something true.
		emit find_result(0, 0);
		return;
	}
	QJniObject::callStaticMethod<void>(
	  k_cls, "findText", "(JLjava/lang/String;ZZ)V", jlong(m_id),
	  QJniObject::fromString(text).object<jstring>(), jboolean(forward),
	  jboolean(fresh));
}

void android_view::run_probe(const QString &source,
                             std::function<void(const QString &)> done) {
	if (!m_native) {
		done(QString());
		return;
	}
	const int token = m_next_probe++;
	m_probes.insert(token, std::move(done));
	QJniObject::callStaticMethod<void>(
	  k_cls, "runProbe", "(JILjava/lang/String;)V", jlong(m_id), jint(token),
	  QJniObject::fromString(source).object<jstring>());
}

void android_view::recheck_use(std::function<void()> free) {
	if (!m_may_hold_text || m_asking_text)
		return;
	m_asking_text = true;
	const auto settle = [this, free](bool holds) {
		if (!m_asking_text)
			return;   // answered already, or given up on
		m_asking_text = false;
		if (holds)
			return;
		m_may_hold_text = false;
		free();
	};
	run_probe(QString::fromLatin1(k_unsent_script), [settle](const QString &said) {
		qInfo("view: asked whether text typed into it is still there: \"%s\"", qPrintable(said.left(20)));
		settle(said == QLatin1String("true"));
	});
	// A page that cannot answer does not hold the memory for good.
	QTimer::singleShot(4000, this, [settle] { settle(false); });
}

void android_view::run_page_probe(const QString &source,
                                  std::function<void(const QString &)> done) {
	run_probe(source, std::move(done));
}

void android_view::report_probe(qint64 id, int token, const QString &json) {
	QMetaObject::invokeMethod(qApp, [id, token, json] {
		android_view *v = s_views.value(id);
		if (!v)
			return;
		const auto done = v->m_probes.take(token);
		if (!done)
			return;
		// `evaluateJavascript` hands back the value JSON-encoded, so a probe
		// that returns a string arrives quoted and escaped. Read it as the
		// one element of an array, which takes any JSON value.
		const QJsonArray a = QJsonDocument::fromJson(("[" + json + "]").toUtf8()).array();
		done(a.isEmpty() ? QString()
		     : a.at(0).isString() ? a.at(0).toString()
		     : QString::fromUtf8(QJsonDocument(QJsonArray{ a.at(0) })
		                           .toJson(QJsonDocument::Compact)).mid(1).chopped(1));
	}, Qt::QueuedConnection);
}

void android_view::report_console(qint64 id, const QString &text) {
	QMetaObject::invokeMethod(qApp, [id, text] {
		if (android_view *v = s_views.value(id))
			emit v->console_message(0, text, 0, QString());
	}, Qt::QueuedConnection);
}

void android_view::report_new_window(qint64 id, const QString &url, bool user,
                                     qint64 held) {
	QMetaObject::invokeMethod(qApp, [id, url, user, held] {
		// The view the shell makes for this window takes the WebView Java is
		// holding, in its constructor: that one is tied to its opener. Only
		// the shell knows whether a view comes of the request, so the token
		// waits here and whatever is left of it afterwards was refused.
		web_view_backend *adopt = nullptr;
		s_held_window = held;
		if (android_view *v = s_views.value(id))
			emit v->new_window_requested(QUrl(url), user, false, &adopt);
		if (s_held_window) {
			s_held_window = 0;
			QJniObject::callStaticMethod<void>(k_cls, "dropWindow", "(J)V",
			                                   jlong(held));
			QJniEnvironment().checkAndClearExceptions();
		}
		// An adopted view is opened without loading, because on the desktop
		// the engine's request carries the navigation. Here it was stopped
		// to wait for this answer, so it is asked for now.
		if (adopt)
			adopt->load(QUrl(url));
	}, Qt::QueuedConnection);
}

void android_view::report_certificate_rejected(qint64 id, const QString &url,
                                               const QString &reason) {
	QMetaObject::invokeMethod(qApp, [id, url, reason] {
		if (android_view *v = s_views.value(id))
			emit v->certificate_rejected(QUrl(url), reason);
	}, Qt::QueuedConnection);
}

void android_view::report_close_requested(qint64 id) {
	QMetaObject::invokeMethod(qApp, [id] {
		if (android_view *v = s_views.value(id))
			emit v->close_requested();
	}, Qt::QueuedConnection);
}

void android_view::report_link_menu(qint64 id, const QString &word,
                                    const QString &value) {
	QMetaObject::invokeMethod(qApp, [id, word, value] {
		android_view *v = s_views.value(id);
		link_menu::action a;
		if (!v || !link_menu::parse_action(word, &a))
			return;
		// The two opens go the way a page's own request for a window goes, as
		// one the person made: a tab under this one, foreground or not.
		switch (a) {
			case link_menu::action::open:
				emit v->new_window_requested(QUrl(value), true, false, nullptr);
				break;
			case link_menu::action::open_background:
				emit v->new_window_requested(QUrl(value), true, true, nullptr);
				break;
			case link_menu::action::copy:
				QGuiApplication::clipboard()->setText(value);
				break;
			case link_menu::action::save:
				emit v->download_requested(QUrl(value), {}, QString());
				break;
		}
	}, Qt::QueuedConnection);
}

void android_view::report_download(qint64 id, const QString &url,
                                   const QString &cookie,
                                   const QString &user_agent,
                                   const QString &referer,
                                   const QString &file_name) {
	QMap<QString, QString> headers;
	if (!cookie.isEmpty())
		headers.insert(QStringLiteral("Cookie"), cookie);
	if (!user_agent.isEmpty())
		headers.insert(QStringLiteral("User-Agent"), user_agent);
	if (!referer.isEmpty())
		headers.insert(QStringLiteral("Referer"), referer);
	QMetaObject::invokeMethod(qApp, [id, url, headers, file_name] {
		if (android_view *v = s_views.value(id))
			emit v->download_requested(QUrl(url), headers, file_name);
	}, Qt::QueuedConnection);
}

void android_view::report_find(qint64 id, int matches, int active) {
	QMetaObject::invokeMethod(qApp, [id, matches, active] {
		if (android_view *v = s_views.value(id))
			emit v->find_result(matches, active);
	}, Qt::QueuedConnection);
}

void android_view::report_render_gone(qint64 id, bool crashed) {
	// Onto the Qt thread, like the two above: this arrives on Android's UI
	// thread, from inside the WebViewClient callback.
	QMetaObject::invokeMethod(qApp, [id, crashed] {
		android_view *v = s_views.value(id);
		if (!v)
			return;
		qWarning("android: render process %s for %s",
		          crashed ? "crashed" : "was reclaimed",
		          qPrintable(v->m_url.host()));
		// **The replacement is a fresh WebView at no particular size.** Java
		// rebuilt it under the same id, but the geometry this view has been
		// pushing came from Qt's widget and nothing re-sends it on its own --
		// so without this the page reloads into a view of zero size, which
		// looks exactly like the crash it just recovered from.
		v->sync_geometry();
		// Everything else the shell owns and re-applies on the next
		// navigation, which is the reload its own message asks for.
		emit v->render_process_gone();
	}, Qt::QueuedConnection);
}

void android_view::on_nav_state_from_java(bool back, bool forward) {
	if (m_can_back == back && m_can_forward == forward)
		return;
	m_can_back    = back;
	m_can_forward = forward;
	// The seam already had the signal for this, wired to `update_navigation`.
	emit history_changed();
}

void android_view::on_url_from_java(const QString &url) {
	if (url == m_url.toString())
		return;
	m_url = QUrl(url);
	emit url_changed(m_url);
}

namespace {
// **Mute, by message, in every frame** (2026-12-14). The WebView runs script
// in its top frame only, so a frame loaded before Mute is reached by a
// message: this listener is in every frame from its start, mutes or unmutes
// its own media, keeps them so, and passes the message on to its frames. A
// page can unmute itself whatever is done here -- Android has one script
// world -- so this is a convenience, not a lock.
const char k_mute_listen[] = R"JS((function () {
  if (window.__hydraMuteListening) return;
  window.__hydraMuteListening = true;
  var set = function (on) {
    window.__hydraMuted = on;
    document.querySelectorAll('video, audio').forEach(function (m) { m.muted = on; });
    for (var i = 0; i < window.frames.length; ++i)
      try { window.frames[i].postMessage({ __hydraMute: on }, '*'); } catch (e) {}
  };
  // The flag a muted tab's documents start with is set by a script that
  // may run after this one, so it is read when used.
  var muted_now = function () {
    return window.__hydraMuted === undefined ? !!window.__hydraMutedAtStart : window.__hydraMuted;
  };
  var keep = function (e) {
    var m = e.target;
    if (muted_now() && m && 'muted' in m && !m.muted) m.muted = true;
  };
  document.addEventListener('play', keep, true);
  document.addEventListener('playing', keep, true);
  document.addEventListener('volumechange', keep, true);
  window.addEventListener('message', function (e) {
    var d = e.data;
    if (d && typeof d === 'object' && '__hydraMute' in d) set(!!d.__hydraMute);
  });
  // A document loaded while the tab is muted starts muted.
  var start = function () { if (muted_now()) set(true); };
  if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', start);
  else setTimeout(start, 0);
})();)JS";
}  // namespace

android_view::android_view(request_filter *filter, QWidget *parent)
    : web_view_backend(nullptr) {
	s_filter = filter;

	m_widget = new QLabel(parent);
	m_widget->setObjectName("android_placeholder");
	m_widget->setWordWrap(true);
	m_widget->setAlignment(Qt::AlignCenter);
	m_widget->setMargin(24);
	// The backend is owned by the widget, the same way the desktop one is, so
	// the shell can delete the widget and be done.
	setParent(m_widget);
	refresh();

	// Ask Java for a WebView. If the class is missing -- an APK built without
	// the android/ package source dir, say -- everything below is skipped and
	// the placeholder above is what the user sees. A backend that half-worked
	// would be worse than one that plainly does not.
	//
	// On by default, because it works: pages load over plain http and https,
	// links navigate, back returns, and the address bar follows. It was opt-in
	// while it painted nothing and while Android's cleartext policy blocked
	// every http:// address, and both of those are fixed. `HYDRA_ANDROID_WEBVIEW=0`
	// puts the placeholder back, which is worth keeping for anyone bisecting a
	// WebView bug against the rest of the shell.
	if (qEnvironmentVariableIsSet("HYDRA_ANDROID_WEBVIEW")
	    && qEnvironmentVariableIntValue("HYDRA_ANDROID_WEBVIEW") == 0)
		return;

	m_id = next_id();
	s_views.insert(m_id, this);
	const qint64 held = s_held_window;
	s_held_window = 0;
	QJniObject::callStaticMethod<void>(
	  k_cls, "create", "(Landroid/app/Activity;JJ)V",
	  QNativeInterface::QAndroidApplication::context().object(), jlong(m_id),
	  jlong(held));
	// A missing class throws rather than returning anything, so the exception
	// state is the answer to "is there a WebView".
	m_native = !QJniEnvironment().checkAndClearExceptions();
	if (m_native) {
		set_script(QStringLiteral("hydra-mute-listen"), QString::fromUtf8(k_mute_listen), true);
		m_widget->installEventFilter(this);
		// And on the application, for the one thing this arrangement gets wrong.
		//
		// The WebView is composited *above* Qt's surface, so a Qt dialog opened
		// over the page is invisible: the button depresses and nothing appears.
		// Found by tapping "Media (1)" on a phone and watching nothing happen.
		//
		// The first fix used QEvent::WindowBlocked, which Qt sends to a window
		// covered by a *modal* dialog. That was half of it, and the half that was
		// easy to believe: the downloads dialog is shown rather than exec'd, sends
		// no such event, and came up with the page drawn through the middle of it.
		// Counting visible dialogs instead needs no assumption about modality.
		qApp->installEventFilter(this);
		// The widget is only a stand-in for the page area now, so it should not
		// be showing an explanation of itself behind a live WebView.
		m_widget->clear();
	}
}

android_view::~android_view() {
	s_views.remove(m_id);
	if (m_native)
		QJniObject::callStaticMethod<void>(k_cls, "destroy", "(J)V", jlong(m_id));
}

namespace {

// Whether this is something Qt puts in front of the page.
//
// Written as one predicate rather than repeated at both use sites, because the
// two disagreeing is exactly how menus came to be missed: the filter's guard and
// its counting loop both said "dialog", and neither said "popup".
//
// Tooltips are included. They are small and rare, and a tooltip that renders
// underneath the page is the same defect in miniature -- there is no reason to
// leave one window type out and find it again from a phone.
bool covers_the_page(const QObject *o) {
	const auto *w = qobject_cast<const QWidget *>(o);
	if (!w)
		return false;
	if (qobject_cast<const QDialog *>(w))
		return true;
	const Qt::WindowType t = w->windowType();
	return t == Qt::Popup || t == Qt::ToolTip;
}

}  // namespace

bool android_view::eventFilter(QObject *o, QEvent *e) {
	// Anything Qt draws on top of the page, while it is up: the native view has
	// to be out of the way, because it is drawn over everything Qt renders.
	//
	// **This counted dialogs only, and menus are not dialogs.** A `QMenu` is a
	// `Qt::Popup` window, so the toolbar's menus and every combo-box drop-down
	// went uncounted -- they opened underneath the WebView and could not be seen
	// at all. Reported from the phone, and it is the same fault the dialog case
	// was written for, found again one window type along.
	if (m_native && (e->type() == QEvent::Show || e->type() == QEvent::Hide) &&
	    covers_the_page(o)) {
		// **Everything else that covers the page, and then this one by its
		// event.** This used to count all visible windows and add or take one
		// for this event, which assumes the hiding window is still counted:
		// a Hide for a window already invisible took away one that was not,
		// and the page came back over the downloads window while it was still
		// open -- seen when the BitTorrent consent box closed over it
		// (emulator, 2026-10-31). Leaving `o` out of the count makes the
		// answer independent of when Qt flips the flag.
		int open = 0;
		for (QWidget *w : QApplication::topLevelWidgets())
			if (w != o && w->isVisible() && covers_the_page(w))
				++open;
		if (e->type() == QEvent::Show)
			++open;
		m_blocked = open > 0;
		sync_geometry();
	}
	if (o == m_widget && e->type() == QEvent::Show)
		m_may_hold_text = true;
	if (o == m_widget) {
		switch (e->type()) {
			case QEvent::Resize:
			case QEvent::Move:
			case QEvent::Show:
				sync_geometry();
				break;
			case QEvent::Hide:
				if (m_native)
					QJniObject::callStaticMethod<void>(k_cls, "setVisible", "(JZ)V",
					                                    jlong(m_id), jboolean(false));
				break;
			default:
				break;
		}
	}
	return web_view_backend::eventFilter(o, e);
}

void android_view::show_snapshot(const QImage &picture) {
	if (!m_widget || !(m_obscured || m_blocked))
		return;
	QPixmap p = QPixmap::fromImage(picture);
	if (p.isNull())
		return;
	p.setDevicePixelRatio(m_widget->devicePixelRatioF());
	// Edge to edge, where the page was: the label's margin is for the text it
	// shows when there is no WebView, and offset the picture by 24 pixels.
	m_widget->setMargin(0);
	m_widget->setAlignment(Qt::AlignLeft | Qt::AlignTop);
	m_widget->setPixmap(p);
}

void android_view::sync_geometry() {
	if (!m_native || !m_widget)
		return;
	// In *device* pixels: Qt reports logical ones and Android's layout wants
	// physical, and on a phone the two differ by a factor of three.
	const qreal dpr = m_widget->devicePixelRatioF();
	const QPoint top_left = m_widget->mapTo(m_widget->window(), QPoint(0, 0));
	QJniObject::callStaticMethod<void>(k_cls, "setGeometry", "(JIIII)V",
	                                    jlong(m_id),
	                                    jint(top_left.x() * dpr),
	                                    jint(top_left.y() * dpr),
	                                    jint(m_widget->width() * dpr),
	                                    jint(m_widget->height() * dpr));
	// Never visible while a dialog is up, whatever the widget thinks: the widget
	// is perfectly visible, it is just underneath something.
	// **Nor in a window that is never drawn** (holder, 2026-12-14: "facebook
	// blocking the whole browser with some cookie prompt on the mobile
	// making hydra impossible to use"). A site app's page is held by a
	// window marked WA_DontShowOnScreen, which Qt counts as shown; on the
	// desktop the engine then draws nothing, but here the native WebView was
	// put over everything -- 3675x6300 at 0,0 on a Fold3-sized emulator --
	// from the moment the page was woken until it finished loading, which
	// Facebook's cookie prompt keeps it from doing (#android-hidden-page).
	const bool drawn = !m_widget->window()->testAttribute(Qt::WA_DontShowOnScreen);
	const bool shown = drawn && m_widget->isVisible() && !m_blocked && !m_obscured;
	// The live page is back: its picture goes.
	if (shown && !m_widget->pixmap().isNull()) {
		m_widget->clear();
		m_widget->setMargin(24);
		m_widget->setAlignment(Qt::AlignCenter);
	}
	QJniObject::callStaticMethod<void>(
	  k_cls, "setVisible", "(JZ)V", jlong(m_id), jboolean(shown));
}

void android_view::set_desktop_site(bool on) {
	if (m_desktop_site == on)
		return;
	m_desktop_site = on;
	// **The script goes with it, built here.** Java reloads to make the new
	// user agent take effect, and a reload does not go back through `load()`
	// -- so the document-start script registered for the page on screen stays,
	// and it was built when this answer was the other one. The camera shape
	// shim reads exactly this flag, so the page came back with the desktop
	// user agent and the mobile script: measured, `X11; Linux x86_64` in
	// `navigator.userAgent` and 480x640 still coming out of `getUserMedia`.
	//
	// Built and handed over rather than fetched back, for the reason `load()`
	// gives and one more. Java's own `armDocumentStart` asks the Qt thread
	// when handed nothing, and its first act is to give up on an empty url --
	// silently, before it logs anything. `w.getUrl()` is empty part-way
	// through a navigation, which is exactly when this runs, so the ask never
	// happened and the only evidence was a script that stayed 2957 characters
	// long across a change that should have grown it. This side knows the url
	// and can read the shield on its own thread; there is nothing to ask.
	push_frame_scripts();
	if (m_native)
		QJniObject::callStaticMethod<void>(
		  k_cls, "setDesktopSite", "(JZLjava/lang/String;Ljava/lang/String;)V",
		  jlong(m_id), jboolean(on),
		  QJniObject::fromString(m_url.toString()).object<jstring>(),
		  QJniObject::fromString(document_start_script(m_id, m_url))
		      .object<jstring>());
}

void android_view::set_obscured(bool on) {
	if (m_obscured == on)
		return;
	m_obscured = on;
	sync_geometry();
}

QWidget *android_view::widget() {
	return m_widget;
}

void android_view::refresh() {
	m_widget->setText(
	  QStringLiteral(
	    "<h2>The web view is turned off</h2>"
	    "<p>Everything else in Hydra is running: the tree, the policy "
	    "engine, the download queue and the request filter are the same "
	    "code as the desktop build.</p>"
	    "<p>Hydra normally uses the System WebView here, behind "
	    "<tt>web_view_backend</tt>. It is off because "
	    "<tt>HYDRA_ANDROID_WEBVIEW=0</tt> was set, or because this APK was "
	    "built without the <tt>android/</tt> package source directory and "
	    "so has no <tt>HydraWebView</tt> class to talk to.</p>%1")
	    .arg(m_url.isEmpty()
	             ? QString()
	             : QStringLiteral("<p>It was asked to open:<br><tt>%1</tt></p>")
	                   .arg(m_url.toString().toHtmlEscaped())));
}

void android_view::load(const QUrl &address) {
	// An address typed or opened never passes the navigation hook, which
	// sees only what the page itself navigates to.
	const QUrl clean = s_filter ? s_filter->clean_navigation(address) : QUrl();
	const QUrl url = clean.isValid() ? clean : address;
	// **And it is put to the shell's navigation decider**, as the desktop's
	// engine puts a typed address: a page a list says not to visit is
	// refused there, and a locked tab keeps its page. A refusal leaves the
	// view as it is; the decider shows whatever it shows instead.
	if (m_navigation_decider && !m_navigation_decider(url, true, true))
		return;
	m_url = url;
	if (!m_native) {
		// No WebView: say so, and say what was asked for.
		refresh();
		emit url_changed(url);
		return;
	}
	sync_geometry();
	// **The document-start script is handed over, not asked for.**
	//
	// The Java side used to call back for it, and at startup that call timed
	// out every time: "the Qt thread did not answer in time". The UI thread
	// asks the Qt thread for the script while the Qt thread is still bringing
	// the window up and not yet servicing queued calls, so the answer arrives
	// after the bound and the page loads with no shim -- which is the whole
	// bug this path exists to fix, reintroduced one layer down.
	//
	// Here there is nothing to wait for. This runs on the Qt thread already,
	// which is where the shield and the permission state can be read, so the
	// script is built before the call and travels with it. The link-click path
	// still asks, because there the UI thread is answering a navigation the Qt
	// thread is not involved in and `allow_navigation` proves that round trip
	// works at that moment.
	push_frame_scripts();
	QJniObject::callStaticMethod<void>(
	  k_cls, "load", "(JLjava/lang/String;Ljava/lang/String;)V", jlong(m_id),
	  QJniObject::fromString(url.toString()).object<jstring>(),
	  QJniObject::fromString(document_start_script(m_id, url)).object<jstring>());
	emit url_changed(url);
}

void android_view::back() {
	push_frame_scripts();
	if (m_native)
		QJniObject::callStaticMethod<void>(k_cls, "back", "(J)V", jlong(m_id));
}

void android_view::forward() {
	push_frame_scripts();
	if (m_native)
		QJniObject::callStaticMethod<void>(k_cls, "forward", "(J)V", jlong(m_id));
}

void android_view::reload_bypass_cache() {
	push_frame_scripts();
	if (m_native)
		QJniObject::callStaticMethod<void>(
		  k_cls, "reloadBypassCache", "(JLjava/lang/String;Ljava/lang/String;)V",
		  jlong(m_id),
		  QJniObject::fromString(m_url.toString()).object<jstring>(),
		  QJniObject::fromString(document_start_script(m_id, m_url))
		      .object<jstring>());
}

void android_view::reload() {
	// The script goes with the reload, for the same reason it goes with a
	// desktop-site change: a reload is a navigation, the shim carries the
	// shield's answers baked in as text, and nothing else rebuilds it. The
	// journey this fixes is the reported one -- a site says it cannot find the
	// camera, the shield is set to allow, `on_policy_changed` reloads, and the
	// page comes back with the old answer still in the script.
	push_frame_scripts();
	if (m_native)
		QJniObject::callStaticMethod<void>(
		  k_cls, "reload", "(JLjava/lang/String;Ljava/lang/String;)V",
		  jlong(m_id),
		  QJniObject::fromString(m_url.toString()).object<jstring>(),
		  QJniObject::fromString(document_start_script(m_id, m_url))
		      .object<jstring>());
}

// The whole struct in one JNI call rather than five setters. These arrive
// together from the shell's policy lookup, and each one would otherwise cost
// its own hop to Android's UI thread -- which is where a WebView's settings
// may be touched and nowhere else.
//
// Four of the five map onto a `WebSettings` call meaning what the desktop's
// `QWebEngineSettings` attribute means, and `scrollbars` onto the View's own
// scrollbar flags. `HydraWebView.applySettings` names each mapping beside the
// call that makes it, because a mapping recorded only here would drift from
// the code that implements it.
//
// **Posted, never waited on.** Nothing here needs an answer, so there is no
// reason to block the Qt thread on Android's UI thread -- the deadlock this
// file already met once.
void android_view::apply_settings(const view_settings &s) {
	m_applied = s;
	if (!m_native)
		return;
	QJniObject::callStaticMethod<void>(
	  k_cls, "applySettings", "(JZZZZZ)V", jlong(m_id),
	  jboolean(s.javascript), jboolean(s.images), jboolean(s.autoplay),
	  jboolean(s.popups), jboolean(s.scrollbars));
}

void android_view::set_zoom_factor(double factor) {
	// **Not remembered when there is no WebView.** `zoom_factor()` is
	// documented to answer 1.0 from a backend that cannot scale, and a
	// placeholder QLabel cannot; storing it anyway would have the shell report
	// a zoom percentage for a page that is not on the screen.
	if (!m_native)
		return;
	m_zoom = factor;
	// Percent, because that is the unit Android's `setInitialScale` takes.
	// **Not simply `factor * 100` on the far side**, and `HydraWebView.
	// setZoomFactor` is where that is explained: Android's scale is in device
	// pixels, so a literal 100 draws a page at a third of its size on a 3x
	// phone.
	QJniObject::callStaticMethod<void>(k_cls, "setZoomFactor", "(JI)V",
	                                    jlong(m_id), jint(qRound(factor * 100)));
}

void android_view::inject_script(const QString &name, const QString &source,
                                  bool subframes) {
	// **`subframes` is honoured now.** It was dropped, with a note calling it
	// a gap to close with per-frame injection rather than a flag to pretend
	// about -- and `WebViewCompat.addDocumentStartJavaScript` is that
	// injection. A script marked for frames goes there with an all-origins
	// rule and comes out of the `onPageStarted` batch, so the top frame does
	// not run two copies.
	set_script(name, source, subframes);
}

void android_view::inject_main_world_script(const QString &name,
                                             const QString &source) {
	// The same thing here. Android has one world, so the distinction the desktop
	// draws between an isolated script and a main-world one does not exist, and
	// both land in the page's own globals.
	//
	// **At document start, in every frame**, as the desktop injects it
	// (`QWebEngineScript::DocumentCreation`, `setRunsOnSubFrames`). This was
	// a main-frame script, delivered with the batch `onPageStarted` runs --
	// after the page's inline scripts. YouTube puts the first video's player
	// data, its ads with it, inline in the page, so scriptlets that arrive
	// after it can only catch what comes later -- the likeliest reason the
	// holder saw ads come back on the phone, 2026-10-23, after a first look
	// had shown none. The frame-script channel is `addDocumentStartJavaScript`
	// for every origin; where the device's WebView lacks it,
	// `injected_scripts` still carries these in the late batch, as before.
	set_script(name, source, /*subframes=*/true);
}

// **Replace, never append**, for the reason the desktop injector gives: these
// two lists were appended to unconditionally, so arming a media capture twice
// left two scripts of one name with two different endpoints, both evaluated on
// every page.
void android_view::set_script(const QString &name, const QString &source,
                               bool subframes) {
	const int at = m_script_names.indexOf(name);
	if (at >= 0) {
		// **Nothing to send.** A policy change hands every view its scripts
		// again, and the bundle holds a 1.3 MB scriptlet script, so each
		// unchanged one was a rebuild and a copy into Java for nothing.
		if (m_script_sources[at] == source && m_script_frames[at] == subframes)
			return;
		m_script_sources[at] = source;
		m_script_frames[at]  = subframes;
	} else {
		m_script_names << name;
		m_script_sources << source;
		m_script_frames << subframes;
	}
	queue_frame_scripts();   // every script is in the bundle, not only subframes
}


void android_view::set_muted(bool muted) {
	if (muted == m_muted)
		return;
	m_muted = muted;
	// Documents loaded from now on start as the tab is (a flag the
	// listener reads at its start); those already loaded hear it by message.
	if (muted)
		set_script(QStringLiteral("hydra-mute"), QStringLiteral("window.__hydraMutedAtStart = true;"), true);
	else
		remove_script(QStringLiteral("hydra-mute"));
	// By message, to the listener in the top frame: the bundle keeps its
	// own names out of the page's `window` (`bundled`), so a probe cannot
	// call it by name.
	run_page_probe(QStringLiteral("window.postMessage({ __hydraMute: %1 }, '*'); 'ok'")
	                 .arg(muted ? QStringLiteral("true") : QStringLiteral("false")),
	               [](const QString &) {});
}

void android_view::remove_script(const QString &name) {
	const int at = m_script_names.indexOf(name);
	if (at < 0)
		return;
	m_script_names.removeAt(at);
	m_script_sources.removeAt(at);
	m_script_frames.removeAt(at);
	queue_frame_scripts();
}

// **Asked once and cached.** `DOCUMENT_START_SCRIPT` depends on the WebView
// provider installed on the device rather than on the androidx dependency
// being compiled in, so a phone with an old provider has to keep the old
// behaviour -- late and main-frame-only, which is what it had.
bool android_view::document_start_supported() {
	static const bool answer = QJniObject::callStaticMethod<jboolean>(
	                              k_cls, "documentStartSupported", "()Z")
	                            == JNI_TRUE;
	return answer;
}

QString android_view::frame_scripts(qint64 id) {
	android_view *v = s_views.value(id);
	if (!v || !document_start_supported())
		return QString();
	// Every script, not only those marked for subframes: the late batch is
	// where the bridge was in the page, and with it gone a script there
	// would have no channel. A script for the top frame alone is run there
	// alone, which is what the late batch gave it.
	QString out;
	for (const QString &name : v->m_bridges.names())
		out += QStringLiteral("  hydraRegisterBridge(%1);\n").arg(js_literal(name));
	// **Each script in a `try` of its own.** The bundle is one script, so a
	// part that threw stopped every part after it: in Spiegel's consent frame
	// the consent script never ran, though a copy of it run there by hand set
	// the wall aside at once (measured over DevTools, 2026-10-29). What one
	// part fails at is that part's business, not the next one's.
	for (int i = 0; i < v->m_script_sources.size(); ++i) {
		const bool frames = v->m_script_frames.value(i, false);
		out += frames ? QStringLiteral("\ntry { (function(){\n")
		              : QStringLiteral("\nif (__h_top) try { (function(){\n");
		out += bundled(v->m_script_sources[i]) + QStringLiteral("\n})(); } catch (__h_e) {}\n");
	}
	out += QString::fromUtf8(k_bundle_media);
	return QString::fromUtf8(k_bundle_open)
	  .replace(QLatin1String("__H_SIGKEY__"), signal_key())
	  .replace(QLatin1String("/*BUNDLE*/"), out);
}

// **Once per turn, not once per script.** A new view is given about ten scripts
// and bridges one after another, and each sent the whole bundle to Java, the
// scriptlet script with it: 1.3 MB rebuilt and copied each time, on a thread
// the UI thread waits on. Anything that navigates sends what is waiting first,
// or the page would start without it.
void android_view::queue_frame_scripts() {
	if (m_frame_scripts_queued)
		return;
	m_frame_scripts_queued = true;
	QTimer::singleShot(0, this, [this] { push_frame_scripts(); });
}

void android_view::push_frame_scripts() {
	if (!m_frame_scripts_queued)
		return;
	m_frame_scripts_queued = false;
	if (!m_native || !document_start_supported())
		return;
	const QString js = frame_scripts(m_id);
	QJniObject::callStaticMethod<void>(
	  k_cls, "setFrameScript", "(JLjava/lang/String;)V", jlong(m_id),
	  QJniObject::fromString(js).object<jstring>());
}

void android_view::set_script_bridge(QObject *object, const QString &name) {
	m_bridges.add(name, object);
	// **Its signals, into the page.** The shim calls methods and had no way
	// to hear a signal, so the element picker was never armed on Android and
	// a SponsorBlock answer never arrived (2026-11-02). Watched once per
	// object: a second watch would deliver everything twice.
	if (!m_signal_relay) {
		m_signal_relay = new bridge_signal_relay(this);
		m_signal_relay->set_sink([this](const QString &n, const QString &sig,
		                                const QString &args) {
			run_probe(QString("(function () { var f = window[%1]; "
			                  "if (typeof f === 'function') f(%2, %3, %4); return ''; })()")
			            .arg(js_literal(signal_key()), js_literal(n), js_literal(sig), args),
			          [](const QString &) {});
		});
	}
	if (!m_relayed.contains(object)) {
		m_relayed.insert(object);
		m_signal_relay->watch(name, object);
	}
	queue_frame_scripts();   // the bundle registers it
}

QByteArray android_view::save_state() const {
	// The address is all there is to keep. A real backend saves the WebView's
	// own back-forward list here.
	return m_url.toEncoded();
}

bool android_view::restore_state(const QByteArray &blob) {
	if (blob.isEmpty())
		return false;
	m_url = QUrl::fromEncoded(blob);
	refresh();
	return true;
}

web_view_backend *android_factory::create_view(QWidget *parent) {
	return new android_view(m_filter, parent);
}

namespace {

// The clear in flight, and the caller waiting on it. One at a time: the
// settings dialog offers a single button and the kiosk controller clears at
// moments that cannot overlap, so a queue would be machinery for a case that
// does not arise. A second request while one is live is answered `refused`
// rather than silently dropped.
web_view_factory::clear_note g_clear_note;
web_view_factory::clear_report g_clear_report;
bool g_clearing = false;

// The same ten seconds the desktop backend allows itself, and for the same
// reason: a clear that never answers leaves the dialog saying "Clearing..."
// for ever, which is the silence this feature exists to remove wearing a
// progress message. Android needs it more, not less -- the answer comes back
// through a Java callback on the UI thread, and if the Activity has gone or
// the JNI call did not land there is nothing that would ever fire.
constexpr int k_clear_deadline_ms = 10000;

void finish_clear() {
	// Whichever of the callback and the deadline arrives second finds this
	// false and does nothing, so the caller is answered exactly once.
	if (!g_clearing)
		return;
	g_clearing = false;
	const web_view_factory::clear_report report = g_clear_report;
	web_view_factory::clear_note note;
	note.swap(g_clear_note);
	if (note)
		note(report);
}

}  // namespace

// Java answers `removeAllCookies` here, on the UI thread. The boolean is
// whether anything was removed, which is not a count -- so it decides between
// `done` and `unconfirmed` and leaves `cookies_removed` alone.
extern "C" JNIEXPORT void JNICALL
Java_se_vibes_hydra_HydraWebView_onCookiesCleared(JNIEnv *, jclass,
                                                                jboolean removed) {
	QMetaObject::invokeMethod(qApp, [removed] {
		g_clear_report.cookies = removed == JNI_TRUE
		                            ? web_view_factory::clear_state::done
		                            : web_view_factory::clear_state::unconfirmed;
		if (removed != JNI_TRUE)
			g_clear_report.notes
			  << QStringLiteral("Android reported no cookie was removed; there "
			                     "may have been none.");
		finish_clear();
	});
}

void android_factory::clear_browsing_data(const browsing_data &what,
                                            clear_note done) {
	clear_report report;

	if (g_clearing) {
		report.notes << QStringLiteral("Another clear is already running.");
		if (what.cookies)       report.cookies       = clear_state::refused;
		if (what.cache)         report.cache         = clear_state::refused;
		if (what.visited_links) report.visited_links = clear_state::refused;
		if (done)
			done(report);
		return;
	}

	// **Refused, not silently done.** Android has no visited-link store to
	// empty. `WebView.clearHistory()` is the back/forward list, which is the
	// shell's own data and is shown in the tab tree -- clearing that here would
	// delete something the user did not ask about while reporting success for
	// something that never happened.
	if (what.visited_links) {
		report.visited_links = clear_state::refused;
		report.notes << QStringLiteral(
		  "Android has no visited-link store; nothing was cleared for that.");
	}

	if (what.cache) {
		// No completion signal exists for this one, so it is `unconfirmed`
		// however well it went. Needs a live WebView: `clearCache` is a method
		// on the view, not on a manager.
		const bool have_view = android_view::any_view_open();
		if (have_view) {
			QJniObject::callStaticMethod<void>(k_cls, "clearCache", "()V");
			report.cache = clear_state::unconfirmed;
			report.notes << QStringLiteral(
			  "Android confirms nothing about clearing the cache.");
		} else {
			report.cache = clear_state::refused;
			report.notes << QStringLiteral(
			  "No web view is open, and Android clears the cache through one.");
		}
	}

	if (!what.cookies) {
		if (done)
			done(report);
		return;
	}

	// Site data rides with the cookies, and it is the one thing this backend
	// does that the desktop cannot: `WebStorage.deleteAllData()` empties
	// localStorage, IndexedDB and WebSQL for every origin, where Qt 6.8 wraps
	// no equivalent at all. Said out loud in the report rather than left as a
	// pleasant surprise, because the two backends otherwise claim to have done
	// the same thing.
	report.notes << QStringLiteral(
	  "Site data was cleared as well -- localStorage, IndexedDB and WebSQL. "
	  "The desktop build cannot do that.");

	g_clear_report = report;
	g_clear_note   = std::move(done);
	g_clearing     = true;
	QTimer::singleShot(k_clear_deadline_ms, qApp, [] {
		if (!g_clearing)
			return;
		// Not `done`: nothing came back, so nothing is known. Saying so is the
		// whole point of `unconfirmed` -- and leaving `g_clearing` set would
		// refuse every later clear as "one is already running", which is how a
		// missed callback turns into a button that never works again.
		g_clear_report.cookies = web_view_factory::clear_state::unconfirmed;
		g_clear_report.notes << QStringLiteral(
		  "Android did not answer within ten seconds; whether the cookies went "
		  "is unknown.");
		finish_clear();
	});
	QJniObject::callStaticMethod<void>(k_cls, "clearCookiesAndSiteData", "()V");
}
void android_view::announce_when_drawn(const QString &name) const {
	QJniObject::callStaticMethod<void>(k_cls, "announceWhenDrawn", "(JLjava/lang/String;)V",
	                                   jlong(m_id),
	                                   QJniObject::fromString(name).object<jstring>());
}

void android_view::enable_store_demo() {
	QJniObject::callStaticMethod<void>(k_cls, "enableStoreDemo", "()V");
}
#endif   // Q_OS_ANDROID
