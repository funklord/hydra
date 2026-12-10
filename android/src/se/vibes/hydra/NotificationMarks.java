package se.vibes.hydra;

import android.app.Activity;
import android.app.AlertDialog;
import android.app.NotificationManager;
import android.os.Bundle;
import android.widget.Toast;

import org.json.JSONObject;

/**
 * The Mark... button on a copied notification: highlight, more like this,
 * less like this, or ban, for ones like it or for everything from its app.
 * The same marks and reach as the desktop's notification window and
 * `--mark-notification`, applied by the same C++ through
 * `NotificationSorter.mark`.
 *
 * **A plain Android dialog, not Qt Widgets**, for a measured reason: it
 * runs in the listener's `:sorter` process, where the store already lives,
 * and Qt cannot start in a process where the listener loaded the app's
 * library first (project.md #notification-android). Four choices in a list
 * need nothing Qt would add.
 */
public class NotificationMarks extends Activity {
	static final String ID  = "se.vibes.hydra.notification.id";
	static final String KEY = "se.vibes.hydra.notification.key";
	static final String APP = "se.vibes.hydra.notification.app";

	// What each line does: the mark's word and its reach ("" the
	// narrowest, "app" everything from the app).
	private static final String[][] CHOICES = {
		{ "highlight", "" }, { "highlight", "app" },
		{ "strengthen", "" }, { "weaken", "" },
		{ "ban", "" }, { "ban", "app" },
	};

	@Override
	protected void onCreate(Bundle saved) {
		super.onCreate(saved);
		final String id = getIntent().getStringExtra(ID);
		final String key = getIntent().getStringExtra(KEY);
		final String app = getIntent().getStringExtra(APP);
		if (id == null || key == null) {
			finish();
			return;
		}
		final String[] lines = {
			"Highlight ones like this", "Highlight everything from " + app,
			"More like this", "Less like this",
			"Ban ones like this", "Ban everything from " + app,
		};
		new AlertDialog.Builder(this)
		  .setTitle("Mark this notification")
		  .setItems(lines, (d, which) -> apply(id, key, CHOICES[which][0], CHOICES[which][1]))
		  .setOnDismissListener(d -> finish())
		  .show();
	}

	private void apply(String id, String key, String what, String reach) {
		final JSONObject v = NotificationSorter.mark(this, id, what, reach);
		if (v == null || v.has("error")) {
			Toast.makeText(this, "Not marked: " + (v == null ? "the filter is missing" : v.optString("error")),
			               Toast.LENGTH_LONG).show();
			return;
		}
		// A ban takes the copy away now; the rest change what comes next.
		if (v.optString("act").equals("hide"))
			getSystemService(NotificationManager.class).cancel(key, NotificationSorter.COPY);
		Toast.makeText(this, "Now " + v.optString("act") + ": " + v.optString("reason"), Toast.LENGTH_LONG).show();
	}
}
