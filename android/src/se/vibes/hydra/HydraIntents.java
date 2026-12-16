package se.vibes.hydra;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.content.Context;
import android.net.Uri;
import android.os.Build;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;

/**
 * Handing a stream to another app (architecture doc §19).
 *
 * The desktop starts mpv or vlc as a process. Here the equivalent is an intent,
 * and which app takes it is the system's business — so this asks rather than
 * assumes, and reports back when nothing answers.
 */
public class HydraIntents {

    /**
     * ACTION_VIEW with a media type.
     *
     * The type matters more than it looks: with none, the chooser offers every
     * app that claims http, which on most devices means a browser — and handing
     * the stream to a browser is a loop back to where it came from.
     *
     * Returns false when the device has nothing to open it with, which is a real
     * case rather than a defensive one: a bare emulator image has no video app,
     * and startActivity would throw where the C++ side expects an answer.
     */
    public static boolean openMedia(final Activity a, final String url, final String mime) {
        if (a == null || url == null || url.isEmpty())
            return false;
        Intent i = new Intent(Intent.ACTION_VIEW);
        i.setDataAndType(Uri.parse(url), (mime == null || mime.isEmpty()) ? "video/*" : mime);
        // The player is a separate task: it outlives the browser the same way a
        // detached process does on the desktop, so backing out of it returns to
        // wherever the user was rather than into our tab.
        i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        // Read access travels with the intent, which matters for content: urls —
        // a stream picked from storage would otherwise arrive unreadable.
        i.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        try {
            a.startActivity(i);
            return true;
        } catch (ActivityNotFoundException e) {
            return false;
        }
    }

    /**
     * ACTION_VIEW with the address and **no type at all**, which is the
     * opposite decision from openMedia above and is deliberate.
     *
     * openMedia is handing over a stream somebody has already found, so naming
     * a media type keeps browsers out of the chooser. This is handing over a
     * *page* — a youtube.com/watch address, say — and the apps worth reaching
     * are exactly the ones that register for that host: YouTube itself, VLC,
     * NewPipe. Every one of them resolves the page on its own, and forcing
     * video/* would hide all three behind players expecting a media file.
     *
     * The use this exists for: background audio. A page cannot keep playing
     * with the screen off -- the site pauses itself when hidden, and Android
     * suspends a process with no foreground service -- while those apps run a
     * media notification and are built for exactly that. So the browser stops
     * trying to be a media player and hands over instead.
     */
    public static boolean openExternally(final Activity a, final String url) {
        if (a == null || url == null || url.isEmpty())
            return false;
        Intent i = new Intent(Intent.ACTION_VIEW, Uri.parse(url));
        i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        try {
            a.startActivity(i);
            return true;
        } catch (ActivityNotFoundException e) {
            return false;
        }
    }

