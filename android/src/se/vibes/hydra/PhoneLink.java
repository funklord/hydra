package se.vibes.hydra;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.net.ConnectivityManager;
import android.net.LinkAddress;
import android.net.LinkProperties;
import android.net.LocalSocket;
import android.net.LocalSocketAddress;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.net.NetworkRequest;
import android.os.Build;
import android.provider.Settings;
import android.util.Log;

import java.io.BufferedReader;
import java.io.File;
import java.io.IOException;
import java.io.InputStreamReader;
import java.net.Inet4Address;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.TimeUnit;

/**
 * The phone's end of the link to Hydra on a computer (project.md
 * #phone-call-link): runs hydra-link, which has fuzznet linked in, and turns
 * a number it hands over into the one question, CallPrompt.
 *
 * **In the notification sorter's process**, because Android itself holds that
 * one bound: measured on API 35 (2026-12-16), its network stays up in deep
 * Doze, where an app nothing holds timed out. No foreground service, no
 * notification that it is running, and no connection kept: the computer
 * calls when there is something to say.
 *
 * Off until the person offers this phone to a computer; on is a file,
 * `link/on`, since the window that writes it is another process.
 */
final class PhoneLink {
	static final String TAG = "hydra.link";
	private static final String ACTION = "se.vibes.hydra.PHONE_LINK", EXTRA_ON = "on";
	// One port, the same each time: what a computer looks for on the network
	// when this phone's address is another than it was.
	private static final int PORT = 26290;

	private static PhoneLink s_link;

	private final Context m_app;
	private final File m_dir, m_on;
	private Process m_process;       // guarded by this
	private boolean m_wanted;        // guarded by this
	private boolean m_forget;        // guarded by this
	private Thread m_runner;         // guarded by this; the one thread in run()
	private String m_address;        // guarded by this

	private PhoneLink(Context app) {
		m_app = app;
		m_dir = new File(app.getFilesDir(), "link");
		m_on = new File(m_dir, "on");
	}

	/** From the window: serve, or stop and forget every computer. */
	static void want(Context c, boolean on) {
		final File dir = new File(c.getFilesDir(), "link");
		if (on) {
			dir.mkdirs();
			try {
				new File(dir, "on").createNewFile();
			} catch (IOException e) {
				Log.e(TAG, "cannot be turned on: " + e);
			}
		} else if (!new File(dir, "on").delete()) {
			// Said even when the sorter is not there to hear: not started again.
			Log.i(TAG, "it was not on");
		}
		c.sendBroadcast(new Intent(ACTION).setPackage(c.getPackageName()).putExtra(EXTRA_ON, on));
	}

	/** From the sorter, when the system has bound it. */
	static synchronized void attach(Context c) {
		if (s_link != null)
			return;
		s_link = new PhoneLink(c.getApplicationContext());
		s_link.listen();
		if (s_link.m_on.exists())
			s_link.start();
	}

	private void listen() {
		final BroadcastReceiver asked = new BroadcastReceiver() {
			@Override
			public void onReceive(Context c, Intent i) {
				if (i.getBooleanExtra(EXTRA_ON, false))
					start();
				else
					new Thread(PhoneLink.this::forget, "link-forget").start();
			}
		};
		final IntentFilter f = new IntentFilter(ACTION);
		if (Build.VERSION.SDK_INT >= 33)
			m_app.registerReceiver(asked, f, Context.RECEIVER_NOT_EXPORTED);
		else
			m_app.registerReceiver(asked, f);
		// Where this phone is: told to hydra-link, which tells the computer.
		final ConnectivityManager cm = m_app.getSystemService(ConnectivityManager.class);
		final NetworkRequest local = new NetworkRequest.Builder()
		  .addTransportType(NetworkCapabilities.TRANSPORT_WIFI)
		  .addTransportType(NetworkCapabilities.TRANSPORT_ETHERNET).build();
		cm.registerNetworkCallback(local, new ConnectivityManager.NetworkCallback() {
			@Override
			public void onLinkPropertiesChanged(Network n, LinkProperties p) {
				for (LinkAddress a : p.getLinkAddresses()) {
					if (a.getAddress() instanceof Inet4Address && !a.getAddress().isLoopbackAddress()) {
						synchronized (PhoneLink.this) {
							m_address = a.getAddress().getHostAddress();
						}
						new Thread(PhoneLink.this::say_where, "link-address").start();
						return;
					}
				}
			}
		});
	}

	// **One runner, however often this is asked.** There is no process yet
	// while the keys are made, nor between one that ended and the next, and a
	// second runner started then would serve the same store on the same port.
	private synchronized void start() {
		m_wanted = true;
		if (m_runner != null) {
			notifyAll();   // asked for now: not at the end of a long wait
			return;
		}
		m_runner = new Thread(this::run, "link");
		m_runner.start();
	}

	// Runs it, again when it ends, until it is not wanted: it ends by itself
	// only on a fault, so each time waits twice as long, five minutes at most.
	// **Forgetting is done here too**, between one process and the next, so
	// that nothing is writing the directory it removes -- and is done though
	// this phone was offered again meanwhile.
	private void run() {
		long wait = 1000;
		while (true) {
			final long began = System.currentTimeMillis();
			try {
				once();
			} catch (IOException | InterruptedException e) {
				Log.w(TAG, "hydra-link: " + e);
			}
			synchronized (this) {
				m_process = null;
				Thread.interrupted();   // forget()'s, answered just below
				if (m_forget) {
					forgotten();
					wait = 1000;
				} else if (m_wanted) {
					wait = System.currentTimeMillis() - began > 60000 ? 1000 : Math.min(wait * 2, 300000);
					Log.w(TAG, "hydra-link ended; started again in " + wait / 1000 + " s");
					try {
						wait(wait);
					} catch (InterruptedException e) {
						Log.d(TAG, "no longer waiting to start hydra-link: " + e);
					}
					if (m_forget)
						forgotten();
				}
				if (!m_wanted) {
					m_runner = null;
					return;
				}
			}
		}
	}

