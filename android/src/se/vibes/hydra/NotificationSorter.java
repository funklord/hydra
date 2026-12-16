package se.vibes.hydra;

import android.app.Notification;
import android.app.NotificationManager;
import android.app.Person;
import android.os.Build;
import android.os.Bundle;
import android.os.Parcelable;
import android.service.notification.NotificationListenerService;
import android.service.notification.StatusBarNotification;
import android.util.Log;

import org.json.JSONArray;
import org.json.JSONObject;

/**
 * Every notification another app posts, read and handed to the filter.
 *
 * **A listener, not an assistant.** An assistant could add buttons to the
 * original notification, but binding one needs a system permission an
 * ordinary app cannot hold (measured 2026-12-10, project.md
 * #notification-android). A listener is granted by the person, in the
 * system's notification-access settings, or `cmd notification
 * allow_listener` over adb.
 *
 * **In this package, not an app of its own** (holder, 2026-12-10): Android
 * apps cannot share data without hacks that cost more than they save, and
 * the rules, marks and history are the browser's own.
 *
 * **The filter is the C++ one the desktop tests**, in the app's library,
 * loaded here when the system binds this service -- which it does whether
 * or not the browser's window was ever opened.
 *
 * **What it does with the verdict.** `hide` cancels the notification; the
 * history keeps it. `leave` and `loud` leave it as the app posted it, under
 * the app's own name (holder, 2026-12-11: "leave the originals alone, don't
 * copy"); a loud one also blinks the torch, sounds the alarm or wakes the
 * screen as the rules say (LoudAlert). A copy with a Mark... button on it was built and worked, but read
 * "Hydra" in its header whatever it stood for, since Android lets no
 * ordinary app post under another's name. A tap or a swipe on an original
 * still teaches the learner, and marking is done in the browser, Tools >
 * Notifications..., as on the desktop. Not hidden: what cannot be
 * dismissed, and a group summary, which goes only once nothing is left
 * under it.
 */
public class NotificationSorter extends NotificationListenerService {
	static final String TAG = "hydra.notifications";
	// The channels copies were posted on until 2026-12-11: taken away, so
	// the app's notification settings do not list channels nothing uses.
	static final String[] RETIRED_CHANNELS = { "hydra.sorted", "hydra.loud" };
	// The history id of each notification of another app's still posted, by
	// its key, for when the person taps or swipes it. Lost with the process:
	// one posted before the sorter started again teaches nothing when it goes.
	// The oldest is forgotten past MOST_REMEMBERED: keys of ones gone while
	// the sorter was not listening are never removed otherwise.
	private static final int MOST_REMEMBERED = 500;
	private final java.util.LinkedHashMap<String, String> m_ids = new java.util.LinkedHashMap<String, String>() {
		@Override
		protected boolean removeEldestEntry(java.util.Map.Entry<String, String> eldest) {
			return size() > MOST_REMEMBERED;
		}
	};

	private static boolean s_loaded;

	private static native String sortNative(String dir, String record);
	private static native String seenNative(String dir, String id, String what);

	// Qt names the app's library for its ABI: libhydra_x86_64.so. Loading it
	// pulls in Qt's own libraries through the linker, as the activity's
	// loader would; if the activity has already loaded it this is a no-op.
	private static synchronized boolean load() {
		if (s_loaded)
			return true;
		for (String abi : Build.SUPPORTED_ABIS) {
			try {
				System.loadLibrary("hydra_" + abi);
				s_loaded = true;
				return true;
			} catch (UnsatisfiedLinkError e) {
				// not this ABI's; try the next
			}
		}
		Log.e(TAG, "no hydra library for " + String.join(",", Build.SUPPORTED_ABIS));
		return false;
	}

	@Override
	public void onListenerConnected() {
		final NotificationManager nm = getSystemService(NotificationManager.class);
		for (String c : RETIRED_CHANNELS)
			nm.deleteNotificationChannel(c);
		Log.i(TAG, "listening");
		// The link to Hydra on a computer, if the person turned it on: here,
		// since the system keeps this process bound with no window open.
		PhoneLink.attach(this);
	}

