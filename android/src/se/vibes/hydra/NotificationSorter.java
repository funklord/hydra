package se.vibes.hydra;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Person;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.drawable.Icon;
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
 * history keeps it. `leave` and `loud` cancel it and post a copy as this
 * app, with the original's own content, icon, tap and actions, and one
 * more: Mark..., which opens `NotificationMarks`. The original goes only when
 * the copy is seen posted. A copy of one left is
 * silent, since the original has already made its sound; a loud one's copy
 * is on a channel that alerts. Not touched: what cannot be dismissed, a
 * group summary, and one that already carries three actions, the most a
 * notification shows -- a copy would have to drop one of the app's own.
 */
public class NotificationSorter extends NotificationListenerService {
	static final String TAG = "hydra.notifications";
	static final String SORTED = "hydra.sorted";
	static final String LOUD   = "hydra.loud";
	// Each copy is posted with the original's key as its tag and this id, so
	// an update of the original replaces its copy and a removal finds it.
	static final int COPY = 1;
	static final int MOST_ACTIONS = 3;

	private static boolean s_loaded;

	private static native String sortNative(String dir, String record);
	private static native String markNative(String dir, String id, String what, String reach);
	private static native String seenNative(String dir, String id, String what);
	// The history id a copy stands for, kept in its extras for when it goes.
	static final String EXTRA_ID = "se.vibes.hydra.notification.id";

