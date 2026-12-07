#!/usr/bin/env python3
# The Android checks that need no phone, run on an emulator it starts and
# stops itself.
#
#     tool/emulator_checks.py <apk> [avd] [port]
#
# Either edition's apk: the full one (`make android ANDROID_ABI=x86_64`) is
# the one to test first, and the Play one (`ANDROID_EDITION=play`) second.
# The run checks that the build says it is the edition its name claims.
#
# Build the apk for the emulator's ABI first:
#
#     make android ANDROID_ABI=x86_64
#
# Why it exists: project.md, "Test on the emulator; the phone is for what
# needs one". These are the checks 2026-10-29 asked the holder's phone for,
# none of which depends on hardware:
#
#   1. a youtube page cannot see hydra: no `hydraNative`, no hydra globals
#      or elements, and every patched function reads as native;
#   2. `ad_status.js` is answered with the stand-in, not refused, since a
#      refused one is what raised YouTube's "Ad blockers" wall;
#   3. an Annoyed report filed from the Tools menu records what was refused,
#      the page's tells -- one planted, so an empty list cannot pass -- and
#      the patches that ran;
#   4. a held finger on a link opens the long-press menu (`link_menu.h`),
#      and "Open in Background Tab" puts the link in the tree;
#   5. a link the page answers with a file is downloaded, with the WebView's
#      cookie -- from a server this script runs, reached through
#      `adb reverse`, so what the download sent can be read. The file has
#      to arrive on the device: the WebView fetches it itself while
#      navigating, cookie and all, and then drops it unless something
#      listens, so a request at the server proves nothing (measured: a build
#      without the listener passed a check that only read the server);
#   6. File > Print reaches the system's print dialog, Save as PDF writes a
#      PDF, and the window hears that it finished;
#   7. View > Reader View shows an article without the page around it;
#   8. typing in the address bar offers the tree's pages in a list inside the
#      window, and the app survives it. `input text` sends key events, not
#      the keyboard's own input, so this may not reproduce the crash a popup
#      window caused there (project.md, "The address bar suggests from the
#      tree"); the phone was the test of that;
#   9. Find on Page counts what is on the page: built for Android long ago
#      and never once run on a device until this check.
#  10. the address bar, typed by tapping the keyboard's own keys
#      (2026-10-30): a tap opens the editor across the window; the
#      keyboard's Go key and the editor's Go button; a word still being
#      composed counted as typed; a tab suggested from a composing word; a
#      tap on the page closes the editor; and a tagged link on the
#      clipboard offered as Paste and go and Paste, cleaned of its tags;
#  11. the lists against real sites (2026-10-30): a tracker's parameter is
#      taken off an opened address and off a page's own navigation; a page
#      a list says not to visit (7zip.es, in the Badware list) is refused
#      with a warning whose way through works and a forged one does not;
#      and dailymail's procedural rule hides a planted sponsored puff by a
#      marker, leaves its twin, and shows it again once its text changes.
#
# What makes it stop: every adb call has a timeout, every wait is bounded,
# and the emulator -- started in its own session -- is killed in `finally`,
# by `adb emu kill` and then by its process group if that did not take.
# `store` is refused: the screenshot target wipes it every run. An AVD that
# is already running is refused rather than shared.
import http.server, json, os, re, signal, subprocess, sys, tempfile, threading, time
import urllib.parse
import xml.etree.ElementTree as et

SDK = os.environ.get("ANDROID_SDK_ROOT", os.path.expanduser("~/Android/Sdk"))
ADB = os.path.join(SDK, "platform-tools", "adb")
EMULATOR = os.path.join(SDK, "emulator", "emulator")
HERE = os.path.dirname(os.path.abspath(__file__))
APP = "se.vibes.hydra"

if len(sys.argv) < 2:
	print(__doc__ or "usage: tool/emulator_checks.py <apk> [avd] [port]")
	sys.exit(2)
APK = sys.argv[1]
# **Which edition the apk is**, from the name the Makefile gives it
# (`hydra-<version>-play-<abi>.apk` for Play). The full edition is the one
# tested first -- it drops nothing, so it compares side by side with the
# desktop -- and the Play edition second (the holder, 2026-11-10).
EDITION = "play" if "-play-" in os.path.basename(APK) else "full"
AVD = sys.argv[2] if len(sys.argv) > 2 else "hydra_api33"
PORT = int(sys.argv[3]) if len(sys.argv) > 3 else 5590
SERIAL = f"emulator-{PORT}"

failures = []

# The emulator process, once started. The emulator can die under the app --
# qemu took SIGSEGV in SwiftShader rendering dailymail.com on 2026-11-08 --
# and every check after it then failed with nothing to say why, which read
# as twenty-three faults in Hydra. A failure is now first checked against
# the emulator still being there, and the run stops naming that instead.
emu = None

class emulator_died(Exception):
	pass

def check(ok, what):
	if not ok and emu is not None and emu.poll() is not None:
		raise emulator_died(f"the emulator itself exited ({emu.returncode}) by: {what}")
	print(("  ok    " if ok else "  FAIL  ") + what)
	if not ok:
		failures.append(what)

def adb(*a, timeout=60):
	r = subprocess.run([ADB, "-s", SERIAL, *a], capture_output=True, text=True,
	                   timeout=timeout)
	return r.stdout

def wait_for(what, test, limit, step=3):
	end = time.monotonic() + limit
	while time.monotonic() < end:
		try:
			if test():
				return True
		except subprocess.TimeoutExpired:
			pass
		time.sleep(step)
	print(f"  gave up waiting for {what} after {limit}s")
	return False

def build_stand_in(where):
	# An app with no code of its own, signed with the debug key.
	sdk = os.path.dirname(os.path.dirname(ADB))
	tools = os.path.join(sdk, "build-tools", sorted(os.listdir(os.path.join(sdk, "build-tools")))[-1])
	platform = os.path.join(sdk, "platforms", "android-36", "android.jar")
	manifest = os.path.join(where, "AndroidManifest.xml")
	with open(manifest, "w") as f:
		f.write('''<manifest xmlns:android="http://schemas.android.com/apk/res/android"
  package="com.bankid.bus" android:versionCode="1" android:versionName="1">
 <uses-sdk android:minSdkVersion="26" android:targetSdkVersion="33"/>
 <application android:hasCode="false" android:label="BankID stand-in">
  <activity android:name="android.app.Activity" android:exported="true">
   <intent-filter>
    <action android:name="android.intent.action.VIEW"/>
    <category android:name="android.intent.category.DEFAULT"/>
    <category android:name="android.intent.category.BROWSABLE"/>
    <data android:scheme="bankid"/>
   </intent-filter>
   <intent-filter>
    <action android:name="android.intent.action.VIEW"/>
    <category android:name="android.intent.category.DEFAULT"/>
    <category android:name="android.intent.category.BROWSABLE"/>
    <data android:scheme="https" android:host="app.bankid.com"/>
   </intent-filter>
  </activity>
 </application>
</manifest>''')
	raw = os.path.join(where, "raw.apk")
	apk = os.path.join(where, "bankid.apk")
	steps = [[os.path.join(tools, "aapt2"), "link", "-o", raw, "-I", platform, "--manifest", manifest],
	         [os.path.join(tools, "zipalign"), "-f", "4", raw, apk],
	         [os.path.join(tools, "apksigner"), "sign", "--ks",
	          os.path.expanduser("~/.android/debug.keystore"), "--ks-pass", "pass:android", apk]]
	for step in steps:
		done = subprocess.run(step, capture_output=True, text=True, timeout=120)
		if done.returncode != 0:
			print(done.stderr[-400:])
			return False
	return True

def probe(expression=None):
	cmd = [sys.executable, os.path.join(HERE, "webview_probe.py"), ADB, SERIAL, str(PORT + 4000)]
	if expression:
		cmd.append(expression)
	return subprocess.run(cmd, capture_output=True, text=True, timeout=120).stdout

