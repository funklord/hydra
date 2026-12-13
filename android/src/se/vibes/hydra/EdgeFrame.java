package se.vibes.hydra;

import android.animation.ValueAnimator;
import android.app.Activity;
import android.app.NotificationManager;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.MotionEvent;
import android.view.RoundedCorner;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowManager;

/**
 * **A loud notification's frame** (holder, 2026-12-13: "blink the oled
 * display too with a bright coloured frame like on note9"): a black screen
 * with a coloured band round its edge, pulsing, the rounded corners
 * followed. Black is unlit on an OLED, so the screen costs little while it
 * shows; what it costs is the band.
 *
 * Shown over the lock screen and switching the screen on, by LoudAlert,
 * and gone when the alert ends (ACTION_END, from whichever process runs
 * it), when it is tapped -- which ends the alert too, the notification then
 * on the lock screen as the app posted it -- or after a minute.
 *
 * In the listener's process, with no Qt in it: it needs nothing of the
 * browser, and starting the browser's process to draw a frame would cost
 * more than the frame.
 */
public final class EdgeFrame extends Activity {
	static final String EXTRA_COLOR = "color", EXTRA_LABEL = "label", EXTRA_KEY = "key";
	static final long PULSE_MS = 1500;

	private final Handler m_main = new Handler(Looper.getMainLooper());
	private String m_key;
	private ValueAnimator m_pulse;

	private final BroadcastReceiver m_end = new BroadcastReceiver() {
		@Override
		public void onReceive(Context c, Intent i) {
			finish();
		}
	};

	@Override
	protected void onCreate(Bundle saved) {
		super.onCreate(saved);
		if (Build.VERSION.SDK_INT >= 27) {
			setShowWhenLocked(true);
			setTurnScreenOn(true);
		}
		final Window w = getWindow();
		w.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
		if (Build.VERSION.SDK_INT >= 28)
			w.getAttributes().layoutInDisplayCutoutMode =
			  WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
		w.getDecorView().setBackgroundColor(Color.BLACK);
		// **At the display's full brightness** (holder, 2026-12-13, on the
		// Fold3: "make it brighter"). A locked phone's screen comes on at
		// its lowest; an OLED lights only the band, so full costs little.
		final WindowManager.LayoutParams lp = w.getAttributes();
		lp.screenBrightness = WindowManager.LayoutParams.BRIGHTNESS_OVERRIDE_FULL;
		w.setAttributes(lp);

		final Intent in = getIntent();
		m_key = in.getStringExtra(EXTRA_KEY);
		final Band band = new Band(this, in.getIntExtra(EXTRA_COLOR, 0xff00e5ff), in.getStringExtra(EXTRA_LABEL));
		setContentView(band);
		// Drawn behind the bars rather than hiding them: hidden bars bring
		// up Android's "Viewing full screen" hint, a bright panel on the
		// first time, over the black (emulator, API 36, 2026-12-13).
		w.addFlags(WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS);
		w.setStatusBarColor(Color.TRANSPARENT);
		w.setNavigationBarColor(Color.TRANSPARENT);
		if (Build.VERSION.SDK_INT >= 30)
			w.setDecorFitsSystemWindows(false);

		m_pulse = ValueAnimator.ofFloat(0f, 1f, 0f);
		m_pulse.setDuration(PULSE_MS);
		m_pulse.setRepeatCount(ValueAnimator.INFINITE);
		m_pulse.addUpdateListener(a -> band.set_glow((float) a.getAnimatedValue()));
		m_pulse.start();

		final IntentFilter f = new IntentFilter(LoudAlert.ACTION_END);
		if (Build.VERSION.SDK_INT >= 33)
			registerReceiver(m_end, f, Context.RECEIVER_NOT_EXPORTED);
		else
			registerReceiver(m_end, f);
		// The notification that carried a full-screen intent has done its
		// work; it is not left in the shade as a copy of anything.
		final NotificationManager nm = getSystemService(NotificationManager.class);
		if (nm != null)
			nm.cancel(LoudAlert.FRAME_NOTIFICATION);
		m_main.postDelayed(this::finish, LoudAlert.MOST_MS);
	}

	@Override
	public boolean onTouchEvent(MotionEvent e) {
		if (e.getAction() == MotionEvent.ACTION_UP) {
			sendBroadcast(new Intent(LoudAlert.ACTION_ANSWERED).setPackage(getPackageName())
			                .putExtra(EXTRA_KEY, m_key));
			finish();
		}
		return true;
	}

	@Override
	protected void onDestroy() {
		m_main.removeCallbacksAndMessages(null);
		if (m_pulse != null)
			m_pulse.cancel();
		try {
			unregisterReceiver(m_end);
		} catch (IllegalArgumentException e) {
			// never registered
		}
		super.onDestroy();
	}

	// The band and, small in the middle, whose it is.
	private static final class Band extends View {
		private final Paint m_glow = new Paint(Paint.ANTI_ALIAS_FLAG);
		private final Paint m_line = new Paint(Paint.ANTI_ALIAS_FLAG);
		private final Paint m_text = new Paint(Paint.ANTI_ALIAS_FLAG);
		private final String m_label;
		private final float m_dp;
		private float m_level;
		private final RectF m_rect = new RectF();

		Band(Context c, int color, String label) {
			super(c);
			m_dp = c.getResources().getDisplayMetrics().density;
			m_label = label == null ? "" : label;
			m_glow.setStyle(Paint.Style.STROKE);
			m_glow.setColor(color);
			m_glow.setStrokeWidth(28 * m_dp);
			m_line.setStyle(Paint.Style.STROKE);
			m_line.setColor(color);
			m_line.setStrokeWidth(9 * m_dp);
			m_text.setColor(color);
			m_text.setTextAlign(Paint.Align.CENTER);
			m_text.setTextSize(22 * m_dp);
		}

		void set_glow(float level) {
			m_level = level;
			invalidate();
		}

		// The screen's own corner radius where Android says it (12 on),
		// else one that suits most phones.
		private float corner() {
			if (Build.VERSION.SDK_INT >= 31) {
				final WindowInsets in = getRootWindowInsets();
				final RoundedCorner rc = in == null ? null : in.getRoundedCorner(RoundedCorner.POSITION_TOP_LEFT);
				if (rc != null && rc.getRadius() > 0)
					return rc.getRadius();
			}
			return 36 * m_dp;
		}

		@Override
		protected void onDraw(Canvas canvas) {
			canvas.drawColor(Color.BLACK);
			if (m_level <= 0.01f)
				return;
			final float r = corner();
			// Full for most of each pulse, not only at its peak: the level
			// rises to 1 at 0.6 of the way and holds there.
			final int a = Math.round(255 * Math.min(1f, m_level / 0.6f));
			// A wide glow, and the bright line along the very edge.
			float half = m_glow.getStrokeWidth() / 2;
			m_rect.set(half, half, getWidth() - half, getHeight() - half);
			m_glow.setAlpha(a * 3 / 5);
			canvas.drawRoundRect(m_rect, Math.max(0, r - half), Math.max(0, r - half), m_glow);
			half = m_line.getStrokeWidth() / 2;
			m_rect.set(half, half, getWidth() - half, getHeight() - half);
			m_line.setAlpha(a);
			canvas.drawRoundRect(m_rect, Math.max(0, r - half), Math.max(0, r - half), m_line);
			if (!m_label.isEmpty()) {
				m_text.setAlpha(a);
				canvas.drawText(m_label, getWidth() / 2f, getHeight() / 3f, m_text);
			}
		}
	}
}