	// For NotificationMarks, in this process. Null when the library is
	// missing, else the verdict's JSON.
	static JSONObject mark(android.content.Context c, String id, String what, String reach) {
		if (!load())
			return null;
		try {
			return new JSONObject(markNative(c.getFilesDir().getPath(), id, what, reach));
		} catch (org.json.JSONException e) {
			return null;
		}
	}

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
		// No sound and no vibration: the original made them before it was
		// replaced, and the copy would make them twice.
		final NotificationChannel sorted =
		  new NotificationChannel(SORTED, "Other apps' notifications", NotificationManager.IMPORTANCE_DEFAULT);
		sorted.setDescription("Copies of other apps' notifications, with a button to mark them.");
		sorted.setSound(null, null);
		sorted.enableVibration(false);
		nm.createNotificationChannel(sorted);
		final NotificationChannel loud =
		  new NotificationChannel(LOUD, "Highlighted notifications", NotificationManager.IMPORTANCE_HIGH);
		loud.setDescription("Other apps' notifications the rules or a highlight made loud.");
		nm.createNotificationChannel(loud);
		Log.i(TAG, "listening");
	}

	@Override
	public void onNotificationRemoved(StatusBarNotification sbn, RankingMap map, int reason) {
		if (sbn.getPackageName().equals(getPackageName())) {
			// One of our copies: tapped is wanted, swiped away one by one is
			// not -- what the learner is taught without a mark. "Clear all"
			// says nothing about any one of them, and a ban or an update from
			// here is not the person's gesture on it.
			final String id = sbn.getNotification().extras.getString(EXTRA_ID);
			final String seen = reason == REASON_CLICK ? "opened" : reason == REASON_CANCEL ? "dismissed" : null;
			if (sbn.getId() == COPY && id != null && seen != null && load()) {
				final String got = seenNative(getFilesDir().getPath(), id, seen);
				if (got.contains("\"error\""))
					Log.w(TAG, "not learned from: " + got);
				else
					Log.i(TAG, seen + ": learned from");
			}
			return;
		}
		// The app took its notification back, so its copy goes too. Our own
		// cancel arrives here as REASON_LISTENER_CANCEL and is not that.
		// **This sees only a withdrawal before the copy replaced the
		// original**: once cancelled here, the app's later cancel finds
		// nothing posted and reaches no listener, so a copy outlives a
		// message read elsewhere. Measured on the API 33 emulator with the
		// probe's poster, 2026-12-10. Snoozing the original instead, and
		// sweeping for it, was tried and is worse: an app's update of a
		// snoozed notification is swallowed, unseen by any listener and
		// silent -- a chat's next message would neither show nor sound.
		// project.md #notification-android.
		if (reason == REASON_APP_CANCEL || reason == REASON_APP_CANCEL_ALL)
			getSystemService(NotificationManager.class).cancel(sbn.getKey(), COPY);
	}

	// Who posted it, for the copy's header line, which otherwise names this
	// app alone.
	private Icon app_icon(String pkg) {
		try {
			final android.graphics.drawable.Drawable d = getPackageManager().getApplicationIcon(pkg);
			final int side = 192;
			final android.graphics.Bitmap bm =
			  android.graphics.Bitmap.createBitmap(side, side, android.graphics.Bitmap.Config.ARGB_8888);
			final android.graphics.Canvas c = new android.graphics.Canvas(bm);
			d.setBounds(0, 0, side, side);
			d.draw(c);
			return Icon.createWithBitmap(bm);
		} catch (PackageManager.NameNotFoundException e) {
			return null;
		}
	}

	private String app_label(String pkg) {
		try {
			final PackageManager pm = getPackageManager();
			return pm.getApplicationLabel(pm.getApplicationInfo(pkg, 0)).toString();
		} catch (PackageManager.NameNotFoundException e) {
			return pkg;
		}
	}

	// **An app's group summary goes when none of its group is left.** A
	// chat app posts its messages in a group under a summary ("2 new
	// messages"); hiding or copying the messages left the summary alone in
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

	private void act(StatusBarNotification sbn, String act, String id) {
		final Notification n = sbn.getNotification();
		final NotificationManager nm = getSystemService(NotificationManager.class);
		final boolean summary = (n.flags & Notification.FLAG_GROUP_SUMMARY) != 0;
		final int actions = n.actions == null ? 0 : n.actions.length;
		if (!sbn.isClearable() || summary || (actions >= MOST_ACTIONS && !act.equals("hide")))
			return;
		if (act.equals("hide")) {
			cancelNotification(sbn.getKey());
			nm.cancel(sbn.getKey(), COPY);
			return;
		}
		// The original's builder: content, style, icon, tap, delete and
		// actions as the app made them. **A group of its own**: ungrouped,
		// Android bundles every copy under "Hydra", since they are all this
		// app's -- copies of different apps' notifications in one bundle,
		// and a swipe of it dismissing them all as GROUP_SUMMARY_CANCELED,
		// so no swipe ever said which one was unwanted (measured, API 33).
		final Notification.Builder b = Notification.Builder.recoverBuilder(this, n)
		  .setChannelId(act.equals("loud") ? LOUD : SORTED)
		  .setGroup(sbn.getKey())
		  .setAutoCancel(true);
		final Bundle mine = new Bundle();
		mine.putString(EXTRA_ID, id);
		b.addExtras(mine);
		// **Where it came from.** The header's first word is the app that
		// posted, and that is this one: a substitute name (android.substName)
		// needs a system permission, and the system drops it from an ordinary
		// app's notification (measured, API 33). So the source app's name
		// goes beside it, before any sub-text of the app's own, and its icon
		// to the right when the app gave none. The small icon is already the
		// original's, from recoverBuilder.
		final String label = app_label(sbn.getPackageName());
		final CharSequence sub = n.extras.getCharSequence(Notification.EXTRA_SUB_TEXT);
		b.setSubText(sub == null || sub.length() == 0 ? label : label + " · " + sub);
		if (n.getLargeIcon() == null) {
			final Icon icon = app_icon(sbn.getPackageName());
			if (icon != null)
				b.setLargeIcon(icon);
		}
		final Intent marks = new Intent(this, NotificationMarks.class)
		  .putExtra(NotificationMarks.ID, id)
		  .putExtra(NotificationMarks.KEY, sbn.getKey())
		  .putExtra(NotificationMarks.APP, app_label(sbn.getPackageName()))
		  .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_NO_HISTORY);
		final PendingIntent pi = PendingIntent.getActivity(this, sbn.getKey().hashCode(), marks,
		  PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
		b.addAction(new Notification.Action.Builder(
		  Icon.createWithResource(this, android.R.drawable.ic_menu_sort_by_size), "Mark…", pi).build());
		// **The original goes only once the copy is seen posted**, in
		// onNotificationPosted below, never straight after notify(). The
		// system drops an app's notification without a word -- past its
		// limit of active ones, or posting faster than its rate allows --
		// and a copy that was never shown must not cost the original.
		nm.notify(sbn.getKey(), COPY, b.build());
	}

	// A copy of ours is in the shade: the original it stands for may go.
	// Its tag is the original's key; a key no longer posted is a no-op.
	private void copy_posted(StatusBarNotification sbn) {
		final String original = sbn.getTag();
		if (sbn.getId() != COPY || original == null
		    || sbn.getNotification().extras.getString(EXTRA_ID) == null)
			return;
		StatusBarNotification was = null;
		final StatusBarNotification[] active = getActiveNotifications(new String[] { original });
		if (active != null && active.length > 0)
			was = active[0];
		cancelNotification(original);
		// Its group's summary may have nothing left under it now.
		if (was != null)
			drop_orphan_summary(was, original);
	}

	@Override
	public void onNotificationPosted(StatusBarNotification sbn) {
		if (sbn.getPackageName().equals(getPackageName())) {
			// Our own: the browser's, and the copies we post.
			try {
				copy_posted(sbn);
			} catch (Throwable t) {
				Log.e(TAG, "copy seen, original kept: " + t);
			}
			return;
		}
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
			act(sbn, act, verdict.optString("id"));
			// A hidden one was just cancelled by act(), and is not a child
			// still posted.
			drop_orphan_summary(sbn, act.equals("hide") && sbn.isClearable() ? sbn.getKey() : null);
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
