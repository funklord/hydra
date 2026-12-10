package se.vibes.hydra.assistantprobe;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.util.Log;

// The probe's button, pressed: proof that a button the assistant added
// reaches this app.
public class ProbeAction extends BroadcastReceiver {
	@Override
	public void onReceive(Context context, Intent intent) {
		Log.i(ProbeAssistant.TAG, "pressed: the button on a notification from " + intent.getStringExtra("pkg"));
	}
}
