package se.vibes.hydra;

import android.app.KeyguardManager;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.graphics.Color;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CameraManager;
import android.media.AudioAttributes;
import android.media.AudioManager;
import android.media.Ringtone;
import android.media.RingtoneManager;
import android.net.Uri;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.PowerManager;
import android.os.VibrationAttributes;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.os.VibratorManager;
import android.provider.Settings;
import android.util.Log;

/**
 * **What a loud notification does on the phone, beyond its own sound**
 * (holder, 2026-12-11: "loud should flash the torch and play an alarm as an
 * option, and screen"). The flags are notification_filter.h's
 * `notification_alert`, decided by the rules:
 *
 *   TORCH   the camera's lamp strobes: two flashes of 40 ms every second
 *           and a half, 5% of the time lit where it was half (holder,
 *           2026-12-13: "the blinking of camera flash uses a lot of energy,
 *           can we minimize the on time to a strobe?"). At full strength
 *           where the phone can set one, since a short flash is seen by
 *           how bright it is. Needs no permission.
 *   TONE    the alarm tone, looping, on the alarm stream, which the ringer
 *           switch does not silence; its volume is the alarm volume.
 *   CHIME   the notification sound, once, on the alarm stream too, so a
 *           phone whose notification volume is down still sounds it.
 *   VIBRATE a short double buzz; with TONE, a long buzz every 1.2 s, as an
 *           alarm clock does. As an alarm vibrates (holder, 2026-12-15: "we
 *           need to add vibration"), so it is felt with the phone's own
 *           notification vibration switched off -- which is the point: the
 *           phone's notifications can be silent, and only Hydra's loud ones
 *           heard and felt (#notification-tiers).
 *
 * **Without the tone it is a normal notification's** -- the `audible` tier
 * (holder, 2026-12-15: "the other tier is for normal audible/vibrating
 * notifications"): the chime and the buzz follow the phone's sound mode,
 * the buzz alone on vibrate, nothing on silent or in Do Not Disturb. With
 * the tone it is a highlight's, and nothing quiets it but an answer.
 *   SCREEN  with the phone locked or its screen off, a black screen with a
 *           coloured frame pulsing round its edge, the notification's own
 *           colour (EdgeFrame; holder, 2026-12-13: "blink the oled display
 *           too with a bright coloured frame like on note9"). Black is
 *           off on an OLED, so it costs little; a tap on it goes to the
 *           notification. Where Android will not let it be shown, the
 *           screen is only woken, showing the notification where it is.
 *
 * **One at a time, until it is answered**: tapping, swiping or the app
 * taking back the notification that started it stops it (`stop(key)`), and
 * so does time passing -- nobody has to find a phone to make it quiet:
 * five minutes with the tone (an alarm), a minute with the torch or the
 * frame, and ten seconds for a chime or a buzz alone.
 * A second loud one while one runs takes its place.
 *
 * **The original is not copied** (holder, 2026-12-11): the screen is woken,
 * not drawn on, so what shows is the app's own notification on the lock
 * screen or as it comes in.
 *
 * Runs on the main thread of whichever process calls it -- the listener's,
 * or the window's for Try.
 */
public final class LoudAlert {
	static final String TAG = "hydra.notifications";
	public static final int TORCH = 1, TONE = 2, SCREEN = 4, VIBRATE = 8, CHIME = 16;
	static final long MOST_MS = 60_000;
	static final long ALARM_MOST_MS = 5 * 60_000;
	static final long BRIEF_MS = 10_000;
	// Off, on, off, on: a highlight's buzz, once.
	static final long[] HIGHLIGHT_BUZZ_MS = { 0, 180, 120, 180 };
	// Off, on, repeated from the start: an alarm's, until it ends.
	static final long[] ALARM_BUZZ_MS = { 0, 700, 500 };
	// The strobe: lit, dark, lit, dark -- 80 ms of 1500.
	static final long[] STROBE_MS = { 40, 90, 40, 1330 };
	static final String FRAME_CHANNEL = "loud_frame";
	static final int FRAME_NOTIFICATION = 0x4c4f5544;   // "LOUD"
	// Sent to the frame when the alert ends, and by it when it is tapped.
	static final String ACTION_END = "se.vibes.hydra.LOUD_END";
	static final String ACTION_ANSWERED = "se.vibes.hydra.LOUD_ANSWERED";