	// With this locked, and no hydra-link running.
	private void forgotten() {
		m_forget = false;
		remove(m_dir);   // this class's own directory, whole
		Log.i(TAG, "stopped, and every computer forgotten");
		if (m_wanted)
			want_file();
	}

	private void want_file() {
		m_dir.mkdirs();
		try {
			m_on.createNewFile();
		} catch (IOException e) {
			Log.e(TAG, "will not be started again by itself: " + e);
		}
	}

	private void once() throws IOException, InterruptedException {
		final String exe = new File(m_app.getApplicationInfo().nativeLibraryDir, "libhydra_link.so").getPath();
		final File store = new File(m_dir, "store");
		final String at = "--fuzznet-dir=" + store.getPath();
		// Written once the keys are whole. A phone that stopped this while they
		// were being made leaves a store that can let nobody in, and without
		// this it would be served for good.
		final File whole = new File(m_dir, "made");
		if (!whole.exists()) {
			if (store.exists()) {
				Log.w(TAG, "this phone's keys were left half made; made again");
				remove(store);
			}
			store.mkdirs();
			// The first time: this phone is who lets computers in.
			final Process made = new ProcessBuilder(exe, at, "--new-root").redirectErrorStream(true).start();
			made.getOutputStream().close();
			try {
				if (!made.waitFor(20, TimeUnit.SECONDS) || made.exitValue() != 0)
					throw new IOException("could not make this phone's keys");
			} finally {
				made.destroyForcibly();   // nothing, once it has ended
			}
			if (!whole.createNewFile())
				throw new IOException("could not note that this phone's keys are made");
		}
		final Process p;
		synchronized (this) {
			if (!m_wanted || m_forget)
				return;
			// Its standard input, held open by this process, is what it lives by.
			p = new ProcessBuilder(exe, at, "--socket=" + new File(m_dir, "s").getPath(), "--udp-port=" + PORT,
			                       "--fuzznet-service=1", "--fuzznet-product=6").start();
			m_process = p;
		}
		final Thread errors = new Thread(() -> read(p, false), "link-errors");
		errors.start();
		new Thread(this::say_where, "link-address").start();
		Log.i(TAG, "hydra-link started");
		read(p, true);
		p.waitFor();
	}

	private void read(Process p, boolean words) {
		try (BufferedReader in = new BufferedReader(new InputStreamReader(
		       words ? p.getInputStream() : p.getErrorStream(), StandardCharsets.UTF_8))) {
			for (String line; (line = in.readLine()) != null; ) {
				if (words && line.startsWith("dial "))
					CallPrompt.ask(m_app, line.substring(5).trim());
				else if (!words)
					Log.d(TAG, line);
			}
		} catch (IOException e) {
			// It ended; run() says so.
		}
	}

	// This phone's name, its address, and that it is asked before a computer
	// is let in. Tried while hydra-link starts; unanswered, it is said.
	private void say_where() {
		final String address;
		synchronized (this) {
			address = m_address;
			if (m_process == null)
				return;
		}
		final String given = Settings.Global.getString(m_app.getContentResolver(), Settings.Global.DEVICE_NAME);
		final String name = android.net.Uri.encode(given == null || given.isEmpty() ? Build.MODEL : given);
		for (int i = 0; i < 50; ++i) {
			if ("ok".equals(say("set setting host host/name " + name))) {
				final String got = address == null ? "no network" : say("set setting host net/address " + address + " " + PORT);
				if (!"ok".equals(got))
					Log.w(TAG, "a computer cannot find this phone: " + got);
				return;
			}
			try {
				Thread.sleep(200);
			} catch (InterruptedException e) {
				return;
			}
		}
		Log.w(TAG, "hydra-link did not answer");
	}

	private String say(String line) {
		try (LocalSocket s = new LocalSocket()) {
			s.connect(new LocalSocketAddress(new File(m_dir, "s").getPath(), LocalSocketAddress.Namespace.FILESYSTEM));
			s.setSoTimeout(5000);
			s.getOutputStream().write((line + "\n").getBytes(StandardCharsets.UTF_8));
			return new BufferedReader(new InputStreamReader(s.getInputStream(), StandardCharsets.UTF_8)).readLine();
		} catch (IOException e) {
			return null;
		}
	}

	private void forget() {
		final Process p;
		synchronized (this) {
			m_wanted = false;
			m_forget = true;
			p = m_process;
			if (m_runner == null)
				forgotten();
			else if (p == null)
				m_runner.interrupt();   // making the keys, or waiting to start again
		}
		if (p == null)
			return;
		p.destroy();
		try {
			if (!p.waitFor(3, TimeUnit.SECONDS))
				p.destroyForcibly();
		} catch (InterruptedException e) {
			p.destroyForcibly();
		}
	}

	private static void remove(File f) {
		final File[] inside = f.listFiles();
		if (inside != null)
			for (File i : inside)
				remove(i);
		if (!f.delete() && f.exists())
			Log.w(TAG, "could not remove " + f.getName());
	}
}
