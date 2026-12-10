package se.vibes.hydra.assistantprobe;

import android.app.Notification;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.Intent;
import android.graphics.drawable.Icon;
import android.os.Bundle;
import android.service.notification.Adjustment;
import android.service.notification.NotificationAssistantService;
import android.service.notification.StatusBarNotification;
import android.util.Log;

import java.util.ArrayList;

// Three questions, each answered in logcat under "hydraprobe":
//   bound      is an ordinary app's assistant bound at all?
//   enqueued   does it see other apps' notifications before they show?
//   adjusted   are a button added and an importance lowered honoured?
// Only the package of each notification is logged, never what it says.
public class ProbeAssistant extends NotificationAssistantService {
	static final String TAG = "hydraprobe";
	static final String QUIET = "hydra-probe-quiet";

	@Override
	public void onListenerConnected() {
		Log.i(TAG, "bound: connected as the assistant");
	}

	@Override
	public Adjustment onNotificationEnqueued(StatusBarNotification sbn) {
		try {
			Log.i(TAG, "enqueued: " + sbn.getPackageName());
			Bundle signals = new Bundle();
			Intent tap = new Intent(this, ProbeAction.class).putExtra("pkg", sbn.getPackageName());
			PendingIntent pi = PendingIntent.getBroadcast(this, sbn.getKey().hashCode(), tap,
			                                              PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
			Notification.Action action = new Notification.Action.Builder(
			  Icon.createWithResource(this, android.R.drawable.ic_menu_info_details), "Hydra probe", pi)
			  .setContextual(true).build();
			ArrayList<Notification.Action> actions = new ArrayList<>();
			actions.add(action);
			signals.putParcelableArrayList(Adjustment.KEY_CONTEXTUAL_ACTIONS, actions);
			// Only the probe's own test notifications are quieted.
			CharSequence text = sbn.getNotification().extras.getCharSequence(Notification.EXTRA_TEXT);
			if (text != null && text.toString().contains(QUIET)) {
				signals.putInt(Adjustment.KEY_IMPORTANCE, NotificationManager.IMPORTANCE_MIN);
				Log.i(TAG, "adjusted: asking importance MIN for a probe notification");
			}
			Adjustment a = new Adjustment(sbn.getPackageName(), sbn.getKey(), signals, "Hydra probe", sbn.getUser());
			Log.i(TAG, "adjusted: returned a button for " + sbn.getPackageName());
			return a;
		} catch (Throwable t) {
			Log.e(TAG, "failed: " + t);
			return null;
		}
	}

	@Override
	public void onNotificationSnoozedUntilContext(StatusBarNotification sbn, String snoozeCriterionId) {
	}

	@Override
	public void onNotificationPosted(StatusBarNotification sbn) {
	}
}
