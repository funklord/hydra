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

#include "android_intents.h"

#include <QCoreApplication>
#include <QJniEnvironment>
#include <QJniObject>

namespace {

const char *k_cls = "se/vibes/hydra/HydraIntents";

}  // namespace

namespace android_intents {

bool open_media(const QUrl &url, const QString &mime, QString *error) {
	if (!url.isValid()) {
		if (error)
			*error = "Nothing to play.";
		return false;
	}

	const jboolean ok = QJniObject::callStaticMethod<jboolean>(
	  k_cls, "openMedia",
	  "(Landroid/app/Activity;Ljava/lang/String;Ljava/lang/String;)Z",
	  QNativeInterface::QAndroidApplication::context().object(),
	  QJniObject::fromString(url.toString()).object<jstring>(),
	  QJniObject::fromString(mime).object<jstring>());

	// A missing class throws rather than returning, so the exception state is
	// the answer to "is the Java side even in this APK".
	if (QJniEnvironment().checkAndClearExceptions()) {
		if (error)
			*error = "This build has no Android intent helper.";
		return false;
	}
	if (ok == JNI_FALSE) {
		if (error)
			*error = "No app on this device offered to open the stream.";
		return false;
	}
	return true;
}

bool open_externally(const QUrl &url, QString *error) {
	if (!url.isValid() || url.scheme().startsWith("about")) {
		if (error)
			*error = "There is no address to hand over.";
		return false;
	}

	const jboolean ok = QJniObject::callStaticMethod<jboolean>(
	  k_cls, "openExternally",
	  "(Landroid/app/Activity;Ljava/lang/String;)Z",
	  QNativeInterface::QAndroidApplication::context().object(),
	  QJniObject::fromString(url.toString()).object<jstring>());

	if (QJniEnvironment().checkAndClearExceptions()) {
		if (error)
			*error = "This build has no Android intent helper.";
		return false;
	}
	if (ok == JNI_FALSE) {
		// Worth distinguishing from the media case: there, nothing could play a
		// stream; here, nothing claims the address at all, which on a bare
		// emulator image means no browser and no app for that site.
		if (error)
			*error = "No app on this device offered to open that address.";
		return false;
	}
	return true;
}

QString take_view_url() {
	const QJniObject url = QJniObject::callStaticObjectMethod(
	  k_cls, "takeViewUrl", "(Landroid/app/Activity;)Ljava/lang/String;",
	  QNativeInterface::QAndroidApplication::context().object());
	return url.isValid() ? url.toString() : QString();
}

void hide_status_bar() {
	QJniObject::callStaticMethod<void>(
	  k_cls, "hideStatusBar", "(Landroid/app/Activity;)V",
	  QNativeInterface::QAndroidApplication::context().object());
}

void serve_phone_link(bool on) {
	QJniObject::callStaticMethod<void>(
	  k_cls, "servePhoneLink", "(Landroid/app/Activity;Z)V",
	  QNativeInterface::QAndroidApplication::context().object(), jboolean(on));
	if (QJniEnvironment().checkAndClearExceptions())
		qWarning("the link to a computer could not be turned %s", on ? "on" : "off");
}

void set_pinned(bool on) {
	QJniObject::callStaticMethod<void>(
	  k_cls, "setPinned", "(Landroid/app/Activity;Z)V",
	  QNativeInterface::QAndroidApplication::context().object(), jboolean(on));
}

QString store_view() {
	const QJniObject v = QJniObject::callStaticObjectMethod(
	  k_cls, "storeView", "(Landroid/app/Activity;)Ljava/lang/String;",
	  QNativeInterface::QAndroidApplication::context().object());
	return v.isValid() ? v.toString() : QString();
}

}  // namespace android_intents
#endif   // Q_OS_ANDROID