    /**
     * Hand an https address to the app that owns it, and to nothing else.
     *
     * For BankID: its current guidance starts the app with
     * https://app.bankid.com/?autostarttoken=..., and Android routes that to
     * the app only when a browser asks it to. A WebView never does, it renders
     * the address as a page, so a bank's "open BankID" landed on BankID's site
     * (reported 2026-11-04).
     *
     * FLAG_ACTIVITY_REQUIRE_NON_BROWSER is what makes the answer safe to act
     * on: it refuses to resolve to a browser or to a chooser, so with no such
     * app installed this returns false and the caller loads the page as
     * before, rather than bouncing the address to another browser. API 30;
     * below that the flag does not exist, and the page loads.
     */
    public static boolean openInOwnApp(final Context c, final String url) {
        if (c == null || url == null || Build.VERSION.SDK_INT < 30)
            return false;
        Intent i = new Intent(Intent.ACTION_VIEW, Uri.parse(url));
        i.addCategory(Intent.CATEGORY_BROWSABLE);
        i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK
                   | Intent.FLAG_ACTIVITY_REQUIRE_NON_BROWSER);
        try {
            c.startActivity(i);
            return true;
        } catch (ActivityNotFoundException e) {
            return false;
        }
    }

    /**
     * BankID's address, to BankID, by whichever door is open.
     *
     * openInOwnApp is what a browser asking would do, and it depends on the
     * device having approved BankID for its host, which Android 12 and later
     * do not promise. So the same address goes to the app by name, then by the
     * scheme it has always answered to. A token is what makes it a start
     * rather than a visit to BankID's site, so only that gets the last two.
     */
    public static boolean openBankId(final Context c, final String url) {
        if (openInOwnApp(c, url))
            return true;
        if (c == null || url == null || !url.contains("autostarttoken="))
            return false;
        Intent i = new Intent(Intent.ACTION_VIEW, Uri.parse(url));
        i.addCategory(Intent.CATEGORY_BROWSABLE);
        i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        i.setPackage(BANKID_PACKAGE);
        if (start(c, i))
            return true;
        final String query = Uri.parse(url).getEncodedQuery();
        i = new Intent(Intent.ACTION_VIEW, Uri.parse("bankid:///?" + query));
        i.addCategory(Intent.CATEGORY_BROWSABLE);
        i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        return start(c, i);
    }

    private static final String BANKID_PACKAGE = "com.bankid.bus";

    private static boolean start(final Context c, final Intent i) {
        try {
            c.startActivity(i);
            return true;
        } catch (ActivityNotFoundException | SecurityException e) {
            return false;
        }
    }

    /** What handOff did. FALLBACK means load `fallback()` in the page instead. */
    public static final int NOT_OURS = 0, HANDED_OVER = 1, FALLBACK = 2;

    private static String s_fallback = "";
    public static String fallback() { return s_fallback; }

    /**
     * A link that is not a web page, to the app that takes it.
     *
     * The rules are Chromium's (components/external_intents), the ones pages
     * are written against: a page starts another app only on a person's tap,
     * and an intent: address may name an action and an app but no component,
     * no selector and no grants, since those reach what a link should not.
     * Its browser_fallback_url is where to go if no app answers. BankID is
     * excused the tap, as app.bankid.com is, because a bank's page starts it
     * after an asynchronous step, and the tap is long gone by then -- but only
     * in the tab on screen (`inFront`): a restored tab warming in the background
     * would otherwise throw BankID up at startup, on a token long dead.
     *
     * Schemes the engine renders, and magnet:, are left alone.
     */
    public static int handOff(final Context c, final String url, final boolean gesture,
                              final boolean inFront) {
        if (c == null || url == null)
            return NOT_OURS;
        final int colon = url.indexOf(':');
        if (colon <= 0)
            return NOT_OURS;
        final String scheme = url.substring(0, colon).toLowerCase(java.util.Locale.ROOT);
        switch (scheme) {
            case "http": case "https": case "about": case "data": case "blob":
            case "file": case "content": case "javascript": case "view-source":
            case "chrome": case "magnet":
                return NOT_OURS;
            default:
                break;
        }
        Intent i;
        boolean bankid = scheme.equals("bankid");
        String fallback = "";
        if (scheme.equals("intent") || scheme.equals("android-app")) {
            try {
                i = Intent.parseUri(url, scheme.equals("intent") ? Intent.URI_INTENT_SCHEME
                                                                  : Intent.URI_ANDROID_APP_SCHEME);
            } catch (java.net.URISyntaxException e) {
                return NOT_OURS;
            }
            final String wanted = i.getStringExtra("browser_fallback_url");
            if (wanted != null && (wanted.startsWith("https://") || wanted.startsWith("http://")))
                fallback = wanted;
            // A page must not reach past what a link may reach.
            i.setComponent(null);
            i.setSelector(null);
            i.setFlags(0);
            final String aim = i.getDataString();
            bankid = BANKID_PACKAGE.equals(i.getPackage())
                     || (aim != null && aim.startsWith("bankid:"));
            if (c.getPackageName().equals(i.getPackage()))
                return NOT_OURS;
            // Nothing left to aim at: Android would offer a chooser of every app.
            if (i.getData() == null && i.getPackage() == null)
                return NOT_OURS;
        } else {
            i = new Intent(Intent.ACTION_VIEW, Uri.parse(url));
        }
        if (!gesture && !(bankid && inFront))
            return NOT_OURS;
        i.addCategory(Intent.CATEGORY_BROWSABLE);
        i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        if (start(c, i))
            return HANDED_OVER;
        if (!fallback.isEmpty()) {
            s_fallback = fallback;
            return FALLBACK;
        }
        return NOT_OURS;
    }

    /**
     * The address this activity was asked to open, once.
     *
     * **Taken rather than read**, and that is the whole of the design. The
     * launch intent stays attached to the activity for as long as the task
     * lives, so a caller that merely reads it gets the same url again on
     * every resume -- and a browser that re-opens the page you arrived on
     * every time you come back to it is worse than one that cannot be handed
     * a page at all. Clearing the data as it is handed over makes the read
     * destructive, which is what "once" requires.
     *
     * Returns "" rather than null when there is nothing, so the C++ side has
     * one empty case to test instead of two.
     *
     * `singleTop` in the manifest means a second VIEW while this is already
     * running arrives as onNewIntent rather than as a fresh activity, and Qt
     * sets it as the current intent, so polling this on activation covers
     * both routes without needing an intent listener.
     */
    public static String takeViewUrl(final Activity a) {
        if (a == null)
            return "";
        Intent i = a.getIntent();
        if (i == null || !Intent.ACTION_VIEW.equals(i.getAction()))
            return "";
        Uri u = i.getData();
        if (u == null)
            return "";
        final String type = i.getType();
        i.setData(null);
        a.setIntent(i);
        // **A .torrent shared as content: is readable only through the
        // resolver**, with the grant that came with this intent, and only
        // now. Copied into the cache under a .torrent name, and that file's
        // address is what C++ is handed.
        if ("content".equals(u.getScheme())) {
            if (type == null || !type.toLowerCase(java.util.Locale.ROOT)
                                     .startsWith("application/x-bittorrent"))
                return "";
            final java.io.File out = new java.io.File(a.getCacheDir(),
                "handed-" + System.currentTimeMillis() + ".torrent");
            try (java.io.InputStream in = a.getContentResolver().openInputStream(u);
                 java.io.OutputStream o = new java.io.FileOutputStream(out)) {
                if (in == null)
                    return "";
                final byte[] buf = new byte[16384];
                long total = 0;
                for (int n; (n = in.read(buf)) > 0; ) {
                    // A torrent's metadata is kilobytes; anything near this is
                    // not one, and the copy is not allowed to fill the cache.
                    total += n;
                    if (total > 16L * 1024 * 1024)
                        return "";
                    o.write(buf, 0, n);
                }
            } catch (java.io.IOException | SecurityException e) {
                android.util.Log.w("hydra", "handed .torrent: " + e);
                return "";
            }
            return Uri.fromFile(out).toString();
        }
        return u.toString();
    }

    /** The `store_view` extra a screenshot run starts the app with, or "". */
    public static String storeView(final Activity a) {
        if (a == null || a.getIntent() == null)
            return "";
        String v = a.getIntent().getStringExtra("store_view");
        return v == null ? "" : v;
    }

    /**
     * Hide the system status bar, for a store screenshot run only.
     *
     * The screenshot target asks SystemUI for demo mode -- a fixed clock, a
     * full battery, no notifications -- and on a Galaxy Z Fold3 it had no
     * effect, so every picture showed the phone's own clock and a charging
     * battery: the device's state, published in the listing. The holder,
     * 2026-10-22: hide the bar during a run, and never in normal use.
     * Swiping from the edge still shows it, so the phone stays usable.
     */
    public static void hideStatusBar(final Activity a) {
        if (a == null)
            return;
        a.runOnUiThread(new Runnable() {
            @Override public void run() {
                if (Build.VERSION.SDK_INT >= 30) {
                    WindowInsetsController c = a.getWindow().getInsetsController();
                    if (c != null) {
                        c.hide(WindowInsets.Type.statusBars());
                        c.setSystemBarsBehavior(
                            WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                    }
                } else {
                    a.getWindow().addFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN);
                }
            }
        });
    }

    /**
     * Lock task mode for a locked kiosk: Home and Recents stop leaving the
     * app until it is unpinned. On a device that is not managed the system
     * asks the person to allow it, once per pin. A refusal or an error
     * leaves the kiosk running unpinned rather than failing to start.
     */
    public static void setPinned(final Activity a, final boolean on) {
        if (a == null)
            return;
        a.runOnUiThread(new Runnable() {
            @Override public void run() {
                try {
                    if (on)
                        a.startLockTask();
                    else
                        a.stopLockTask();
                } catch (RuntimeException e) {
                    android.util.Log.w("hydra", "lock task: " + e);
                }
            }
        });
    }

    /** The link to Hydra on a computer: PhoneLink, in the sorter's process. */
    public static void servePhoneLink(Activity a, boolean on) {
        PhoneLink.want(a.getApplicationContext(), on);
        if (!on)
            return;
        // To place the call once Call is tapped, and to show the question.
        final java.util.ArrayList<String> wanted = new java.util.ArrayList<>();
        wanted.add(android.Manifest.permission.CALL_PHONE);
        if (android.os.Build.VERSION.SDK_INT >= 33)
            wanted.add(android.Manifest.permission.POST_NOTIFICATIONS);
        a.runOnUiThread(() -> a.requestPermissions(wanted.toArray(new String[0]), 0x6c6b));
    }
}