def tap(label, limit=30, exact=False):
	# Taps the node whose description or text starts with `label` (is it,
	# with `exact`), or whose resource id is `label` -- the system's own
	# dialogs name their controls.
	def found():
		adb("shell", "uiautomator", "dump", "/sdcard/ui.xml")
		tree = et.fromstring(adb("shell", "cat", "/sdcard/ui.xml") or "<x/>")
		for n in tree.iter("node"):
			name = n.get("content-desc") or n.get("text") or ""
			# Not on screen is not there: a closed drawer's rows are in the
			# tree with empty bounds, and tapping one tapped the corner.
			if n.get("bounds") in (None, "[0,0][0,0]"):
				continue
			if (name == label if exact else name.startswith(label)) or \
			   n.get("resource-id") == label:
				x1, y1, x2, y2 = map(int, re.findall(r"\d+", n.get("bounds")))
				adb("shell", "input", "tap", str((x1 + x2) // 2), str((y1 + y2) // 2))
				return True
		return False
	if wait_for(f"'{label}' on screen", found, limit):
		return True
	# What was there instead, which is the first thing anybody asks.
	tree = et.fromstring(adb("shell", "cat", "/sdcard/ui.xml") or "<x/>")
	shown = sorted({n.get("content-desc") or n.get("text") for n in tree.iter("node")} - {"", None})
	print("  on screen instead: " + ", ".join(shown)[:600])
	# **An ANR says where the app was stuck, if asked at once.** "Hydra isn't
	# responding" took the BitTorrent section and everything after it on
	# 2026-11-10, on a machine at load 32, and the trace had gone with the
	# emulator. The system writes the main thread's stack under /data/anr,
	# which the emulator's root can read.
	if any("isn't responding" in (t or "") for t in shown):
		adb("root", timeout=30)
		time.sleep(2)
		names = adb("shell", "ls -t /data/anr", timeout=30).split()
		if names:
			trace = adb("shell", "cat", "/data/anr/" + names[0], timeout=60)
			main = re.search(r'"main" prio=.*?(?:\n\n|\Z)', trace, re.S)
			print("  ANR, main thread:\n    " +
			      "\n    ".join((main.group(0) if main else trace[:3000]).splitlines()[:40]))
		else:
			print("  ANR, and no trace under /data/anr")
	return False

def reports():
	text = adb("shell", "run-as", APP, "cat", "files/annoyances.ini")
	out = {}
	for line in text.splitlines():
		m = re.match(r"(\d+)\\(\w+)=(.*)", line)
		if m:
			out.setdefault(int(m.group(1)), {})[m.group(2)] = m.group(3)
	return out

# Qt's Android bridge drops the menu bar from the accessibility tree once there
# is more than one tab, so a title is tapped where it is drawn when it is not
# listed. Across, where each title is drawn on a 1080-wide screen at 420 dpi;
# down, 30 pixels below the status bar, **read from the device** -- the bar is
# 63 tall on the old resizable AVD and 128 on hydra_api33's pixel_6, so a
# fixed 93 tapped the status bar and View never opened (2026-12-07).
MENU_AT = {"File": 50, "View": 245, "Tools": 441}
menu_row = []

def menu_y():
	if not menu_row:
		m = re.search(r"ITYPE_STATUS_BAR frame=\[0,0\]\[\d+,(\d+)\]",
		              adb("shell", "dumpsys", "window", timeout=60))
		menu_row.append(int(m.group(1)) + 30 if m else 93)
	return menu_row[0]

def open_menu(name):
	if tap(name, limit=5, exact=True):
		return True
	adb("shell", "input", "tap", str(MENU_AT[name]), str(menu_y()))
	time.sleep(2)
	return True

class files(http.server.BaseHTTPRequestHandler):
	# A page that sets a cookie and is one big link, and the file it links to,
	# sent as an attachment. Every request is kept, so the check can read what
	# the download sent.
	seen = []
	name = "held.bin"
	torrent = b""   # a .torrent the BitTorrent check serves as a site would
	hls = ""        # a directory of HLS files the media check serves

	def do_GET(self):
		files.seen.append((self.path, dict(self.headers)))
		if self.path.startswith("/launch") or self.path.startswith("/auto"):
			# One big link to where the query says, or a page that goes there by
			# itself a moment after loading, as a bank's does.
			to = urllib.parse.unquote(self.path.split("?to=", 1)[1])
			body = ("<!doctype html><meta name=viewport content='width=device-width'>"
			        "<title>Launch</title><style>a{display:block;height:100vh}</style>"
			        f"<a href='{to}'>go</a>").encode()
			if self.path.startswith("/auto"):
				body += f"<script>setTimeout(()=>location.href='{to}',800)</script>".encode()
			self.send_response(200)
			self.send_header("Content-Type", "text/html")
		elif self.path.startswith("/article"):
			para = ("<p>Rivers across the northern provinces rose to their highest level "
			        "in a decade, after three days of rain that forecasters had warned "
			        "about since the weekend, and the town opened its school to families.</p>")
			body = ("<!doctype html><meta name=viewport content='width=device-width'>"
			        "<title>Rivers rise</title><aside class=sidebar><h3>MOST READ LIST</h3>"
			        "<a href=/a>Another story</a></aside><article><h1>Rivers rise</h1>"
			        + para * 6 + "</article>").encode()
			self.send_response(200)
			self.send_header("Content-Type", "text/html")
		elif self.path.startswith("/story"):
			# A page that keeps its article from the person and sends Google's
			# crawler all of it, as try_scriptlets serves on the desktop.
			whole = "Googlebot" in self.headers.get("User-Agent", "")
			rest = ("<div class=paywalled>" + "<p>The rest of the story, a paragraph "
			        "only a crawler is sent.</p>" * 12 + "</div>") if whole else \
			       "<p>Subscribe to read the rest of this story, today only.</p>"
			body = ("<!doctype html><meta name=viewport content='width=device-width'>"
			        "<title>A story</title><script type='application/ld+json'>"
			        '{"@type":"NewsArticle","isAccessibleForFree":false,"hasPart":'
			        '{"isAccessibleForFree":false,"cssSelector":".paywalled"}}</script>'
			        "<style>.paywalled{display:none}</style>"
			        "<p>The opening of the story, which everybody is sent in full.</p>"
			        + rest).encode()
			self.send_response(200)
			self.send_header("Content-Type", "text/html")
		elif self.path.startswith("/consent-"):
			# The consent driver's fixtures (test/live/try_consent.cpp): each
			# button reports what was clicked as a request, then the banner
			# goes, as a real one does once answered.
			common = ("<script>function say(w){fetch('/clicked?what='+encodeURIComponent(w));}"
			          "function wire(id){var box=document.getElementById(id);"
			          "Array.prototype.forEach.call(box.querySelectorAll('button'),function(b){"
			          "b.addEventListener('click',function(){say(b.textContent.trim());box.remove();"
			          "document.documentElement.style.overflow='auto';document.body.style.overflow='auto';});});}"
			          "</script>")
			reject = ("<div id=cc style='position:fixed;bottom:0;width:100%;height:120px;background:#eee'>"
			          "<p>We use cookies and similar technologies. Manage your privacy choices.</p>"
			          "<button>Accept all</button><button>Reject all</button>"
			          "<button>Manage settings</button></div><script>wire('cc');</script>")
			accept_only = ("<div id=cc style='position:fixed;bottom:0;width:100%;height:120px;background:#eee'>"
			               "<p>This site uses cookies to function.</p><button>OK</button></div>"
			               "<script>wire('cc');</script>")
			port = self.server.server_address[1]
			inner = {"/consent-reject": reject, "/consent-accept": accept_only,
			         "/consent-framed": f"<p>article text</p><iframe src='http://localhost:{port}"
			                            "/consent-reject' width=700 height=200></iframe>"}
			key = next((k for k in inner if self.path.startswith(k)), "/consent-reject")
			body = ("<!doctype html><meta name=viewport content='width=device-width'><body>"
			        + common + "<p>A page with a consent banner.</p>" + inner[key]).encode()
			self.send_response(200)
			self.send_header("Content-Type", "text/html")
		elif self.path.startswith("/popper"):
			# A page that opens a window by itself as it loads -- the popup
			# the aims say is blocked -- and a link a person taps, which opens
			# a tab of its own because they asked for one.
			body = ("<!doctype html><meta name=viewport content='width=device-width'>"
			        "<title>Popper</title><script>window.open('/popped-unasked');</script>"
			        "<a href='/popped-tapped' target=_blank style='position:fixed;inset:0;"
			        "display:block;background:#cfc;font-size:40px'>OPEN</a>").encode()
			self.send_response(200)
			self.send_header("Content-Type", "text/html")
		elif self.path.startswith("/signin"):
			# A sign-in popup's whole round trip: the popup answers through
			# window.opener and closes itself, late enough to be seen as a tab.
			body = ("<!doctype html><meta name=viewport content='width=device-width'>"
			        "<title>Signin</title><script>addEventListener('message',function(e){"
			        "if(e.data==='token42')fetch('/heard-token')});</script>"
			        "<a href=# onclick=\"window.open('/popup-answers');return false\" "
			        "style='position:fixed;inset:0;display:block;background:#cfc;"
			        "font-size:40px'>SIGN IN</a>").encode()
			self.send_response(200)
			self.send_header("Content-Type", "text/html")
		elif self.path.startswith("/popup-answers"):
			body = (b"<!doctype html><title>Answers</title><script>"
			        b"setTimeout(function(){window.opener.postMessage('token42','*');"
			        b"setTimeout(function(){window.close()},1000)},15000);</script>")
			self.send_response(200)
			self.send_header("Content-Type", "text/html")
		elif self.path.startswith("/popped"):
			body = b"<!doctype html><title>Popped</title><p>popped</p>"
			self.send_response(200)
			self.send_header("Content-Type", "text/html")
		elif self.path.startswith("/styled"):
			# A page that allows no inline style, with an element a generic
			# EasyList rule hides, and a report URI for what its policy refused.
			body = ("<!doctype html><meta name=viewport content='width=device-width'>"
			        "<title>Styled</title><p>A strict page.</p>"
			        "<div class=adsbygoogle-box>an ad</div>").encode()
			self.send_response(200)
			self.send_header("Content-Type", "text/html")
			self.send_header("Content-Security-Policy",
			                 "style-src 'self'; report-uri /csp-report")
		elif self.path.startswith("/zap"):
			# A leaked ad to zap: big, named like one, and where a tap lands.
			body = ("<!doctype html><meta name=viewport content='width=device-width'>"
			        "<title>Zap</title><p>Some article text.</p>"
			        "<div class=leaked-banner onclick='window.__clicks=(window.__clicks||0)+1' "
			        "style='position:fixed;left:0;right:0;top:30%;"
			        "height:40%;background:#fcc;font-size:40px'>AN AD</div>").encode()
			self.send_response(200)
			self.send_header("Content-Type", "text/html")
		elif self.path.startswith("/clicked"):
			body = b"ok"
			self.send_response(200)
			self.send_header("Content-Type", "text/plain")
		elif self.path.startswith("/vpage"):
			body = ("<!doctype html><meta name=viewport content='width=device-width'>"
			        "<title>A video</title><h1>A video</h1><video controls autoplay muted "
			        "playsinline width=320 src='/hls/index.m3u8'></video>").encode()
			self.send_response(200)
			self.send_header("Content-Type", "text/html")
		elif self.path.startswith("/hls/") and files.hls:
			f = os.path.join(files.hls, os.path.basename(self.path.split("?")[0]))
			body = open(f, "rb").read() if os.path.isfile(f) else b""
			self.send_response(200 if body else 404)
			self.send_header("Content-Type", "application/vnd.apple.mpegurl"
			                 if f.endswith(".m3u8") else "video/mp2t")
		elif self.path.startswith("/desk"):
			body = ("<!doctype html><title>Desk</title><p>A site this browser asks "
			        "for as a desktop.</p>").encode()
			self.send_response(200)
			self.send_header("Content-Type", "text/html")
		elif self.path.startswith("/tpage"):
			body = ("<!doctype html><meta name=viewport content='width=device-width'>"
			        "<a href='/download.php?id=1' style='position:fixed;inset:0;"
			        "display:block;background:#fc9;font-size:40px'>TORRENT</a>").encode()
			self.send_response(200)
			self.send_header("Content-Type", "text/html")
		elif self.path.startswith("/download.php"):
			# As a tracker site serves one: by type alone, no file name.
			body = files.torrent
			self.send_response(200)
			self.send_header("Content-Type", "application/x-bittorrent")
		elif self.path.startswith("/file"):
			body = b"hydra download check\n"
			self.send_response(200)
			self.send_header("Content-Type", "application/octet-stream")
			self.send_header("Content-Disposition",
			                 f'attachment; filename="{files.name}"')
		else:
			body = ("<!doctype html><meta name=viewport content='width=device-width'>"
			        f"<a href='/file/{files.name}' style='position:fixed;inset:0;"
			        "display:block;background:#9cf;font-size:40px'>DOWNLOAD</a>").encode()
			self.send_response(200)
			self.send_header("Content-Type", "text/html")
			self.send_header("Set-Cookie", "hydra_check=present; Path=/")
		self.send_header("Content-Length", str(len(body)))
		self.end_headers()
		self.wfile.write(body)

	def do_POST(self):
		# A CSP report: kept like a request, answered with nothing.
		size = int(self.headers.get("Content-Length") or 0)
		self.rfile.read(min(size, 65536))
		files.seen.append((self.path, dict(self.headers)))
		self.send_response(204)
		self.end_headers()

	def log_message(self, *args):
		pass

def main():
	if AVD == "store":
		print("refused: `store` is the screenshot target's, wiped every run")
		return 2
	ps = subprocess.run(["ps", "-eo", "args"], capture_output=True, text=True).stdout
	if re.search(rf"qemu-system\S* .*-avd {re.escape(AVD)}( |$)", ps, re.M):
		print(f"refused: {AVD} is already running, and an AVD runs once at a time")
		return 2
	if not os.path.isfile(APK):
		print(f"no apk at {APK}")
		return 2

	global emu
	# **An AVD that does not exist is said at once**, not as five minutes of
	# "waiting for boot": the emulator refuses it on stderr, which is thrown
	# away below, and the default one went missing from this machine without
	# anything saying so (2026-12-07).
	listed = subprocess.run([EMULATOR, "-list-avds"], capture_output=True, text=True,
	                        timeout=60).stdout.split()
	if AVD not in listed:
		print(f"no AVD named {AVD} here; there are: {', '.join(listed) or 'none'}")
		print("name one as the second argument")
		return 2
	print(f"starting {AVD} on {SERIAL}")
	# **The emulator's own output is kept, and read when it does not boot.**
	# Discarded, an emulator that refuses the AVD outright -- "Device
	# resizable requires foldable feature ... Quit." -- looked like five
	# minutes of a slow boot (2026-12-07). An unnamed temporary file, gone
	# when the process ends; a few kilobytes for a whole run.
	emu_log = tempfile.TemporaryFile(mode="w+")
	emu = subprocess.Popen([EMULATOR, "-avd", AVD, "-port", str(PORT), "-no-window",
	                        "-no-audio", "-no-boot-anim", "-no-snapshot",
	                        "-gpu", "swiftshader_indirect"],
	                       stdout=emu_log, stderr=subprocess.STDOUT,
	                       start_new_session=True)
	def emulator_said():
		emu_log.seek(0)
		said = [l.rstrip() for l in emu_log if re.match(r"(FATAL|ERROR)\b", l)]
		print("\n".join(f"  emulator: {l}" for l in said[:10]) or
		      "  the emulator said nothing fatal")
	def booted():
		# An emulator that has quit is not going to boot, so the wait ends
		# there rather than at its limit.
		if emu.poll() is not None:
			emulator_said()
			raise emulator_died(f"the emulator exited ({emu.returncode}) before it booted")
		return adb("shell", "getprop", "sys.boot_completed", timeout=10).strip() == "1"
	try:
		if not wait_for("boot", booted, 300):
			emulator_said()
			return 1
		print(adb("install", "-r", "-g", APK, timeout=300).strip().splitlines()[-1:])
		adb("logcat", "-c")
		# **Waited for, and what it answered is printed.** sys.boot_completed
		# comes before the launcher and package manager have settled on a
		# first boot, and a start sent then went nowhere without a word: the
		# whole run then failed as "nothing said" and "no DevTools socket"
		# (2026-12-07, a fresh AVD). Tried again until the activity is up.
		def started():
			out = adb("shell", "am", "start", "-W", "-a", "android.intent.action.VIEW",
			          "-d", "https://m.youtube.com/", "-n", f"{APP}/.HydraActivity",
			          timeout=60)
			if "Status: ok" not in out:
				print("  am start said: " + " / ".join(out.strip().splitlines()[-3:]))
				return False
			# **And still the same process a while later.** Soon after a cold
			# boot the system changes its asset paths (`Config changes=80000000`
			# in the log: an overlay applied), every activity is recreated, and
			# Qt answers a recreated activity by restarting the whole app with
			# a bare launcher intent -- so the address handed over is gone and
			# hydra comes up on its saved tabs alone. Sent again, it arrives as
			# onNewIntent in the process that stays.
			first = adb("shell", "pidof", APP, timeout=10).strip()
			time.sleep(10)
			now = adb("shell", "pidof", APP, timeout=10).strip()
			if first and now != first:
				print(f"  hydra restarted under the start ({first} -> {now or 'none'}); again")
				return False
			return bool(first)
		wait_for("hydra to start", started, 180, step=5)

		print(f"\n== the build is the {EDITION} edition its name says ==")
		def said_edition():
			log = adb("logcat", "-d", "-t", "4000", timeout=60)
			m = re.search(r"hydra: (\w+) edition", log)
			return m.group(1) if m else ""
		wait_for("the edition line", lambda: said_edition() != "", 60, step=3)
		said = said_edition()
		check(said == EDITION, f"it says it is the {EDITION} edition ({said or 'nothing said'})")

		print("\n== a youtube page cannot see hydra ==")
		seen = {}
		last = [""]
		def loaded():
			out = last[0] = probe()
			if out.startswith("{"):
				seen.update(json.loads(out))
				return "m.youtube.com" in seen.get("url", "")
			return False
		if not wait_for("m.youtube.com in a debuggable WebView", loaded, 180, step=5):
			print("  the probe last said: " + last[0].strip()[:600])
			failures.append("youtube never loaded")
			return 1
		time.sleep(10)   # let the player's scripts run before asking again
		loaded()
		print(json.dumps(seen, indent=2))
		check(seen.get("hydraNative") == "undefined", "no hydraNative")
		check(not [g for g in seen.get("named_globals", []) if re.search("hydra", g, re.I)],
		      "no global names hydra")
		check(seen.get("named_elements") == 0, "no element names hydra")
		leaks = {k: v for k, v in seen.get("functions", {}).items()
		         if v not in ("native", "undefined")}
		check(not leaks, f"every patched function reads as native {leaks or ''}")
		check(seen.get("wall_text") == "absent", "no \"Ad blockers\" wall")

		print("\n== ad_status.js is answered, not refused ==")
		# The stand-in comes from the subscribed lists, which a fresh install
		# fetches a minute after the window opens; a page made before they
		# arrived has none. So wait for them, then load the page again.
		def lists():
			index = json.loads(adb("shell", "run-as", APP, "cat",
			                       "files/filters-subscribed.json") or "[]")
			return index and all(s.get("rules", 0) > 0 for s in index if s.get("enabled"))
		check(wait_for("the subscribed lists", lists, 240, step=5), "the subscribed lists fetched")
		probe("location.reload(); 'reloading'")
		time.sleep(15)
		body = probe("fetch('https://static.doubleclick.net/instream/ad_status.js')"
		             ".then(function (r) { return r.text(); })"
		             ".catch(function (e) { return 'refused: ' + e; })").strip()
		print("  " + body)
		check("google_ad_status = 1" in body, "the stand-in came back")

		print("\n== an Annoyed report records what ran ==")
		before = set(reports())
		# A clean page has no tells, and an empty list cannot tell a probe
		# that found nothing from one that never ran. So plant one -- a global
		# named for this browser, which the probe looks for -- and require the
		# report to name it.
		probe("window.hydra_planted_tell = 1; 'planted'")
		ok = tap("Tools") and tap("Something Got Through Here") and tap("Just Record It")
		check(ok, "Tools, Something Got Through Here, Just Record It")
		got = {}
		def filed():
			got.update({k: v for k, v in reports().items() if k not in before})
			return bool(got)
		wait_for("the report on disk", filed, 30)
		report = got[max(got)] if got else {}
		for k in ("host", "observed", "refused", "tells", "patches"):
			print(f"  {k}: {report.get(k, '(none)')[:300]}")
		check(report.get("host") == "m.youtube.com", "filed for m.youtube.com")
		check(bool(report.get("patches")), "patches recorded")
		check("global hydra_planted_tell" in report.get("tells", ""),
		      "the page probe ran: the planted tell is in the report")
		check("ad_status.js" not in report.get("refused", "") or
		      "answered with" in report.get("refused", ""),
		      "ad_status.js shown as answered, if listed")

		print("\n== a held finger on a link offers the long-press menu ==")
		# A link of our own, large and on top, so where to press is known
		# rather than read off somebody's layout.
		target = "https://example.org/held-" + str(int(time.time()))
		where = json.loads(probe(
		  "(function () { var a = document.createElement('a'); a.href = '" + target + "';"
		  " a.textContent = 'HOLD'; a.style.cssText = 'position:fixed;top:40%;left:10%;"
		  "width:80%;height:120px;z-index:2147483647;background:#fc0;font-size:40px;"
		  "display:block'; document.body.appendChild(a); var r = a.getBoundingClientRect();"
		  " return JSON.stringify({x: r.left + r.width / 2, y: r.top + r.height / 2,"
		  " dpr: window.devicePixelRatio}); })()").strip() or "{}")
		adb("shell", "uiautomator", "dump", "/sdcard/ui.xml")
		tree = et.fromstring(adb("shell", "cat", "/sdcard/ui.xml") or "<x/>")
		view = next((n for n in tree.iter("node")
		             if n.get("class") == "android.webkit.WebView"), None)
		if view is None or "x" not in where:
			check(False, "found the page and the link on screen")
		else:
			left, top = map(int, re.findall(r"\d+", view.get("bounds"))[:2])
			x = int(left + where["x"] * where["dpr"])
			y = int(top + where["y"] * where["dpr"])
			adb("shell", "input", "swipe", str(x), str(y), str(x), str(y), "1500")
			adb("shell", "uiautomator", "dump", "/sdcard/ui.xml")
			shown = adb("shell", "cat", "/sdcard/ui.xml")
			for label in ("Open in New Tab", "Open in Background Tab",
			              "Copy Link Address", "Save Link"):
				check(label in shown, f"the menu offers {label}")
			tap("Open in Background Tab", limit=10)
			def in_tree():
				return target in adb("shell", "run-as", APP, "cat", "files/tree.txt")
			check(wait_for("the link in the tree", in_tree, 20),
			      "Open in Background Tab put the link in the tree")

		print("\n== a link the page answers with a file is downloaded ==")
		files.name = f"held-{int(time.time())}.bin"
		server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), files)
		port = server.server_address[1]
		threading.Thread(target=server.serve_forever, daemon=True).start()
		try:
			adb("reverse", f"tcp:{port}", f"tcp:{port}")
			adb("shell", "am", "start", "-a", "android.intent.action.VIEW",
			    "-d", f"http://127.0.0.1:{port}/page", "-n", f"{APP}/.HydraActivity")
			check(wait_for("the page from this script's server",
			               lambda: any(p == "/page" for p, _ in files.seen), 30),
			      "the page loaded")
			time.sleep(3)
			adb("shell", "uiautomator", "dump", "/sdcard/ui.xml")
			tree = et.fromstring(adb("shell", "cat", "/sdcard/ui.xml") or "<x/>")
			views = [n for n in tree.iter("node") if n.get("class") == "android.webkit.WebView"]
			if views:
				x1, y1, x2, y2 = map(int, re.findall(r"\d+", views[0].get("bounds")))
				adb("shell", "input", "tap", str((x1 + x2) // 2), str((y1 + y2) // 2))
			fetched = lambda: [h for p, h in files.seen if p.startswith("/file")]
			landed = lambda: files.name in adb(
			  "shell", "ls", f"/sdcard/Android/data/{APP}/files/Download/", "/sdcard/Download/")
			check(wait_for("the file on the device", landed, 40),
			      f"tapping the link saved {files.name} on the device")
			# The WebView's own request is first; the download's is the last.
			sent = fetched()[-1] if len(fetched()) > 1 else {}
			check("hydra_check=present" in sent.get("Cookie", ""),
			      f"the download sent the page's cookie ({sent.get('Cookie', 'none')}, "
			      f"{len(fetched())} request(s) for the file)")

			print("\n== File > Print saves a PDF through the system's dialog ==")
			def pdfs():
				return set(re.findall(r"[^\n]*\.pdf", adb("shell", "ls", "/sdcard/Download/")))
			before_pdfs = pdfs()
			# **From a fresh process**, because of the emulator rather than for
			# tidiness: once any Qt dialog has been shown and closed, coming
			# back from another activity -- the print dialog is one -- kills
			# the app in the emulator's eglSwapBuffers. A phone does not
			# (project.md, "Coming back after a dialog kills the app -- on the
			# emulator only"). The Annoyed report and the
			# Downloads list have both been up by now.
			adb("shell", "am", "force-stop", APP)
			adb("shell", "am", "start", "-a", "android.intent.action.VIEW",
			    "-d", f"http://127.0.0.1:{port}/page", "-n", f"{APP}/.HydraActivity")
			time.sleep(10)
			# And the restart is a check of its own: a finished download comes
			# back from the history at every start, and must not be copied into
			# the shared folder again (it was, once per launch).
			stem = files.name[:-len(".bin")]
			copies = [n for n in adb("shell", "ls", "-1", "/sdcard/Download/").splitlines()
			          if n.startswith(stem)]
			check(len(copies) == 1,
			      f"a restart did not publish the download again ({len(copies)} in Download)")
			spool = "com.android.printspooler:id/"
			ok = (tap("File") and tap("Print") and tap(spool + "destination_spinner") and
			      tap("Save as PDF") and tap(spool + "print_button") and tap("SAVE"))
			check(ok, "File, Print..., Save as PDF, the PDF button, SAVE")
			def heard():
				adb("shell", "uiautomator", "dump", "/sdcard/ui.xml")
				return "Printed." in adb("shell", "cat", "/sdcard/ui.xml")
			check(wait_for("the window to hear the job finish", heard, 15, step=1),
			      "the window said \"Printed.\"")
			made = set()
			def written():
				made.update(pdfs() - before_pdfs)
				return bool(made)
			check(wait_for("a PDF in Download", written, 20), f"a PDF was written {sorted(made)}")

			print("\n== View > Reader View shows the article alone ==")
			adb("shell", "am", "start", "-a", "android.intent.action.VIEW",
			    "-d", f"http://127.0.0.1:{port}/article", "-n", f"{APP}/.HydraActivity")
			time.sleep(8)
			check(tap("View") and tap("Reader View"), "View, Reader View")
			def reading():
				adb("shell", "uiautomator", "dump", "/sdcard/ui.xml")
				shown = adb("shell", "cat", "/sdcard/ui.xml")
				return "min read" in shown and "highest level in a decade" in shown
			check(wait_for("the reader document", reading, 20, step=2),
			      "the article in reader mode, with its reading time")
			check("MOST READ LIST" not in adb("shell", "cat", "/sdcard/ui.xml"),
			      "and without the page's sidebar")

			print("\n== typing in the address bar offers the tree's pages ==")
			# From a fresh process: after any menu has closed, the browser's own
			# controls leave the accessibility tree, so the bar cannot be found
			# by name (project.md, "Deferred: after a menu closes, the
			# browser's controls leave the accessibility tree").
			adb("shell", "am", "force-stop", APP)
			adb("shell", "am", "start", "-a", "android.intent.action.VIEW",
			    "-d", f"http://127.0.0.1:{port}/article", "-n", f"{APP}/.HydraActivity")
			time.sleep(10)
			ok = tap("Address", limit=10)
			# The tap opens the address editor, a moment later: typed into
			# before it has focus, the text goes nowhere.
			wait_for("the address editor", lambda: "Editing the address" in (
			  adb("shell", "uiautomator", "dump", "/sdcard/ui.xml") and
			  adb("shell", "cat", "/sdcard/ui.xml")), 10, step=1)
			adb("shell", "input", "text", "127.0.0")
			def listed():
				adb("shell", "uiautomator", "dump", "/sdcard/ui.xml")
				shown = adb("shell", "cat", "/sdcard/ui.xml")
				return "127.0.0.1" in shown and "Suggestions" in shown
			check(ok and wait_for("the suggestions", listed, 15, step=2),
			      "the suggestions list, inside the window")
			check(adb("shell", "pidof", APP).strip() != "", "and the app is still running")

			print("\n== Find on Page counts what is on the page ==")
			# Fresh again, and opened with Ctrl+F rather than the Edit menu: after a
			# menu closes the window's own controls leave the accessibility tree,
			# and the count is one of them.
			adb("shell", "am", "force-stop", APP)
			adb("shell", "am", "start", "-a", "android.intent.action.VIEW",
			    "-d", f"http://127.0.0.1:{port}/article", "-n", f"{APP}/.HydraActivity")
			time.sleep(10)
			# **Asked again until the bar is there**, then typed into. Once,
			# after fixed sleeps, the shortcut or the word went nowhere on a
			# start slower than the sleep, and the count never came
			# (2026-11-13, one run in three on one apk).
			def find_bar_up():
				adb("shell", "input", "keycombination", "KEYCODE_CTRL_LEFT", "KEYCODE_F")
				time.sleep(1)
				adb("shell", "uiautomator", "dump", "/sdcard/ui.xml")
				return "Text on this page" in adb("shell", "cat", "/sdcard/ui.xml")
			wait_for("the find bar", find_bar_up, 20, step=1)
			adb("shell", "input", "text", "rain")
			def counted():
				adb("shell", "uiautomator", "dump", "/sdcard/ui.xml")
				return re.search(r"\b[1-6] of 6\b", adb("shell", "cat", "/sdcard/ui.xml")) is not None
			check(wait_for("the find count", counted, 15, step=2),
			      "\"rain\" found six times, once in each paragraph")

			def open_url(url, wait=12):
				adb("shell", "am", "start", "-a", "android.intent.action.VIEW",
				    "-d", f"'{url}'", "-n", f"{APP}/.HydraActivity")
				time.sleep(wait)

			# **The address bar, used the way a finger uses it** (2026-10-30,
			# after the holder could not paste a meeting link). Typed by
			# tapping the keyboard's own keys: `adb input text` sends hardware
			# key events, which the keyboard composes differently, and it
			# scrambled text that real taps did not -- so it tested the wrong
			# thing. The key positions are Gboard's letter layout on this
			# AVD's 1080x2340 screen.
			print("\n== the address bar, typed by tapping keys ==")
			keys = {}
			for letters, y, xs in (("qwertyuiop", 1655, [58, 165, 273, 378, 486, 593, 700, 807, 915, 1021]),
			                       ("asdfghjkl", 1810, [111, 219, 325, 433, 539, 646, 753, 860, 968]),
			                       ("zxcvbnm", 1966, [219, 325, 433, 539, 646, 753, 860])):
				for c, x in zip(letters, xs):
					keys[c] = (x, y)
			keys["."] = (860, 2120)
			def type_keys(text):
				# The keyboard first: after a navigation it has gone away, and
				# coming back on a slow emulator takes longer than a fixed
				# wait -- taps made before it is up land on the page, nothing
				# is typed, and every check after fails for that one reason.
				wait_for("the keyboard", lambda: "mInputShown=true" in
				         adb("shell", "dumpsys", "input_method"), 15, step=1)
				time.sleep(0.5)
				for c in text:
					adb("shell", "input", "tap", str(keys[c][0]), str(keys[c][1]))
					time.sleep(0.15)
			def bar():
				adb("shell", "uiautomator", "dump", "/sdcard/ui.xml")
				tree = et.fromstring(adb("shell", "cat", "/sdcard/ui.xml") or "<x/>")
				for n in tree.iter("node"):
					if (n.get("content-desc") or "").startswith("Address"):
						x1, y1, x2, y2 = map(int, re.findall(r"\d+", n.get("bounds")))
						return (x1 + x2) // 2, (y1 + y2) // 2
				return None
			def on_screen(label):
				adb("shell", "uiautomator", "dump", "/sdcard/ui.xml")
				tree = et.fromstring(adb("shell", "cat", "/sdcard/ui.xml") or "<x/>")
				return any((n.get("content-desc") or n.get("text") or "").startswith(label)
				           and n.get("bounds") not in (None, "[0,0][0,0]")
				           for n in tree.iter("node"))
			def tap_bar():
				at = bar()
				if at:
					adb("shell", "input", "tap", str(at[0]), str(at[1]))
				# Until the editor it opens is there: on a loaded machine a
				# fixed pause was too short, and keys tapped before it had
				# focus went nowhere -- every check after failed for that.
				wait_for("the address editor", lambda: on_screen("Editing the address"), 15, step=1)
				return at is not None
			def href():
				return probe("location.href").strip()
			def tap_row(index, rows):
				# The suggestion list is in the accessibility tree with its
				# bounds, but its rows are not: Qt's Android bridge never
				# announces rows put into the list after it was first read
				# (2026-10-30; accessibility is deferred). So a row is tapped
				# by place -- rows are equal in height -- and each check
				# below is judged by where the tap leads, not by its label.
				def found():
					adb("shell", "uiautomator", "dump", "/sdcard/ui.xml")
					tree = et.fromstring(adb("shell", "cat", "/sdcard/ui.xml") or "<x/>")
					for n in tree.iter("node"):
						if (n.get("resource-id") or "").endswith("address_suggestions") and \
						   n.get("bounds") not in (None, "[0,0][0,0]"):
							x1, y1, x2, y2 = map(int, re.findall(r"\d+", n.get("bounds")))
							y = y1 + (y2 - y1) * (2 * index + 1) // (2 * rows)
							adb("shell", "input", "tap", str((x1 + x2) // 2), str(y))
							return True
					return False
				return wait_for("the suggestions", found, 10, step=1)

			adb("shell", "am", "force-stop", APP)
			open_url("https://example.com/", wait=15)
			check(tap_bar(), "found the address bar")
			# Tapping it opens the editor across the window (`address_editor`).
			check(on_screen("Editing the address"), "tapping the bar opens the editor")
			type_keys("example.net")
			adb("shell", "input", "tap", "993", "2120")   # the keyboard's Go key
			time.sleep(8)
			# Over https: a typed domain is tried there first (`typed_url`).
			check(href() == "https://example.net/", f"the keyboard's Go key goes there, over https ({href()})")

			tap_bar()
			type_keys("wikipedia")
			# Still composing: Go must not search for an empty field.
			check(tap("Go to the address being edited", limit=5), "the editor's Go button")
			time.sleep(8)
			got = href()
			check("q=wikipedia" in got, f"Go with a word still composing searches for it ({got})")

			tap_bar()
			type_keys("hacker")
			time.sleep(2)
			check(tap_row(0, 1),
			      "a tab's name, still composing, is suggested; tapping it goes there")
			time.sleep(8)
			check(href() == "https://news.ycombinator.com/", f"to the tab's address ({href()})")

			tap_bar()
			adb("shell", "input", "keyevent", "KEYCODE_BACK")    # the keyboard away
			adb("shell", "input", "tap", "540", "900")           # the page's picture
			time.sleep(3)
			check(href() == "https://news.ycombinator.com/",
			      "a tap on the page closes the editor and the page is back")

			# Paste: the system's own bubble cannot be tapped, so the editor
			# offers the clipboard as rows of its own -- cleaned of tracking
			# tags. The page copies, the way a person copies from a page.
			tagged = "https://example.org/story?utm_campaign=x&fbclid=IwAR9z&id=5"
			clean = "https://example.org/story?id=5"
			adb("shell", "input", "tap", "540", "900")
			time.sleep(2)
			# **Whatever page is in front, loaded.** The tap lands on the live
			# front page, and where a story's link is under it that day it
			# navigates -- the copy then ran on a page with no body yet, and
			# the five paste checks failed on the clipboard's old contents
			# (2026-11-13). Waiting for it serves either way: the copy
			# needs a page, not that page.
			wait_for("a loaded page to copy from",
			         lambda: probe("document.readyState+' '+!!document.body").strip()
			                 == "complete true", 30, step=2)
			copied = probe("(function(){var t=document.createElement('textarea');"
			               f"t.value='{tagged}';document.body.appendChild(t);t.focus();"
			               "t.select();var ok=document.execCommand('copy');t.remove();"
			               "return 'copied '+ok})()").strip()
			check(copied == "copied true", f"a tagged link copied from a page ({copied})")
			tap_bar()
			time.sleep(2)
			check(tap_row(0, 2),
			      "the editor offers it as Paste and go, the tracking tags already gone")
			time.sleep(8)
			check(href() == clean, f"and goes to the clean address ({href()})")
			open_url("https://example.com/", wait=12)
			tap_bar()
			time.sleep(2)
			# **With the cursor placed first**: a tap at the end of the text
			# drops the selection, and Paste used to insert there -- the
			# page's address with the link appended, which is how
			# "chrome://blankhttps://..." was made. It replaces it now.
			adb("shell", "input", "tap", "950", "320")
			time.sleep(1)
			check(tap_row(1, 2), "Paste, on its own, after placing the cursor")
			check(tap("Go to the address being edited", limit=5), "and Go")
			time.sleep(8)
			check(href() == clean, f"replaced the page's address rather than joining it ({href()})")

			print("\n== the bar goes to a site whose rule is \"ask as a desktop\" ==")
			# **The holder could not reach teams.microsoft.com from the bar**:
			# the page they were on reloaded instead (2026-10-31). Teams has a
			# desktop-site rule, and the switch it makes on arrival reloaded
			# the page being left, because the new one had not committed. So:
			# a rule for `localhost`, a page on `127.0.0.1`, and Paste and go
			# to the rule's host -- the tab has to end up there, asked for as
			# a desktop, not back where it started.
			policy = "files/policy.ini"
			adb("shell", "am", "force-stop", APP)
			saved_policy = subprocess.run([ADB, "-s", SERIAL, "shell", "run-as", APP, "cat", policy],
			                              capture_output=True).stdout
			had_policy = b"[hydra]" in saved_policy
			rule = (b"[hydra]\nformat=1\nkind=policy\n\n[sites]\nlocalhost=desktopSite:allow\n")
			subprocess.run([ADB, "-s", SERIAL, "shell", "run-as", APP, "tee", policy],
			               input=rule, capture_output=True, timeout=30)
			try:
				open_url(f"http://127.0.0.1:{port}/article", wait=15)
				target = f"http://localhost:{port}/desk"
				copied = probe("(function(){var t=document.createElement('textarea');"
				               f"t.value='{target}';document.body.appendChild(t);t.focus();"
				               "t.select();var ok=document.execCommand('copy');t.remove();"
				               "return 'copied '+ok})()").strip()
				files.seen.clear()
				tap_bar()
				time.sleep(2)
				check(copied == "copied true" and tap_row(0, 2),
				      f"Paste and go with the desktop site's address ({copied[:80]})")
				def arrived():
					return probe("location.href").strip() == target
				check(wait_for("the desktop site", arrived, 30, step=3),
				      f"the tab goes there, rather than reloading the page it left "
				      f"({probe('location.href').strip()})")
				desk = [h for p, h in files.seen if p.startswith("/desk")]
				ua = desk[-1].get("User-Agent", "") if desk else ""
				check("X11" in ua or "Linux x86_64" in ua,
				      f"and asks for it as a desktop ({ua[:60]})")
			finally:
				adb("shell", "am", "force-stop", APP)
				if had_policy:
					subprocess.run([ADB, "-s", SERIAL, "shell", "run-as", APP, "tee", policy],
					               input=saved_policy, capture_output=True, timeout=30)
				else:
					adb("shell", "run-as", APP, "rm", "-f", policy)

			print("\n== consent banners are refused, or set aside, never accepted ==")
			# The aim says consent walls are set aside and never accepted, and
			# nothing checked it on a phone. Three of the desktop driver's
			# banners: one with a reject to press, the same inside a
			# cross-origin iframe -- where a consent platform ships it, and
			# which Android reaches only through the document-start bundle --
			# and one whose only button accepts, which must not be pressed.
			def clicked():
				return [p.split("what=", 1)[1] for p, _ in files.seen
				        if p.startswith("/clicked") and "what=" in p]
			for path, want in (("/consent-reject", "Reject+all"),
			                   ("/consent-framed", "Reject+all")):
				files.seen.clear()
				open_url(f"http://127.0.0.1:{port}{path}", wait=12)
				got = wait_for("an answer", lambda: bool(clicked()), 20, step=2)
				said = [c.replace("%20", "+") for c in clicked()]
				check(got and said == [want],
				      f"{path}: Reject all pressed, and nothing else ({said})")
			files.seen.clear()
			open_url(f"http://127.0.0.1:{port}/consent-accept", wait=15)
			shown = probe("(function(){var e=document.getElementById('cc');"
			              "return e?getComputedStyle(e).display+'/'+getComputedStyle(e).visibility:'gone'})()").strip()
			check(not clicked() and (shown.startswith("none") or shown.endswith("hidden") or shown == "gone"),
			      f"an accept-only banner is set aside, nothing pressed ({shown}, clicked {clicked()})")

			print("\n== a page's own popup is stopped, a tapped one opens ==")
			files.seen.clear()
			open_url(f"http://127.0.0.1:{port}/popper", wait=15)
			asked = lambda: [p for p, _ in files.seen if p.startswith("/popped")]
			check(not asked(), f"the window the page opened by itself was never fetched ({asked()})")
			adb("shell", "input", "tap", "540", "1300")
			check(wait_for("the tapped link's tab", lambda: "/popped-tapped" in asked(), 20, step=2),
			      "a link the person taps opens its tab")
			# A row of its own now, written out on the save timer rather than
			# already there when its page is fetched.
			check(wait_for("the tree file", lambda: "popped-tapped" in
			               adb("shell", "run-as", APP, "cat", "files/tree.txt"), 20, step=2),
			      "and the tree has it")

			print("\n== a sign-in popup answers its opener and closes ==")
			# The tab is built on the WebView the engine tied to its opener.
			# With a throwaway in its place the popup's window.opener is null.
			tree = lambda: adb("shell", "run-as", APP, "cat", "files/tree.txt")
			files.seen.clear()
			open_url(f"http://127.0.0.1:{port}/signin", wait=15)
			adb("shell", "input", "tap", "540", "1300")
			check(wait_for("the popup's tab", lambda: "popup-answers" in tree(), 12, step=1),
			      "the popup is a tab")
			check(wait_for("the opener's report", lambda: any(
			      p == "/heard-token" for p, _ in files.seen), 25, step=1),
			      "the page that opened it heard its answer")
			check(wait_for("the tab to go", lambda: "popup-answers" not in tree(), 20, step=2),
			      "window.close() took the tab away")

			print("\n== an ad is hidden on a page that allows no inline style ==")
			# Cosmetic hiding inserted a <style>, which such a page refuses --
			# nothing hidden, and the page told (c2873d8). A generic EasyList
			# rule names the element, so the lists must have arrived.
			if not wait_for("the subscribed lists", lists, 240, step=5):
				check(False, "the subscribed lists fetched, for a generic rule")
			else:
				files.seen.clear()
				open_url(f"http://127.0.0.1:{port}/styled", wait=15)
				shown = probe("getComputedStyle(document.querySelector('.adsbygoogle-box'))"
				              ".display").strip()
				check(shown == "none", f"the element is hidden ({shown})")
				time.sleep(3)
				told = [p for p, _ in files.seen if p.startswith("/csp-report")]
				check(not told, f"and the page's policy was told of nothing ({told})")

			print("\n== a video on a page is found and downloaded, its stream assembled ==")
			# Media is one of the aims, and nothing on Android checked it. Four
			# seconds of ffmpeg's test pattern cut into two HLS segments; the
			# page plays it, the Media button counts it, and Download fetches
			# the playlist and both segments and writes them as one file.
			import shutil
			if not shutil.which("ffmpeg"):
				print("  --    not checked: no ffmpeg on this machine to make a stream with")
			else:
				with tempfile.TemporaryDirectory() as hls_dir:
					encoded = subprocess.run(
					  ["ffmpeg", "-loglevel", "error", "-y", "-f", "lavfi", "-i",
					   "testsrc=size=320x240:rate=25", "-f", "lavfi", "-i", "sine=frequency=440",
					   "-t", "4", "-c:v", "libx264", "-preset", "veryfast", "-g", "50", "-c:a", "aac",
					   "-shortest", "-f", "hls", "-hls_time", "2", "-hls_playlist_type", "vod",
					   "-hls_segment_filename", os.path.join(hls_dir, "seg%d.ts"),
					   os.path.join(hls_dir, "index.m3u8")], capture_output=True, timeout=120)
					check(encoded.returncode == 0, "a two-segment HLS stream to serve")
					files.hls = hls_dir
					folder = f"/sdcard/Android/data/{APP}/files/Download"
					# Named after the page, since the playlist is index.m3u8
					# (`stream_save_name`); a second save is numbered rather
					# than written over the first.
					saved, again = f"{folder}/A video.ts", f"{folder}/A video (2).ts"
					adb("shell", "rm", "-f", f"'{saved}'", f"'{again}'")
					files.seen.clear()
					open_url(f"http://127.0.0.1:{port}/vpage", wait=15)
					check(tap("Media (1)", limit=30), "the Media button counts the stream, and opens")
					time.sleep(3)
					adb("shell", "uiautomator", "dump", "/sdcard/ui.xml")
					tree = et.fromstring(adb("shell", "cat", "/sdcard/ui.xml") or "<x/>")
					row = [n for n in tree.iter("node")
					       if (n.get("content-desc") or "").startswith("index.m3u8")]
					check(bool(row), "the dialog lists the playlist")
					if row:
						# The row's buttons are not in the accessibility tree:
						# Download is the right-hand one, near the window's edge.
						y1, y2 = map(int, re.findall(r"\d+", row[0].get("bounds"))[1::2])
						def size_of(path):
							return adb("shell", "stat", "-c", "%s", f"'{path}'").strip()
						adb("shell", "input", "tap", "949", str((y1 + y2) // 2))
						got = wait_for("the assembled file", lambda: size_of(saved) != "", 60, step=3)
						same = False
						joined = b"".join(open(os.path.join(hls_dir, f"seg{i}.ts"), "rb").read()
						                  for i in range(2))
						if got:
							time.sleep(2)
							local = os.path.join(hls_dir, "got.ts")
							adb("pull", saved, local)
							same = open(local, "rb").read() == joined
						check(got and same,
						      "Download wrote both segments as one stream, byte for byte, "
						      "named after the page")
						adb("shell", "input", "tap", "949", str((y1 + y2) // 2))
						second = wait_for("the second save", lambda: size_of(again) != "", 60, step=3)
						check(second and size_of(saved) == str(len(joined)),
						      "a second save is numbered, and the first is left as it was")
					files.hls = ""
					adb("shell", "input", "keyevent", "KEYCODE_BACK")

			print("\n== a paywalled page is shown as a crawler is sent it ==")
			# hydra's own fetch, from the phone: through `adb reverse` like the
			# page, and over the OpenSSL the package carries for https.
			open_url(f"http://127.0.0.1:{port}/story", wait=15)
			text = ""
			for _ in range(10):
				text = probe("document.body.innerText").strip()
				if "only a crawler" in text:
					break
				time.sleep(2)
			check(text.count("only a crawler is sent") == 12 and "Subscribe" not in text,
			      f"the tab shows the crawler's copy, all twelve paragraphs ({len(text)} chars)")
			asked = sum(1 for p, _ in files.seen if p == "/story")
			check(asked >= 7, f"the page, and once per client ({asked} requests)")

			print("\n== a magnet link from another app is downloaded by BitTorrent ==")
			# libtorrent is embedded on Android as on the desktop
			# (tool/build-libtorrent-android.sh). A seeder on this machine,
			# built from tool/torrent_seeder.cpp against the host's libtorrent,
			# serves 4 MiB of known bytes through `adb reverse`, and the magnet
			# names it as its peer -- no tracker, no DHT, no internet. The
			# magnet arrives the way a tap in another app sends it.
			import shutil
			seeder_src = os.path.join(HERE, "torrent_seeder.cpp")
			flags = subprocess.run(["pkg-config", "--cflags", "--libs", "libtorrent-rasterbar"],
			                       capture_output=True, text=True)
			if flags.returncode != 0 or not shutil.which("g++"):
				print("  --    not checked: no libtorrent-rasterbar or g++ on this machine to seed with")
			else:
				with tempfile.TemporaryDirectory() as seed_dir:
					seeder = os.path.join(seed_dir, "torrent_seeder")
					built = subprocess.run(["g++", "-Os", "-std=c++17", seeder_src, "-o", seeder]
					                       + flags.stdout.split(), capture_output=True, text=True,
					                       timeout=300)
					check(built.returncode == 0, "the seeder builds: " + built.stderr[-200:])
					seed_port = 18744
					adb("reverse", f"tcp:{seed_port}", f"tcp:{seed_port}")
					done_file = f"/sdcard/Android/data/{APP}/files/Download/hydra-check.bin"
					adb("shell", "rm", "-f", done_file)
					# 256 KiB/s: sixteen seconds for the 4 MiB, long enough to
					# leave the app while it is still moving.
					proc = subprocess.Popen([seeder, seed_dir, str(seed_port), "180", "262144"],
					                        stdout=subprocess.PIPE, text=True)
					try:
						magnet = proc.stdout.readline().strip()
						check(magnet.startswith("magnet:?xt="), f"the seeder offers {magnet[:60]}")
						adb("shell", "am", "start", "-a", "android.intent.action.VIEW",
						    "-d", f"'{magnet}'", "-n", f"{APP}/.HydraActivity")
						# The consent BitTorrent asks for, once a session.
						check(tap("Yes", limit=40, exact=True),
						      "it is taken as a download, and asks consent for BitTorrent")
						# **Then the app leaves the screen**, as it does on a
						# phone most of the time a download takes. The transfer
						# service holds the process in the foreground while it
						# moves (`TransferService`).
						def serving():
							return "TransferService" in adb("shell", "dumpsys", "activity",
							                                 "services", APP)
						check(wait_for("the transfer service", serving, 15, step=1),
						      "a foreground service holds the download while it moves")
						adb("shell", "input", "keyevent", "KEYCODE_HOME")
						def landed():
							return "4194304" in adb("shell", "stat", "-c", "%s", done_file)
						got = wait_for("the torrent's file", landed, 90, step=3)
						check(got, "and it finishes with the browser in the background")
						check(wait_for("the service to stop", lambda: not serving(), 15, step=1),
						      "the service goes when nothing is moving")
						same = False
						if got:
							local = os.path.join(seed_dir, "got.bin")
							adb("pull", done_file, local)
							with open(local, "rb") as a, open(os.path.join(seed_dir, "hydra-check.bin"), "rb") as b:
								same = a.read() == b.read()
						check(got and same, "the 4 MiB arrived, byte for byte what was seeded")
					finally:
						proc.terminate()
						proc.wait(timeout=10)

					# **A .torrent linked from a page**, served by type from an
					# address that says nothing -- `/download.php?id=1` -- as
					# tracker sites do. A second swarm (another name, another
					# info-hash) so the first, still seeding in hydra, is not
					# the same torrent added twice.
					page_file = f"/sdcard/Android/data/{APP}/files/Download/hydra-page.bin"
					adb("shell", "rm", "-f", page_file)
					# A .torrent names no peer, so the seeder dials hydra: through
					# `adb forward` to the port libtorrent listens on there.
					adb("forward", "tcp:16881", "tcp:6881")
					proc = subprocess.Popen([seeder, seed_dir, str(seed_port), "180", "0",
					                         "hydra-page.bin"], stdout=subprocess.PIPE, text=True,
					                        env=dict(os.environ, HYDRA_SEED_CONNECT="127.0.0.1:16881"))
					try:
						proc.stdout.readline()
						with open(os.path.join(seed_dir, "hydra-page.bin.torrent"), "rb") as t:
							files.torrent = t.read()
						files.seen.clear()
						open_url(f"http://127.0.0.1:{port}/tpage", wait=12)
						adb("shell", "input", "tap", "540", "1200")
						fetched = wait_for("the .torrent fetched", lambda: any(
						  p.startswith("/download.php") for p, _ in files.seen), 30, step=2)
						check(fetched, "tapping the link asked for the .torrent")
						def landed_page():
							return "4194304" in adb("shell", "stat", "-c", "%s", page_file)
						check(wait_for("the linked torrent's file", landed_page, 90, step=3),
						      "and it was started as a torrent, its 4 MiB downloaded")
					finally:
						proc.terminate()
						proc.wait(timeout=10)

					# **And one opened from the Downloads collection**, the way a
					# file manager hands it over: a content: address with a read
					# grant, which hydra copies before the grant lapses. A third
					# swarm, for the same reason as the second.
					file_out = f"/sdcard/Android/data/{APP}/files/Download/hydra-file.bin"
					adb("shell", "rm", "-f", file_out)
					proc = subprocess.Popen([seeder, seed_dir, str(seed_port), "180", "0",
					                         "hydra-file.bin"], stdout=subprocess.PIPE, text=True,
					                        env=dict(os.environ, HYDRA_SEED_CONNECT="127.0.0.1:16881"))
					try:
						proc.stdout.readline()
						shared = f"/sdcard/Download/hydra-file-{int(time.time())}.torrent"
						adb("push", os.path.join(seed_dir, "hydra-file.bin.torrent"), shared)
						adb("shell", "content", "call", "--uri", "content://media", "--method",
						    "scan_volume", "--arg", "external_primary")
						rows = adb("shell", "content", "query", "--uri",
						           "content://media/external/downloads", "--projection",
						           "_id:_display_name")
						row = [l for l in rows.splitlines() if os.path.basename(shared) in l]
						item = re.search(r"_id=(\d+)", row[0]).group(1) if row else ""
						check(bool(item), f"the .torrent is in the shared Downloads ({item})")
						adb("shell", "am", "start", "-a", "android.intent.action.VIEW",
						    "-t", "application/x-bittorrent",
						    "-d", f"content://media/external/downloads/{item}",
						    "--grant-read-uri-permission", "-n", f"{APP}/.HydraActivity")
						def landed_file():
							return "4194304" in adb("shell", "stat", "-c", "%s", file_out)
						check(wait_for("the opened torrent's file", landed_file, 90, step=3),
						      "opened from Downloads, it was started as a torrent, its 4 MiB downloaded")
						adb("shell", "rm", "-f", shared)
					finally:
						proc.terminate()
						proc.wait(timeout=10)
						adb("reverse", "--remove", f"tcp:{seed_port}")
						adb("forward", "--remove", "tcp:16881")

			# **Checks of the lists against real sites**, last: each moves the
			# tab somewhere else, and the lists have been in force since the
			# ad_status check above.

			print("\n== a tracker's parameter leaves the address ==")
			open_url("https://example.com/?fbclid=abc&id=7")
			href = probe("location.href").strip()
			check(href == "https://example.com/?id=7",
			      f"opened from outside: fbclid taken off ({href})")
			probe("(function(){location.href='https://example.com/?gclid=zz&q=2';return 'nav'})()")
			time.sleep(8)
			href = probe("location.href").strip()
			check(href == "https://example.com/?q=2",
			      f"navigated to by the page: gclid taken off ({href})")

			print("\n== a page a list says not to visit is refused, with a way through ==")
			# 7zip.es is a fake download site in uBlock's Badware list, and
			# answers over valid TLS, which vlc.de does not on this emulator.
			open_url("https://7zip.es/")
			shown = json.loads(probe("JSON.stringify({t: document.title, h: location.host,"
			                         " w: (document.querySelector('a.through') || {}).href || ''})")
			                   .strip() or "{}")
			check(shown.get("t", "").startswith("Blocked:") and shown.get("h") == "7zip.es",
			      f"the warning in its place ({shown.get('t')})")
			check("hydra-proceed=" in shown.get("w", ""), "with a way through")
			probe("(function(){location.href='https://7zip.es/?hydra-proceed=forged';return 'nav'})()")
			time.sleep(8)
			title = probe("document.title").strip()
			check(title.startswith("Blocked:"), f"a token the warning did not make opens nothing ({title})")
			probe("(function(){document.querySelector('a.through').click();return 'clicked'})()")
			def through():
				t = probe("document.title + ' | ' + location.href").strip()
				return t and not t.startswith("Blocked:") and "7zip.es" in t \
				   and "hydra-proceed" not in t
			check(wait_for("the page past the warning", through, 30, step=3),
			      "the warning's own way through opens the site, token left off")

			print("\n== a list's procedural rule hides by what an element says ==")
			# dailymail's own rule, `.pufftext:has-text(/SPONSORED/):upward(2)`,
			# on two puffs planted alike but for their text -- the site's layout
			# changes, the rule's subject is what is under test. Its robots.txt
			# rather than its front page: the rule is the site's, not the
			# page's, and the front page made qemu itself take SIGSEGV under
			# SwiftShader in 4 loads of 7 on 2026-11-08.
			open_url("https://www.dailymail.com/robots.txt", wait=12)
			probe("(function(){var mk=function(id,t){var o=document.createElement('div');o.id=id;"
			      "o.innerHTML='<div><div class=\"pufftext\"><span>'+t+'</span></div></div>';"
			      "document.body.appendChild(o);};mk('hc-sp','SPONSORED');mk('hc-no','Story');"
			      "return 'planted'})()")
			time.sleep(3)
			state = probe("JSON.stringify({sp:getComputedStyle(document.getElementById('hc-sp')).display,"
			              "no:getComputedStyle(document.getElementById('hc-no')).display,"
			              "inline:document.getElementById('hc-sp').getAttribute('style')})").strip()
			check('"sp":"none"' in state and '"no":"block"' in state and '"inline":null' in state,
			      f"the sponsored one hidden by a marker, its twin shown ({state})")
			probe("(function(){document.querySelector('#hc-sp span').textContent='Story';return 'flip'})()")
			time.sleep(3)
			state = probe("getComputedStyle(document.getElementById('hc-sp')).display").strip()
			check(state == "block", f"and shown again once it says something else ({state})")

			print("\n== Zap an Element picks what a finger taps ==")
			# The picker reaches the page through the bridge Android emulates,
			# and had never been tried on a phone. A pick goes on to filter
			# evolution, which has no model here, so the status line is the
			# witness: it leaves the picker's prompt, and is not "cancelled".
			# Whatever a section before this one left open -- the Downloads
			# window, a consent box -- Back closes, as the shell's Back does.
			for _ in range(4):
				if on_screen("Tools"):
					break
				adb("shell", "input", "keyevent", "4")
				time.sleep(2)
			open_url(f"http://127.0.0.1:{port}/zap", wait=12)
			ok = open_menu("Tools") and tap("Zap an Element")
			check(ok, "Tools, Zap an Element")
			time.sleep(3)
			# The status line is painted by Qt and is not in the tree a test
			# can read, so the page is the witness: the picker takes a tap in
			# the capture phase and the ad's own handler never hears it; the
			# next tap, with the picker gone, it does.
			adb("shell", "input", "tap", "540", "1170")
			time.sleep(3)
			first = probe("String(window.__clicks || 0)").strip()
			adb("shell", "input", "tap", "540", "1170")
			time.sleep(3)
			second = probe("String(window.__clicks || 0)").strip()
			check(first == "0" and second == "1",
			      f"the picker took the first tap, and let go of the next ({first}, {second})")

			print("\n== File > Save Page puts a web archive in Downloads ==")
			# Greyed on Android until 2026-11-02: the WebView saves a page as
			# a web archive, published into the shared Downloads.
			for _ in range(4):
				if on_screen("Tools"):
					break
				adb("shell", "input", "keyevent", "4")
				time.sleep(2)
			open_url(f"http://127.0.0.1:{port}/article", wait=12)
			ok = open_menu("File") and tap("Save Page")
			check(ok, "File, Save Page")
			# The status line is Qt's own painting and not in the readable
			# tree, so the file is the witness.
			def archived():
				listed = adb("shell", "ls", "/sdcard/Download/").split("\n")
				return [f.strip() for f in listed
				        if f.strip().startswith("Rivers rise") and f.strip().endswith(".mht")]
			wait_for("the archive in Downloads", lambda: bool(archived()), 30, step=2)
			archive = archived()
			check(bool(archive), f"the archive is in Downloads ({archive})")
			made = (made if "made" in locals() else set()) | set(archive)

			print("\n== View Page Source shows the page's HTML ==")
			open_url(f"http://127.0.0.1:{port}/article", wait=12)
			ok = open_menu("View") and tap("View Page Source")
			check(ok, "View, View Page Source")
			time.sleep(8)
			# Chromium's own source viewer -- Android's WebView has it too,
			# with its "Line wrap" box above the markup.
			shown = probe("document.body ? document.body.innerText.slice(0, 2000) : ''").strip()
			check("<title>Rivers rise</title>" in shown,
			      f"the new tab shows the markup ({shown[:120]!r})")

			print("\n== closing the tab in front brings up its neighbour ==")
			def nodes():
				adb("shell", "uiautomator", "dump", "/sdcard/ui.xml")
				tree = et.fromstring(adb("shell", "cat", "/sdcard/ui.xml") or "<x/>")
				return [(n.get("content-desc") or n.get("text") or "",
				         [int(v) for v in re.findall(r"\d+", n.get("bounds") or "")],
				         n.get("class") or "") for n in tree.iter("node")]
			def tabs():
				return adb("shell", "run-as", APP, "cat", "files/tree.txt")
			# Fresh each time: after a menu closes the window's controls leave
			# the accessibility tree.
			adb("shell", "am", "force-stop", APP)
			open_url(f"http://127.0.0.1:{port}/article", wait=15)
			before = tabs().count(f"127.0.0.1:{port}/")
			check(tap("Tab tree", exact=False), "the tree opens")
			time.sleep(3)
			seen = nodes()
			row = [n for n in seen if n[0].startswith("Rivers rise")]
			area = [n for n in seen if n[0].startswith("Tab tree, Open tabs")]
			check(bool(row and area), "the page's row is on screen")
			if row and area:
				y = (row[-1][1][1] + row[-1][1][3]) // 2
				# A fixed step past the row's text, which ends where the tree's
				# viewport does less the X and the grip beside it.
				x = row[-1][1][2] + 15
				# Twice at once: the second lands where the row below now is.
				adb("shell", f"input tap {x} {y}; input tap {x} {y}")
				# The tree is saved a moment after it changes.
				time.sleep(6)
				check(tabs().count(f"127.0.0.1:{port}/") == before - 1,
				      "a doubled tap on the X closes one tab")
				adb("shell", "input", "tap", str(area[0][1][2] + 90), "1500")
				time.sleep(4)
				seen = [n[0] for n in nodes()]
				check(not any("Editing the address" in n for n in seen),
				      "a tap beside the drawer leaves no address editor over the toolbar")
				check(any(n.startswith("Back") for n in seen), "and the toolbar is all there")
				url = probe("location.href").strip()
				check(url.startswith("http"), f"the neighbour is in front ({url[:60]})")

			print("\n== a tap on the menu bar shuts the drawer and opens the menu ==")
			adb("shell", "am", "force-stop", APP)
			open_url(f"http://127.0.0.1:{port}/article", wait=15)
			check(tap("Tab tree", exact=False), "the tree opens")
			time.sleep(3)
			check(tap("File", exact=True), "File, with the drawer open")
			time.sleep(3)
			check(on_screen("New Tab"), "and the menu is up, from the one tap")
			adb("shell", "input", "tap", "540", "1900")
			time.sleep(3)

			print("\n== a dropdown in the shield can be picked from, and shuts ==")
			adb("shell", "am", "force-stop", APP)
			open_url(f"http://127.0.0.1:{port}/article", wait=15)
			check(tap("Shield", exact=False), "the shield opens")
			time.sleep(4)
			combo = [n for n in nodes() if n[2].endswith("Spinner")]
			check(bool(combo), "with its scope dropdown")
			if combo:
				x1, y1, x2, y2 = combo[0][1]
				cx, cy = (x1 + x2) // 2, (y1 + y2) // 2
				adb("shell", "input", "tap", str(cx), str(cy))
				time.sleep(3)
				adb("shell", "input", "tap", str(cx), "1400")
				time.sleep(3)
				adb("shell", "input", "tap", str(cx), str(cy))
				time.sleep(3)
				adb("shell", "input", "tap", str(cx), str(y1 + (y2 - y1) * 5 // 2))
				time.sleep(3)
				check(any("Global" in n[0] for n in nodes() if n[2].endswith("Spinner")),
				      "the last row is picked after an outside tap shut the list")
			check(tap("Done", exact=True), "Done leaves it")

			# **A stand-in for the real app, by its package name**, claiming the
			# bankid scheme and app.bankid.com, and not approved for that host,
			# which is what a phone can look like. Manifest only: its activity is
			# the platform's own. Each link is one a real page uses, and the
			# tapped ones are tapped, because a link needs a person.
			print("\n== a link that is not a web page reaches its app ==")
			with tempfile.TemporaryDirectory() as stand:
				check(build_stand_in(stand), "the stand-in for BankID builds")
				print(adb("install", "-r", os.path.join(stand, "bankid.apk"),
				          timeout=120).strip().splitlines()[-1:])
			def in_front():
				return " ".join(l for l in adb("shell", "dumpsys", "activity", "activities")
				                .splitlines() if "ResumedActivity" in l)
			def tapped(to):
				adb("shell", "am", "force-stop", APP)
				adb("shell", "am", "force-stop", "com.bankid.bus")
				open_url(f"http://127.0.0.1:{port}/launch?to=" +
				         urllib.parse.quote(to, safe=""), wait=15)
				adb("shell", "input", "tap", "540", "1400")
				time.sleep(5)
				return in_front()
			def unprompted(to):
				adb("shell", "am", "force-stop", APP)
				adb("shell", "am", "force-stop", "com.bankid.bus")
				open_url(f"http://127.0.0.1:{port}/auto?to=" +
				         urllib.parse.quote(to, safe=""), wait=18)
				return in_front()
			check("com.bankid.bus" in tapped("bankid:///?autostarttoken=t1&redirect=null"),
			      "a tapped bankid: link opens the app")
			check("com.bankid.bus" in tapped("intent:///?autostarttoken=t2#Intent;"
			                                 "scheme=bankid;package=com.bankid.bus;end"),
			      "so does an intent: link naming it")
			check("com.bankid.bus" in tapped("https://app.bankid.com/?autostarttoken=t3"
			                                 "&redirect=null"),
			      "and an https one, with the app not approved for the host")
			check("com.bankid.bus" in unprompted("bankid:///?autostarttoken=t4&redirect=null"),
			      "and a bank's page sending itself there with nobody tapping")
			check(APP in unprompted("tel:123"),
			      "but no other app starts without a tap")
			check(APP in tapped("intent:#Intent;action=android.intent.action.VIEW;"
			                    "component=com.bankid.bus/android.app.Activity;end"),
			      "and a link cannot name a component")
			tapped(f"intent://x#Intent;scheme=hydra-none;S.browser_fallback_url=" +
			       urllib.parse.quote(f"http://127.0.0.1:{port}/article", safe="") + ";end")
			time.sleep(8)
			check("/article" in probe("location.href"),
			      "and with no app, an intent: link's fallback address loads")
			adb("uninstall", "com.bankid.bus")
		finally:
			adb("reverse", "--remove", f"tcp:{port}")
			# The AVD keeps its data between runs, so what this run wrote
			# into it is taken out again, by name.
			for name in [files.name] + sorted(made if "made" in locals() else []):
				# Quoted: adb joins its arguments into one shell line, and a
				# PDF is named after its page, spaces and all.
				adb("shell", "rm", "-f", f"'/sdcard/Download/{name}'",
				    f"'/sdcard/Android/data/{APP}/files/Download/{name}'")
			server.shutdown()
			server.server_close()
	except emulator_died as x:
		# Not a check that failed: nothing after this point was tested.
		print(f"\nSTOPPED: {x}")
		failures.append(str(x))
	finally:
		try:
			adb("emu", "kill", timeout=20)
		except subprocess.TimeoutExpired:
			pass
		try:
			emu.wait(60)
		except subprocess.TimeoutExpired:
			os.killpg(emu.pid, signal.SIGKILL)
			emu.wait(20)
		print(f"\nemulator stopped (exit {emu.returncode})")

	print(f"\n{len(failures)} failed" + (": " + "; ".join(failures) if failures else ""))
	return 1 if failures else 0

# Guarded, so the request handler can be imported to serve these pages to a
# device by hand while a check is being written.
if __name__ == "__main__":
	sys.exit(main())
