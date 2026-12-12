package se.vibes.hydra;

import android.content.Context;
import android.hardware.camera2.CameraCharacteristics;
import android.hardware.camera2.CameraManager;
import android.media.AudioAttributes;
import android.media.Ringtone;
import android.media.RingtoneManager;
import android.net.Uri;
import android.os.Handler;
import android.os.Looper;
import android.os.PowerManager;
import android.util.Log;

/**
 * **What a loud notification does on the phone, beyond its own sound**
 * (holder, 2026-12-11: "loud should flash the torch and play an alarm as an
 * option, and screen"). The flags are notification_filter.h's
 * `notification_alert`, decided by the rules:
 *
 *   TORCH   the camera's lamp blinks. Needs no permission.
 *   ALARM   the alarm tone, looping, on the alarm stream, which the ringer
 *           switch does not silence; its volume is the alarm volume.
 *   SCREEN  the screen comes on, showing the notification where it is.
 *
 * **One at a time, until it is answered**: tapping, swiping or the app
 * taking back the notification that started it stops it (`stop(key)`), and
 * so does a minute passing -- nobody has to find a phone to make it quiet.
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
	public static final int TORCH = 1, ALARM = 2, SCREEN = 4;
	static final long MOST_MS = 60_000;
	static final long BLINK_MS = 250;

	private static final Handler s_main = new Handler(Looper.getMainLooper());
	private static String s_key;          // the notification it is for
	private static Ringtone s_tone;
	private static String s_torch;        // the camera whose lamp it blinks
	private static boolean s_lit;
	private static PowerManager.WakeLock s_wake;

	private LoudAlert() {}

	// Starts the alert for the notification `key`, on the main thread.
	public static void start(final Context context, final String key, final int alert) {
		final Context app = context.getApplicationContext();
		s_main.post(() -> begin(app, key, alert));
	}

	// Stops it, if it is the one for `key`; null stops whatever runs.
	public static void stop(final String key) {
		s_main.post(() -> {
			if (s_key != null && (key == null || key.equals(s_key)))
				end("answered");
		});
	}

	private static final Runnable s_timeout = () -> end("a minute passed");

	private static final Runnable s_blink = new Runnable() {
		@Override
		public void run() {
			if (s_torch == null)
				return;
			s_lit = !s_lit;
			if (!torch(s_lit))
				return;
			s_main.postDelayed(this, BLINK_MS);
		}
	};

	private static CameraManager s_cameras;

	private static boolean torch(boolean on) {
		try {
			s_cameras.setTorchMode(s_torch, on);
			return true;
		} catch (Exception e) {
			// In use by the camera app, or gone: no lamp this time.
			Log.w(TAG, "loud: the torch would not " + (on ? "light" : "go out") + ": " + e);
			s_torch = null;
			return false;
		}
	}

	private static void begin(Context app, String key, int alert) {
		if (s_key != null)
			end("another took its place");
		s_key = key;
		final StringBuilder did = new StringBuilder();
		if ((alert & TORCH) != 0) {
			s_cameras = app.getSystemService(CameraManager.class);
			s_torch = lamp(s_cameras);
			if (s_torch == null) {
				did.append(" torch(none)");
			} else {
				s_lit = false;
				s_blink.run();
				did.append(" torch");
			}
		}
		if ((alert & ALARM) != 0) {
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
				did.append(" alarm");
			}
		}
		if ((alert & SCREEN) != 0) {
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
		s_main.postDelayed(s_timeout, MOST_MS);
		Log.i(TAG, "alerting:" + (did.length() == 0 ? " nothing" : did.toString()));
	}

	private static void end(String why) {
		s_main.removeCallbacks(s_timeout);
		s_main.removeCallbacks(s_blink);
		if (s_torch != null) {
			torch(false);
			s_torch = null;
		}
		if (s_tone != null) {
			s_tone.stop();
			s_tone = null;
		}
		if (s_wake != null) {
			if (s_wake.isHeld())
				s_wake.release();
			s_wake = null;
		}
		s_key = null;
		Log.i(TAG, "alert stopped: " + why);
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