	private static final Handler s_main = new Handler(Looper.getMainLooper());
	private static String s_key;          // the notification it is for
	private static Ringtone s_tone;
	private static Ringtone s_chime;
	private static Vibrator s_vibrator;
	private static String s_torch;        // the camera whose lamp it blinks
	private static int s_step;            // where in STROBE_MS
	private static int s_strength;        // the torch's strongest level, 0 for plain on
	private static PowerManager.WakeLock s_wake;
	private static Context s_app;
	private static boolean s_framed;      // a frame was asked for
	private static BroadcastReceiver s_answered;

	private LoudAlert() {}

	// Starts the alert for the notification `key`, on the main thread.
	public static void start(final Context context, final String key, final int alert) {
		start(context, key, alert, 0, "");
	}

	// The same, with the colour and the name the frame shows: the
	// notification's own colour, 0 for none, and the app's name.
	public static void start(final Context context, final String key, final int alert, final int color,
	                         final String label) {
		final Context app = context.getApplicationContext();
		s_main.post(() -> begin(app, key, alert, color, label));
	}

	// Stops it, if it is the one for `key`; null stops whatever runs.
	public static void stop(final String key) {
		s_main.post(() -> {
			if (s_key != null && (key == null || key.equals(s_key)))
				end("answered");
		});
	}

	private static final Runnable s_timeout = () -> end("its time ran out");

	private static final Runnable s_blink = new Runnable() {
		@Override
		public void run() {
			if (s_torch == null)
				return;
			final int step = s_step;
			s_step = (s_step + 1) % STROBE_MS.length;
			if (!torch(step % 2 == 0))
				return;
			s_main.postDelayed(this, STROBE_MS[step]);
		}
	};

	private static CameraManager s_cameras;

	private static boolean torch(boolean on) {
		try {
			if (on && s_strength > 1 && Build.VERSION.SDK_INT >= 33)
				s_cameras.turnOnTorchWithStrengthLevel(s_torch, s_strength);
			else
				s_cameras.setTorchMode(s_torch, on);
			return true;
		} catch (Exception e) {
			// In use by the camera app, or gone: no lamp this time.
			Log.w(TAG, "loud: the torch would not " + (on ? "light" : "go out") + ": " + e);
			s_torch = null;
			return false;
		}
	}

