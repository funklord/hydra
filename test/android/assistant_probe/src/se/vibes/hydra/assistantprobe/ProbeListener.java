package se.vibes.hydra.assistantprobe;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.Intent;
import android.graphics.drawable.Icon;
import android.service.notification.NotificationListenerService;
import android.service.notification.StatusBarNotification;
import android.util.Log;

// The listener route, answered in logcat under "hydraprobe":
//   listening  is it bound once shell grants it?
//   posted     does it see other apps' notifications?
//   wrapped    can it cancel one and repost a copy that keeps the
//              original's actions and adds its own?
// Only notifications whose text holds "hydra-probe-wrap" are touched.
public class ProbeListener extends NotificationListenerService {
	static final String WRAP = "hydra-probe-wrap";
	static final String CHANNEL = "probe";

	@Override
	public void onListenerConnected() {
		Log.i(ProbeAssistant.TAG, "listening: connected as a listener");
		NotificationManager nm = getSystemService(NotificationManager.class);
		nm.createNotificationChannel(new NotificationChannel(CHANNEL, "Probe", NotificationManager.IMPORTANCE_DEFAULT));
	}

	@Override
	public void onNotificationPosted(StatusBarNotification sbn) {
		if (sbn.getPackageName().equals(getPackageName()))
			return;
		Log.i(ProbeAssistant.TAG, "posted: " + sbn.getPackageName());
		Notification n = sbn.getNotification();
		CharSequence text = n.extras.getCharSequence(Notification.EXTRA_TEXT);
		if (text == null || !text.toString().contains(WRAP))
			return;
		try {
			cancelNotification(sbn.getKey());
			Notification.Builder b = new Notification.Builder(this, CHANNEL)
			  .setSmallIcon(android.R.drawable.ic_dialog_info)
			  .setContentTitle(n.extras.getCharSequence(Notification.EXTRA_TITLE))
			  .setContentText(text)
			  .setContentIntent(n.contentIntent);
			int kept = 0;
			if (n.actions != null)
				for (Notification.Action a : n.actions) {
					b.addAction(a);   // the original's own, reply included
					++kept;
				}
			Intent tap = new Intent(this, ProbeAction.class).putExtra("pkg", sbn.getPackageName());
			PendingIntent pi = PendingIntent.getBroadcast(this, sbn.getKey().hashCode(), tap,
			                                              PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
			b.addAction(new Notification.Action.Builder(
			  Icon.createWithResource(this, android.R.drawable.ic_menu_info_details), "Hydra probe", pi).build());
			getSystemService(NotificationManager.class).notify(sbn.getKey().hashCode(), b.build());
			Log.i(ProbeAssistant.TAG, "wrapped: cancelled and reposted with " + kept + " original action(s) and ours");
		} catch (Throwable t) {
			Log.e(ProbeAssistant.TAG, "failed: " + t);
		}
	}
}
