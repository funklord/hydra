package se.vibes.hydra;

import android.Manifest;
import android.app.Activity;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.telephony.PhoneNumberUtils;
import android.util.Log;
import android.view.Gravity;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.util.Locale;

/**
 * **Call this number?** -- the one question a number clicked on the computer
 * becomes here (project.md #phone-call-link). Call places the call, with no
 * dialler between (holder, 2026-12-16: "A single calling prompt is ok").
 *
 * A heads-up notification while the phone is in use; over the lock screen,
 * or with the screen off, this activity, by a full-screen intent, as an
 * incoming call is shown. A newer number takes the older one's place, so
 * nothing a page does can pile them up, and it goes by itself after a minute.
 *
 * Without Android's permission to place calls, Call opens the dialler with
 * the number in it, which needs none. So it does for an emergency number,
 * which Android lets no app call.
 */
public final class CallPrompt extends Activity {
	private static final String CHANNEL = "hydra.call", EXTRA_NUMBER = "number";
	private static final int NOTIFICATION = 0x63616c6c;
	private static final long MOST_MS = 60000;
	// The one on screen, if one is: both run in the sorter's process.
	private static volatile CallPrompt s_shown;

	private final Handler m_main = new Handler(Looper.getMainLooper());

	@Override
	protected void onDestroy() {
		m_main.removeCallbacksAndMessages(null);
		super.onDestroy();
	}

	static void ask(Context app, String number) {
		// Checked again where it matters: the number came from a web page.
		if (!number.matches("\\+?[0-9]{3,20}")) {
			Log.w(PhoneLink.TAG, "no telephone number in what was asked; nothing shown");
			return;
		}
		final NotificationManager nm = app.getSystemService(NotificationManager.class);
		if (!nm.areNotificationsEnabled()) {
			Log.w(PhoneLink.TAG, "a computer asked to call, and Hydra's notifications are off: nothing can be shown");
			return;
		}
		final NotificationChannel ch = new NotificationChannel(CHANNEL, "Calls from your computer",
		                                                       NotificationManager.IMPORTANCE_HIGH);
		ch.setDescription("Asks whether to call a number clicked in Hydra on your computer.");
		nm.createNotificationChannel(ch);
		// **One number asked about at a time**, wherever it shows. With the
		// question already filling the screen, Android puts a second one up as
		// a banner over it, and the two named different numbers (measured,
		// API 35). So the one on screen takes the new number instead.
		final CallPrompt shown = s_shown;
		if (shown != null) {
			nm.cancel(NOTIFICATION);
			shown.runOnUiThread(() -> {
				shown.setIntent(new Intent(shown.getIntent()).putExtra(EXTRA_NUMBER, number));
				shown.show();
			});
			Log.i(PhoneLink.TAG, "asking whether to call, in place of the number before");
			return;
		}
		final int flags = PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE;
		final PendingIntent call = PendingIntent.getActivity(app, 1, calling(app, number), flags);
		final PendingIntent full = PendingIntent.getActivity(app, 2,
		  new Intent(app, CallPrompt.class).putExtra(EXTRA_NUMBER, number)
		    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TOP), flags);
		nm.notify(NOTIFICATION, new Notification.Builder(app, CHANNEL)
		  .setSmallIcon(android.R.drawable.ic_menu_call)
		  .setContentTitle("Call " + shown(number) + "?")
		  .setContentText("Clicked on your computer")
		  .setCategory(Notification.CATEGORY_CALL)
		  .setContentIntent(full)
		  .setFullScreenIntent(full, true)
		  .addAction(new Notification.Action.Builder(null, "Call", call).build())
		  .setAutoCancel(true)
		  .setTimeoutAfter(MOST_MS)
		  .build());
		Log.i(PhoneLink.TAG, "asking whether to call");
	}

	private static String shown(String number) {
		final String pretty = PhoneNumberUtils.formatNumber(number, Locale.getDefault().getCountry());
		return pretty == null ? number : pretty;
	}

	private static Intent calling(Context c, String number) {
		final boolean may = c.checkSelfPermission(Manifest.permission.CALL_PHONE) == PackageManager.PERMISSION_GRANTED
		                    && !PhoneNumberUtils.isEmergencyNumber(number);
		return new Intent(may ? Intent.ACTION_CALL : Intent.ACTION_DIAL, Uri.fromParts("tel", number, null))
		  .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
	}

	@Override
	protected void onCreate(Bundle saved) {
		super.onCreate(saved);
		if (Build.VERSION.SDK_INT >= 27) {
			setShowWhenLocked(true);
			setTurnScreenOn(true);
		}
		show();
	}

	@Override
	protected void onNewIntent(Intent i) {
		super.onNewIntent(i);
		setIntent(i);
		show();
	}

	@Override
	protected void onStart() {
		super.onStart();
		s_shown = this;
		// It asks now; the notification that brought it would ask twice.
		getSystemService(NotificationManager.class).cancel(NOTIFICATION);
	}

	@Override
	protected void onStop() {
		super.onStop();
		// Left unanswered, or the screen went off: a later number must light
		// it again, which only a new question can.
		s_shown = null;
		finish();
	}

	private void show() {
		final String number = getIntent().getStringExtra(EXTRA_NUMBER);
		if (number == null) {
			finish();
			return;
		}
		// As the notification, gone by itself after a minute unanswered.
		m_main.removeCallbacksAndMessages(null);
		m_main.postDelayed(this::finish, MOST_MS);
		final int dp = (int) getResources().getDisplayMetrics().density;
		final LinearLayout col = new LinearLayout(this);
		col.setOrientation(LinearLayout.VERTICAL);
		col.setGravity(Gravity.CENTER);
		col.setPadding(24 * dp, 24 * dp, 24 * dp, 24 * dp);
		final TextView title = new TextView(this);
		title.setText("Call " + shown(number) + "?");
		title.setTextSize(28);
		title.setGravity(Gravity.CENTER);
		final TextView from = new TextView(this);
		from.setText("Clicked on your computer");
		from.setGravity(Gravity.CENTER);
		final Button call = new Button(this), no = new Button(this);
		call.setText("Call");
		call.setTextSize(22);
		no.setText("Not now");
		final LinearLayout.LayoutParams wide = new LinearLayout.LayoutParams(
		  LinearLayout.LayoutParams.MATCH_PARENT, 72 * dp);
		wide.topMargin = 24 * dp;
		col.addView(title);
		col.addView(from);
		col.addView(call, wide);
		col.addView(no, wide);
		setContentView(col);
		call.setOnClickListener(v -> answered(calling(this, number)));
		no.setOnClickListener(v -> answered(null));
	}

	private void answered(Intent call) {
		getSystemService(NotificationManager.class).cancel(NOTIFICATION);
		if (call != null) {
			Log.i(PhoneLink.TAG, "Call was tapped: " + (Intent.ACTION_CALL.equals(call.getAction())
			                                            ? "calling" : "the dialler opens with the number"));
			startActivity(call);
		} else {
			Log.i(PhoneLink.TAG, "not now");
		}
		finish();
	}
}
