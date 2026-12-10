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

// The listener's calls and the Mark... dialog's come on this process's
// main thread; this keeps any other thread out of the one store.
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

namespace {

// The store for `where`, loaded on first use and kept: the listener's
// process lives as long as it is bound. Null, with `why`, when it cannot be
// read. Called with g_lock held.
//
// The window, in the app's other process, writes the same files: so the
// caller holds `held` -- the store's lock -- for as long as it uses what
// this returns, and what the window wrote since is read in first.
notification_store *store_at(const QString &where, std::unique_ptr<QLockFile> *held, QString *why) {
	if (!g_store || !g_store->history_path.startsWith(where))
		g_store = std::make_unique<notification_store>(where);
	*held = g_store->lock(why);
	if (!*held || !g_store->refresh(why))
		return nullptr;
	return g_store.get();
}

jstring answer(JNIEnv *env, const QJsonObject &o) {
	return to_java(env, QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact)));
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
	std::unique_ptr<QLockFile> held;
	notification_store *s = store_at(from_java(env, dir), &held, &why);
	if (!s)
		return answer(env, QJsonObject{ { "error", why } });
	const QJsonObject given = QJsonDocument::fromJson(from_java(env, record).toUtf8()).object();
	const notification_record n = notification_record::from_json(given);
	notification_history::added how = notification_history::added::same;
	const notification_verdict v = notification_sort(*s, n, QDateTime::currentMSecsSinceEpoch(), &how);
	bool ok = false;
	s->settle(false, &why, &ok);
	// Nothing learned from one already seen (an update of an ongoing one,
	// most often), so the state is as it was: not rewritten each time.
	if (ok && how != notification_history::added::same)
		ok = s->save_state(&why);
	QJsonObject out{ { "act", QString::fromLatin1(notification_action_word(v.act)) },
		             { "reason", v.reason },
		             { "id", notification_history::content_id(n) } };
	if (!ok)
		out.insert("error", why);
	return answer(env, out);
}

// A mark from the button on a reposted notification: `id` is its history
// id, `what` and `reach` the words `--mark-notification` takes. Answers the
// verdict it now gets, `{"act", "reason"}`, or `{"error"}`.
extern "C" JNIEXPORT jstring JNICALL
Java_se_vibes_hydra_NotificationSorter_markNative(JNIEnv *env, jclass, jstring dir, jstring id, jstring what,
                                                  jstring reach) {
	QMutexLocker hold(&g_lock);
	QString why;
	std::unique_ptr<QLockFile> held;
	notification_store *s = store_at(from_java(env, dir), &held, &why);
	if (!s)
		return answer(env, QJsonObject{ { "error", why } });
	const notification_entry *e = s->history.find(from_java(env, id));
	if (!e)
		return answer(env, QJsonObject{ { "error", QStringLiteral("no such notification in the history") } });
	if (!notification_apply_mark(s->filter, e->record, from_java(env, what), from_java(env, reach)))
		return answer(env, QJsonObject{ { "error", QStringLiteral("no such mark") } });
	if (!s->save_state(&why))
		return answer(env, QJsonObject{ { "error", why } });
	const notification_verdict v = s->filter.judge(e->record);
	return answer(env, QJsonObject{ { "act", QString::fromLatin1(notification_action_word(v.act)) },
	                                { "reason", v.reason } });
}

// What the person did with a copy without marking it -- tapped it
// (`opened`) or swiped it away (`dismissed`) -- taught to the learner, more
// weakly than a mark (notification_filter::seen). Answers `{}` or
// `{"error"}`.
extern "C" JNIEXPORT jstring JNICALL
Java_se_vibes_hydra_NotificationSorter_seenNative(JNIEnv *env, jclass, jstring dir, jstring id, jstring what) {
	QMutexLocker hold(&g_lock);
	QString why;
	std::unique_ptr<QLockFile> held;
	notification_store *s = store_at(from_java(env, dir), &held, &why);
	if (!s)
		return answer(env, QJsonObject{ { "error", why } });
	const notification_entry *e = s->history.find(from_java(env, id));
	if (!e)
		return answer(env, QJsonObject{ { "error", QStringLiteral("no such notification in the history") } });
	const QString w = from_java(env, what);
	if (w == QLatin1String("opened"))
		s->filter.seen(e->record, notification_seen::opened);
	else if (w == QLatin1String("dismissed"))
		s->filter.seen(e->record, notification_seen::dismissed);
	else
		return answer(env, QJsonObject{ { "error", QStringLiteral("opened or dismissed") } });
	if (!s->save_state(&why))
		return answer(env, QJsonObject{ { "error", why } });
	return answer(env, QJsonObject{});
}

#endif  // Q_OS_ANDROID
