package se.vibes.hydra.assistantprobe;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.util.Log;

// An app's own notification, posted and withdrawn on the shell's word, for
// what `cmd notification` cannot do: withdraw one, and carry a tap.
//
//   am broadcast -n se.vibes.hydra.assistantprobe/.ProbePoster -a post   --es tag T --es text X
//   am broadcast -n se.vibes.hydra.assistantprobe/.ProbePoster -a cancel --es tag T
//
// With `--es group G` the notification is in group G, and a summary for G
// (tag "summary-G") is posted beside it, as a chat app does.
//
// A tap on it, or on a listener's copy that kept its intent, logs
// "pressed: the button on a notification from tapped:T".
public class ProbePoster extends BroadcastReceiver {
	@Override
	public void onReceive(Context context, Intent intent) {
		final NotificationManager nm = context.getSystemService(NotificationManager.class);
		final String tag = intent.getStringExtra("tag");
		if (tag == null)
			return;
		if ("cancel".equals(intent.getAction())) {
			nm.cancel(tag, 1);
			Log.i(ProbeAssistant.TAG, "withdrawn: " + tag);
			return;
		}
		nm.createNotificationChannel(new NotificationChannel(ProbeListener.CHANNEL, "Probe",
		                                                     NotificationManager.IMPORTANCE_DEFAULT));
		final Intent tap = new Intent(context, ProbeAction.class).putExtra("pkg", "tapped:" + tag);
		final PendingIntent pi = PendingIntent.getBroadcast(context, tag.hashCode(), tap,
		                                                    PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
		final String group = intent.getStringExtra("group");
		final Notification.Builder b = new Notification.Builder(context, ProbeListener.CHANNEL)
		  .setSmallIcon(android.R.drawable.ic_dialog_email)
		  .setContentTitle("Probe")
		  .setContentText(String.valueOf(intent.getStringExtra("text")))
		  .setContentIntent(pi);
		if (group != null)
			b.setGroup(group);
		nm.notify(tag, 1, b.build());
		if (group != null)
			nm.notify("summary-" + group, 1, new Notification.Builder(context, ProbeListener.CHANNEL)
			  .setSmallIcon(android.R.drawable.ic_dialog_email)
			  .setContentTitle("Probe summary")
			  .setContentText("new in " + group)
			  .setGroup(group)
			  .setGroupSummary(true)
			  .build());
		Log.i(ProbeAssistant.TAG, "posted: " + tag);
	}
}
