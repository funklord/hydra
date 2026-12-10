package se.vibes.hydra;

import android.app.Notification;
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
 * or not the browser's window was ever opened. So this asks and logs; it
 * hides, reposts with buttons and alerts in later steps.
 */
public class NotificationSorter extends NotificationListenerService {
	static final String TAG = "hydra.notifications";

	private static boolean s_loaded;

	private static native String sortNative(String dir, String record);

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
		Log.i(TAG, "listening");
	}

	@Override
	public void onNotificationPosted(StatusBarNotification sbn) {
		if (sbn.getPackageName().equals(getPackageName()))
			return;   // our own: the browser's, and later the copies we post
		if (!load())
			return;
		final long started = System.nanoTime();
		try {
			final JSONObject verdict =
			  new JSONObject(sortNative(getFilesDir().getPath(), record(sbn).toString()));
			final long us = (System.nanoTime() - started) / 1000;
			if (verdict.has("error"))
				Log.w(TAG, "left alone: " + verdict.optString("error"));
			Log.i(TAG, verdict.optString("act") + " " + sbn.getPackageName() + " ("
			  + verdict.optString("reason") + ") in " + us + " us");
		} catch (Throwable t) {
			Log.e(TAG, "failed: " + t);
		}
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
		o.put("channel", n.getChannelId() == null ? "" : n.getChannelId());
		o.put("category", n.category == null ? "" : n.category);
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