	// **What the person did with one, taught without a mark**: tapped is
	// wanted, swiped away one by one is not. "Clear all" says nothing about
	// any one of them, the app taking it back says nothing about the person,
	// and our own cancel of a hidden one arrives as REASON_LISTENER_CANCEL.
	@Override
	public void onNotificationRemoved(StatusBarNotification sbn, RankingMap map, int reason) {
		if (sbn.getPackageName().equals(getPackageName()))
			return;
		// Tapped, swiped or taken back by its app: its alert has been heard.
		LoudAlert.stop(sbn.getKey());
		final String id;
		synchronized (m_ids) {
			id = m_ids.remove(sbn.getKey());
		}
		final String seen = reason == REASON_CLICK ? "opened" : reason == REASON_CANCEL ? "dismissed" : null;
		if (id == null || seen == null || !load())
			return;
		final String got = seenNative(getFilesDir().getPath(), id, seen);
		if (got.contains("\"error\""))
			Log.w(TAG, "not learned from: " + got);
		else
			Log.i(TAG, seen + ": learned from");
	}

	// **An app's group summary goes when none of its group is left.** A
	// chat app posts its messages in a group under a summary ("2 new
	// messages"); hiding the messages left the summary alone in
	// the shade -- for a hidden one, a stub that said it had come
	// (measured, API 33, with the probe's grouped poster). So after each
	// notification of a group, and when a summary arrives after its
	// children, a clearable summary with no child still posted is
	// cancelled.
	//
	// **`gone` is a key just cancelled, and not counted.** cancelNotification
	// is handed to the system to do later, so the original this listener has
	// just taken down is still among the active ones when asked at once, and
	// read as "a child still posted": the summary stayed, every time, on API
	// 33 (2026-12-11, notification_no_loss.sh, two runs out of two).
	private void drop_orphan_summary(StatusBarNotification sbn, String gone) {
		final String group = sbn.getGroupKey();
		if (group == null || !sbn.isGroup())
			return;
		final StatusBarNotification[] active;
		try {
			active = getActiveNotifications();
		} catch (SecurityException e) {
			return;   // not bound just now
		}
		if (active == null)
			return;
		StatusBarNotification summary = null;
		for (StatusBarNotification s : active) {
			if (!group.equals(s.getGroupKey()) || s.getKey().equals(gone))
				continue;
			if ((s.getNotification().flags & Notification.FLAG_GROUP_SUMMARY) == 0)
				return;   // a child still posted: the summary stands for it
			summary = s;
		}
		if (summary != null && summary.isClearable()) {
			cancelNotification(summary.getKey());
			Log.i(TAG, "summary with nothing left under it: cancelled");
		}
	}

	@Override
	public void onNotificationPosted(StatusBarNotification sbn) {
		if (sbn.getPackageName().equals(getPackageName()))
			return;   // the browser's own
		if (!load())
			return;
		final long started = System.nanoTime();
		try {
			final JSONObject verdict =
			  new JSONObject(sortNative(getFilesDir().getPath(), record(sbn).toString()));
			final long us = (System.nanoTime() - started) / 1000;
			if (verdict.has("error")) {
				// Not read, or not kept: leave it as the app posted it rather
				// than act on a verdict nothing remembers.
				Log.w(TAG, "left alone: " + verdict.optString("error"));
				return;
			}
			Log.i(TAG, verdict.optString("act") + " " + sbn.getPackageName() + " ("
			  + verdict.optString("reason") + ") in " + us + " us");
			final String act = verdict.optString("act");
			final boolean hidden = act.equals("hide") && sbn.isClearable()
			  && (sbn.getNotification().flags & Notification.FLAG_GROUP_SUMMARY) == 0;
			synchronized (m_ids) {
				if (hidden)
					m_ids.remove(sbn.getKey());
				else
					m_ids.put(sbn.getKey(), verdict.optString("id"));
			}
			if (hidden)
				cancelNotification(sbn.getKey());
			// Once for what it says: an update with the same words, as an
			// ongoing one posts, does not start it again.
			final int alert = verdict.optInt("alert");
			if (act.equals("loud") && alert != 0 && verdict.optBoolean("new"))
				LoudAlert.start(this, sbn.getKey(), alert, sbn.getNotification().color, label(sbn));
			// A hidden one was just cancelled, and is not a child still posted.
			drop_orphan_summary(sbn, hidden ? sbn.getKey() : null);
		} catch (Throwable t) {
			Log.e(TAG, "failed: " + t);
		}
	}