	private static void begin(Context app, String key, int alert, int color, String label) {
		if (s_key != null)
			end("another took its place");
		s_key = key;
		s_app = app;
		final StringBuilder did = new StringBuilder();
		if ((alert & TORCH) != 0) {
			s_cameras = app.getSystemService(CameraManager.class);
			s_torch = lamp(s_cameras);
			if (s_torch == null) {
				did.append(" torch(none)");
			} else {
				s_strength = strength(s_cameras, s_torch);
				s_step = 0;
				s_blink.run();
				did.append(" torch(strobe").append(s_strength > 1 ? ", level " + s_strength : "").append(")");
			}
		}
		if ((alert & TONE) != 0) {
			final Uri uri = tone(app);
			s_tone = uri == null ? null : RingtoneManager.getRingtone(app, uri);
			if (s_tone == null) {
				did.append(" alarm(none)");
			} else {
				s_tone.setAudioAttributes(new AudioAttributes.Builder()
				  .setUsage(AudioAttributes.USAGE_ALARM)
				  .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION)
				  .build());
				s_tone.setLooping(true);
				s_tone.play();
				did.append(" tone");
			}
		}
		// The tone says all a chime would; both would be heard at once.
		final boolean loud = (alert & TONE) != 0;
		final int mode = loud ? AudioManager.RINGER_MODE_NORMAL : sound_mode(app, did);
		if ((alert & CHIME) != 0 && s_tone == null) {
			if (mode == AudioManager.RINGER_MODE_NORMAL)
				chime(app, did);
			else
				did.append(" chime(the sound mode is ").append(mode_name(mode)).append(")");
		}
		if ((alert & VIBRATE) != 0) {
			if (mode != AudioManager.RINGER_MODE_SILENT)
				buzz(app, loud, did);
			else
				did.append(" vibrate(the sound mode is ").append(mode_name(mode)).append(")");
		}
		final boolean framed = (alert & SCREEN) != 0 && frame(app, key, color, label, did);
		if ((alert & SCREEN) != 0 && !framed) {
			final PowerManager pm = app.getSystemService(PowerManager.class);
			// Deprecated for activities, which can ask for it themselves; a
			// listener has no window to ask with. TURN_SCREEN_ON is declared
			// for the releases that will want it.
			@SuppressWarnings("deprecation")
			final int how = PowerManager.SCREEN_BRIGHT_WAKE_LOCK | PowerManager.ACQUIRE_CAUSES_WAKEUP
			  | PowerManager.ON_AFTER_RELEASE;
			s_wake = pm.newWakeLock(how, "hydra:loud");
			s_wake.acquire(MOST_MS);
			did.append(" screen");
		}
		final long most = (alert & TONE) != 0 ? ALARM_MOST_MS
		                : (alert & (TORCH | SCREEN)) != 0 ? MOST_MS : BRIEF_MS;
		s_main.postDelayed(s_timeout, most);
		Log.i(TAG, "alerting:" + (did.length() == 0 ? " nothing" : did.toString()) + ", for at most "
		           + most / 1000 + " s");
	}

	// **The frame, where Android lets it be shown.** A listener running in
	// the background may not start an activity, with two ways round that:
	// "Display over other apps" granted (an exemption of its own), or a
	// full-screen intent, which Android carries out itself when the phone
	// is locked or its screen off, as an alarm clock's is -- allowed to an
	// app installed outside Play unless the person took it away (Android
	// 14 on asks NotificationManager). That one needs a notification: it
	// is silent, on a channel of its own, and gone as soon as the frame is
	// up. With the screen on and the phone unlocked, the person is looking
	// at it already, and no frame is drawn -- except for Try.
	private static boolean frame(Context app, String key, int color, String label, StringBuilder did) {
		final PowerManager pm = app.getSystemService(PowerManager.class);
		final KeyguardManager guard = app.getSystemService(KeyguardManager.class);
		final boolean looking = pm.isInteractive() && (guard == null || !guard.isKeyguardLocked());
		if (looking && !"try".equals(key)) {
			did.append(" frame(not needed: in use)");
			return false;
		}
		final Intent show = new Intent(app, EdgeFrame.class)
		  .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_NO_ANIMATION
		            | Intent.FLAG_ACTIVITY_EXCLUDE_FROM_RECENTS)
		  .putExtra(EdgeFrame.EXTRA_COLOR, bright(color))
		  .putExtra(EdgeFrame.EXTRA_LABEL, label == null ? "" : label)
		  .putExtra(EdgeFrame.EXTRA_KEY, key);
		listen_for_answer(app);
		if (looking || Settings.canDrawOverlays(app)) {
			try {
				app.startActivity(show);
				s_framed = true;
				did.append(" frame");
				return true;
			} catch (Exception e) {
				Log.w(TAG, "loud: the frame would not start: " + e);
			}
		}
		final NotificationManager nm = app.getSystemService(NotificationManager.class);
		if (nm == null || (Build.VERSION.SDK_INT >= 34 && !nm.canUseFullScreenIntent())) {
			did.append(" frame(not allowed)");
			return false;
		}
		// With Hydra's own notifications refused, the one that carries the
		// intent is dropped without a word, and nothing would wake the
		// screen (emulator, API 36: POST_NOTIFICATIONS not granted).
		if (!nm.areNotificationsEnabled()) {
			did.append(" frame(Hydra's notifications are off)");
			return false;
		}
		if (nm.getNotificationChannel(FRAME_CHANNEL) == null) {
			final NotificationChannel ch = new NotificationChannel(FRAME_CHANNEL, "Loud: the screen's frame",
			                                                       NotificationManager.IMPORTANCE_HIGH);
			ch.setDescription("Shows a loud notification's frame on a locked phone; it goes as soon as the frame is up.");
			ch.setSound(null, null);
			ch.enableVibration(false);
			ch.setShowBadge(false);
			nm.createNotificationChannel(ch);
		}
		final NotificationChannel ch = nm.getNotificationChannel(FRAME_CHANNEL);
		if (ch == null || ch.getImportance() < NotificationManager.IMPORTANCE_HIGH) {
			did.append(" frame(its channel is turned down)");
			return false;
		}
		final PendingIntent pi = PendingIntent.getActivity(app, 0, show,
		  PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
		final Notification n = new Notification.Builder(app, FRAME_CHANNEL)
		  .setSmallIcon(android.R.drawable.ic_dialog_info)
		  .setContentTitle(label == null || label.isEmpty() ? "Loud" : label)
		  .setCategory(Notification.CATEGORY_ALARM)
		  .setFullScreenIntent(pi, true)
		  .setAutoCancel(true)
		  .setTimeoutAfter(MOST_MS)
		  .build();
		try {
			nm.notify(FRAME_NOTIFICATION, n);
			s_framed = true;
			did.append(" frame(full-screen intent)");
			return true;
		} catch (Exception e) {
			Log.w(TAG, "loud: no full-screen intent: " + e);
			did.append(" frame(refused)");
			return false;
		}
	}

	// A tap on the frame ends the alert, in whichever process it runs.
	private static void listen_for_answer(Context app) {
		if (s_answered != null)
			return;
		s_answered = new BroadcastReceiver() {
			@Override
			public void onReceive(Context c, Intent i) {
				stop(i.getStringExtra(EdgeFrame.EXTRA_KEY));
			}
		};
		final IntentFilter f = new IntentFilter(ACTION_ANSWERED);
		if (Build.VERSION.SDK_INT >= 33)
			app.registerReceiver(s_answered, f, Context.RECEIVER_NOT_EXPORTED);
		else
			app.registerReceiver(s_answered, f);
	}

	// The notification's colour made bright enough to be the frame: full
	// value, some saturation; cyan when it has none.
	static int bright(int color) {
		if (color == 0 || color == Notification.COLOR_DEFAULT)
			return 0xff00e5ff;
		final float[] hsv = new float[3];
		Color.colorToHSV(color, hsv);
		if (hsv[1] < 0.15f)
			return 0xff00e5ff;   // grey or white: no colour of its own to show
		hsv[1] = Math.max(hsv[1], 0.6f);
		hsv[2] = 1f;
		return Color.HSVToColor(hsv);
	}

	private static void end(String why) {
		s_main.removeCallbacks(s_timeout);
		s_main.removeCallbacks(s_blink);
		if (s_framed && s_app != null) {
			s_app.sendBroadcast(new Intent(ACTION_END).setPackage(s_app.getPackageName()));
			final NotificationManager nm = s_app.getSystemService(NotificationManager.class);
			if (nm != null)
				nm.cancel(FRAME_NOTIFICATION);
			s_framed = false;
		}
		if (s_answered != null && s_app != null) {
			try {
				s_app.unregisterReceiver(s_answered);
			} catch (IllegalArgumentException e) {
				// not registered after all
			}
			s_answered = null;
		}
		if (s_torch != null) {
			torch(false);
			s_torch = null;
		}
		if (s_tone != null) {
			s_tone.stop();
			s_tone = null;
		}
		if (s_chime != null) {
			s_chime.stop();
			s_chime = null;
		}
		if (s_vibrator != null) {
			s_vibrator.cancel();
			s_vibrator = null;
		}
		if (s_wake != null) {
			if (s_wake.isHeld())
				s_wake.release();
			s_wake = null;
		}
		s_key = null;
		Log.i(TAG, "alert stopped: " + why);
	}

	// The sound mode a normal notification would follow: Do Not Disturb as
	// silent, else the ringer's.
	private static int sound_mode(Context app, StringBuilder did) {
		final NotificationManager nm = app.getSystemService(NotificationManager.class);
		if (nm != null && nm.getCurrentInterruptionFilter() > NotificationManager.INTERRUPTION_FILTER_ALL) {
			did.append(" (do not disturb)");
			return AudioManager.RINGER_MODE_SILENT;
		}
		final AudioManager am = app.getSystemService(AudioManager.class);
		return am == null ? AudioManager.RINGER_MODE_NORMAL : am.getRingerMode();
	}

	private static String mode_name(int mode) {
		return mode == AudioManager.RINGER_MODE_SILENT ? "silent"
		     : mode == AudioManager.RINGER_MODE_VIBRATE ? "vibrate" : "normal";
	}

	// The notification sound, once, as an alarm sounds: heard at the alarm
	// volume, whatever the notification volume or the ringer switch says.
	private static void chime(Context app, StringBuilder did) {
		Uri uri = RingtoneManager.getActualDefaultRingtoneUri(app, RingtoneManager.TYPE_NOTIFICATION);
		if (uri == null)
			uri = tone(app);
		s_chime = uri == null ? null : RingtoneManager.getRingtone(app, uri);
		if (s_chime == null) {
			did.append(" chime(none)");
			return;
		}
		s_chime.setAudioAttributes(new AudioAttributes.Builder()
		  .setUsage(AudioAttributes.USAGE_ALARM)
		  .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION)
		  .build());
		s_chime.setLooping(false);
		s_chime.play();
		did.append(" chime");
	}

	// The buzz, as an alarm's: its own intensity setting, which turning the
	// notification vibration off leaves alone. VibrationAttributes from
	// Android 13; before it the audio usage says the same.
	private static void buzz(Context app, boolean repeat, StringBuilder did) {
		final Vibrator v;
		if (Build.VERSION.SDK_INT >= 31) {
			final VibratorManager vm = app.getSystemService(VibratorManager.class);
			v = vm == null ? null : vm.getDefaultVibrator();
		} else {
			v = app.getSystemService(Vibrator.class);
		}
		if (v == null || !v.hasVibrator()) {
			did.append(" vibrate(none)");
			return;
		}
		final VibrationEffect effect = repeat ? VibrationEffect.createWaveform(ALARM_BUZZ_MS, 0)
		                                      : VibrationEffect.createWaveform(HIGHLIGHT_BUZZ_MS, -1);
		try {
			if (Build.VERSION.SDK_INT >= 33)
				v.vibrate(effect, VibrationAttributes.createForUsage(VibrationAttributes.USAGE_ALARM));
			else
				v.vibrate(effect, new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_ALARM).build());
			s_vibrator = v;
			did.append(repeat ? " vibrate(repeating)" : " vibrate");
		} catch (Exception e) {
			Log.w(TAG, "loud: the vibrator refused: " + e);
			did.append(" vibrate(refused)");
		}
	}

	// The alarm tone the person chose, else the ringtone, else the first
	// alarm tone the phone has: a phone set up with no alarm tone chosen
	// still has some (the API 36 emulator chose none, and has thirteen).
	private static Uri tone(Context app) {
		for (int type : new int[] { RingtoneManager.TYPE_ALARM, RingtoneManager.TYPE_RINGTONE }) {
			final Uri u = RingtoneManager.getActualDefaultRingtoneUri(app, type);
			if (u != null)
				return u;
		}
		try {
			final RingtoneManager tones = new RingtoneManager(app);
			tones.setType(RingtoneManager.TYPE_ALARM);
			if (tones.getCursor().getCount() > 0)
				return tones.getRingtoneUri(0);
		} catch (Exception e) {
			Log.w(TAG, "loud: no alarm tones listed: " + e);
		}
		return null;
	}

	// The torch's strongest level, where the phone lets it be set (Android
	// 13 on); 0 where it does not, and the plain on is used.
	private static int strength(CameraManager cameras, String id) {
		if (Build.VERSION.SDK_INT < 33)
			return 0;
		try {
			final Integer most = cameras.getCameraCharacteristics(id)
			  .get(CameraCharacteristics.FLASH_INFO_STRENGTH_MAXIMUM_LEVEL);
			return most == null ? 0 : most;
		} catch (Exception e) {
			return 0;
		}
	}

	// The first camera with a flash unit, the back one on every phone that
	// has one; null when none has.
	private static String lamp(CameraManager cameras) {
		try {
			for (String id : cameras.getCameraIdList()) {
				final Boolean flash = cameras.getCameraCharacteristics(id)
				  .get(CameraCharacteristics.FLASH_INFO_AVAILABLE);
				if (flash != null && flash)
					return id;
			}
		} catch (Exception e) {
			Log.w(TAG, "loud: no camera list: " + e);
		}
		return null;
	}
}
