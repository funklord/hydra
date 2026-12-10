// **The phone's listener asks here what to do with each notification.**
// `NotificationSorter.java` is bound by the system, in this app's process,
// whether or not the browser's window was ever opened; it hands each posted
// notification over as `notification_record`'s JSON and is answered with a
// verdict. One rule engine, the one the desktop tests: Android apps cannot
// share data without hacks that cost more than they save, so the listener
// lives in this package (holder, 2026-12-10).
//
// `<QtGlobal>` first, for the reason `android_downloads.cpp` gives.
#include <QtGlobal>
#ifdef Q_OS_ANDROID

#include "notification_filter.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>

#include <jni.h>

#include <memory>

namespace {

// The listener's calls come on the app's main thread, the browser's from
// Qt's; one lock keeps them from writing the store at once.
QMutex g_lock;
std::unique_ptr<notification_store> g_store;

QString from_java(JNIEnv *env, jstring s) {
	if (!s)
		return QString();
	const jchar *chars = env->GetStringChars(s, nullptr);
	const QString out = QString::fromUtf16(reinterpret_cast<const char16_t *>(chars), env->GetStringLength(s));
	env->ReleaseStringChars(s, chars);
	return out;
}

jstring to_java(JNIEnv *env, const QString &s) {
	return env->NewString(reinterpret_cast<const jchar *>(s.utf16()), jsize(s.size()));
}

}  // namespace

// `dir` is the app's files directory, from Java: `QStandardPaths` asks Qt's
// Android context, which is not set until the activity starts Qt, and the
// listener runs without it. Answers `{"act": "loud|leave|hide", "reason":
// ..., "id": ...}`, or `{"error": ...}` when the store cannot be read or
// written -- and then the listener leaves the notification alone.
extern "C" JNIEXPORT jstring JNICALL
Java_se_vibes_hydra_NotificationSorter_sortNative(JNIEnv *env, jclass, jstring dir, jstring record) {
	QMutexLocker hold(&g_lock);
	QString why;
	const QString where = from_java(env, dir);
	if (!g_store || g_store->history_path.isEmpty() || !g_store->history_path.startsWith(where)) {
		auto s = std::make_unique<notification_store>(where);
		if (!s->load(&why))
			return to_java(env, QString::fromUtf8(QJsonDocument(QJsonObject{ { "error", why } }).toJson(QJsonDocument::Compact)));
		g_store = std::move(s);
	}
	const QJsonObject given = QJsonDocument::fromJson(from_java(env, record).toUtf8()).object();
	const notification_record n = notification_record::from_json(given);
	const notification_verdict v = notification_sort(*g_store, n, QDateTime::currentMSecsSinceEpoch());
	bool ok = false;
	g_store->settle(false, &why, &ok);
	if (ok)
		ok = g_store->save_state(&why);
	QJsonObject out{ { "act", QString::fromLatin1(notification_action_word(v.act)) },
		             { "reason", v.reason },
		             { "id", notification_history::content_id(n) } };
	if (!ok)
		out.insert("error", why);
	return to_java(env, QString::fromUtf8(QJsonDocument(out).toJson(QJsonDocument::Compact)));
}

#endif  // Q_OS_ANDROID