	// The app's name as the launcher shows it, for the loud frame and the
	// list's bold line; the package when it has none. The ApplicationInfo the system puts in every
	// notification's extras first, since asking for another package's needs
	// it to be visible to this one (Android 11 on), which it may not be.
	private String label(StatusBarNotification sbn) {
		final String pkg = sbn.getPackageName();
		try {
			final android.content.pm.PackageManager pm = getPackageManager();
			final Object ai = sbn.getNotification().extras.getParcelable("android.appInfo");
			if (ai instanceof android.content.pm.ApplicationInfo)
				return pm.getApplicationLabel((android.content.pm.ApplicationInfo) ai).toString();
			return pm.getApplicationLabel(pm.getApplicationInfo(pkg, 0)).toString();
		} catch (Exception e) {
			return pkg;
		}
	}

	// The template's short name, MediaStyle or MessagingStyle; a player
	// that drew its own still has a media session. What tells a status --
	// a song, a download -- from news (notification_record::is_status).
	private static String style(Bundle x) {
		final String t = x.getString(Notification.EXTRA_TEMPLATE);
		if (t != null && !t.isEmpty())
			return t.substring(Math.max(t.lastIndexOf('$'), t.lastIndexOf('.')) + 1);
		return x.containsKey(Notification.EXTRA_MEDIA_SESSION) ? "MediaStyle" : "";
	}

	private static String text(Bundle b, String key) {
		final CharSequence s = b.getCharSequence(key);
		return s == null ? "" : s.toString();
	}

	// The fields of notification_record::to_json, read from the notification.
	private JSONObject record(StatusBarNotification sbn) throws org.json.JSONException {
		final Notification n = sbn.getNotification();
		final Bundle x = n.extras;
		final JSONObject o = new JSONObject();
		o.put("key", sbn.getKey());
		o.put("package", sbn.getPackageName());
		final String app = label(sbn);
		if (!app.equals(sbn.getPackageName()))
			o.put("app", app);
		o.put("channel", n.getChannelId() == null ? "" : n.getChannelId());
		o.put("category", n.category == null ? "" : n.category);
		final String style = style(x);
		if (!style.isEmpty())
			o.put("style", style);
		o.put("title", text(x, Notification.EXTRA_TITLE));
		o.put("text", text(x, Notification.EXTRA_TEXT));
		o.put("big_text", text(x, Notification.EXTRA_BIG_TEXT));
		o.put("sub_text", text(x, Notification.EXTRA_SUB_TEXT));
		o.put("conversation", text(x, Notification.EXTRA_CONVERSATION_TITLE));
		final JSONArray messages = new JSONArray();
		final Parcelable[] ms = x.getParcelableArray(Notification.EXTRA_MESSAGES);
		if (ms != null)
			for (Parcelable p : ms) {
				if (!(p instanceof Bundle))
					continue;
				final Bundle m = (Bundle) p;
				String from = text(m, "sender");
				final Object person = m.getParcelable("sender_person");
				if (from.isEmpty() && person instanceof Person && ((Person) person).getName() != null)
					from = ((Person) person).getName().toString();
				messages.put(new JSONObject().put("from", from).put("text", text(m, "text")));
			}
		o.put("messages", messages);
		o.put("when", (double) n.when);
		final Ranking r = new Ranking();
		if (getCurrentRanking() != null && getCurrentRanking().getRanking(sbn.getKey(), r))
			o.put("importance", r.getImportance());
		o.put("ongoing", sbn.isOngoing() || !sbn.isClearable()
		  || (n.flags & Notification.FLAG_FOREGROUND_SERVICE) != 0);
		o.put("summary", (n.flags & Notification.FLAG_GROUP_SUMMARY) != 0);
		return o;
	}
}
