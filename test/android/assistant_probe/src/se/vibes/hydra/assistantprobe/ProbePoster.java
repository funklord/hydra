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
// (tag "summary-G") is posted beside it, as a chat app does. `--ei actions K`
// gives it K buttons, `--ez opens true` a tap that opens the date settings,
// `--ez autocancel true` one a tap takes away (as a chat app's), `--ez
// ongoing true` makes it one that cannot be swiped,
// and `--ei count N` posts N of them, tagged T-0 to T-<N-1>, as fast as the
// app can -- past the rate and the number of active notifications the
// system lets one app have, for a listener's copies to be dropped.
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
		final int count = intent.getIntExtra("count", 0);
		if (count <= 0)
			post(context, nm, intent, tag);
		else
			for (int i = 0; i < count; ++i)
				post(context, nm, intent, tag + "-" + i);
		final String group = intent.getStringExtra("group");
		if (group != null)
			nm.notify("summary-" + group, 1, new Notification.Builder(context, ProbeListener.CHANNEL)
			  .setSmallIcon(android.R.drawable.ic_dialog_email)
			  .setContentTitle("Probe summary")
			  .setContentText("new in " + group)
			  .setGroup(group)
			  .setGroupSummary(true)
			  .build());
		Log.i(ProbeAssistant.TAG, "posted: " + tag + (count > 0 ? " x" + count : ""));
	}

	private static void post(Context context, NotificationManager nm, Intent intent, String tag) {
		final Intent tap = new Intent(context, ProbeAction.class).putExtra("pkg", "tapped:" + tag);
		// `--ez opens true`: a tap opens a screen, as most apps' do -- the
		// case Android guards, since an app in the background may not start
		// an activity unless the notification's tap is what started it.
		final PendingIntent pi = intent.getBooleanExtra("opens", false)
		  ? PendingIntent.getActivity(context, tag.hashCode(),
		                              new Intent(android.provider.Settings.ACTION_DATE_SETTINGS)
		                                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK),
		                              PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT)
		  : PendingIntent.getBroadcast(context, tag.hashCode(), tap,
		                               PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_UPDATE_CURRENT);
		final String group = intent.getStringExtra("group");
		final Notification.Builder b = new Notification.Builder(context, ProbeListener.CHANNEL)
		  .setSmallIcon(android.R.drawable.ic_dialog_email)
		  .setContentTitle("Probe")
		  .setContentText(String.valueOf(intent.getStringExtra("text")))
		  .setContentIntent(pi)
		  .setOngoing(intent.getBooleanExtra("ongoing", false))
		  .setAutoCancel(intent.getBooleanExtra("autocancel", false));
		for (int i = 0; i < intent.getIntExtra("actions", 0); ++i)
			b.addAction(new Notification.Action.Builder(null, "Button " + i, pi).build());
		if (group != null)
			b.setGroup(group);
		nm.notify(tag, 1, b.build());
	}
}
