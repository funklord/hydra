#!/usr/bin/env python3
"""A private window leaves nothing (project.md #private-window).

	test/live/private_window.py [HYDRA]

The real program, on a screen of its own (Xvfb) and in a home of its own, made
here. A page it opens sets a cookie and writes local storage, and the proof is
the home: every file in it, compared before and after. Beside it an ordinary
Hydra is run over the same home and has to leave all of it -- the control,
without which a comparison that looked in the wrong place would pass.

Bounded: each wait by a deadline, and what was started is ended here.
"""

import hashlib
import http.server
import os
import signal
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent.parent
HYDRA = Path(sys.argv[1] if len(sys.argv) > 1 else ROOT / "build/hydra").resolve()
MARK = "privatemark7351"
PAGE = ("""<!doctype html><title>%s title</title><body><a id=a href="/other">x</a><script>
const had = document.cookie + '|' + (localStorage.getItem('k') || '');
localStorage.setItem('k', '%s-storage');
document.cookie = 'script=%s; max-age=900000';
fetch('/report?had=' + encodeURIComponent(had));
</script>""" % (MARK, MARK, MARK)).encode()

passed = failed = 0
asked = []


def check(ok, what):
	global passed, failed
	passed, failed = passed + bool(ok), failed + (not ok)
	print("  %s  %s" % ("ok  " if ok else "FAIL", what), flush=True)


class Site(http.server.BaseHTTPRequestHandler):
	def do_GET(self):
		asked.append((self.path, self.headers.get("Cookie", "")))
		self.send_response(200)
		self.send_header("Content-Type", "text/html")
		self.send_header("Cache-Control", "max-age=90000")
		self.send_header("Set-Cookie", "login=%s; Max-Age=900000; Path=/" % MARK)
		self.send_header("Content-Length", str(len(PAGE)))
		self.end_headers()
		self.wfile.write(PAGE)

	def log_message(self, *_):
		pass


def files_of(top):
	out = {}
	for p in sorted(Path(top).rglob("*")):
		if p.is_symlink():
			out[str(p)] = "-> " + os.readlink(p)
		elif p.is_file():
			out[str(p)] = hashlib.sha256(p.read_bytes()).hexdigest()
	return out


def holding(top, mark):
	"""The files under `top` with the mark in them, as text or as UTF-16."""
	wanted = (mark.encode(), mark.encode("utf-16-le"))
	return [str(p) for p in Path(top).rglob("*")
	        if p.is_file() and not p.is_symlink() and any(w in p.read_bytes() for w in wanted)]


def until(seconds, f):
	end = time.monotonic() + seconds
	while time.monotonic() < end:
		if f():
			return True
		time.sleep(0.1)
	return False


def main():
	if not os.access(HYDRA, os.X_OK):
		sys.exit("no hydra at %s" % HYDRA)
	server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Site)
	threading.Thread(target=server.serve_forever, daemon=True).start()
	site = "http://127.0.0.1:%d/" % server.server_port

	with tempfile.TemporaryDirectory(prefix="hydra-private-test-") as scratch:
		home, run = Path(scratch, "home"), Path(scratch, "run")
		data = home / ".local/share/Hydra"
		for d in (home, run, data, home / ".config/hydra", data / "yt-dlp", data / "filters-subscribed"):
			d.mkdir(parents=True, exist_ok=True)
		run.chmod(0o700)
		(data / "tree.txt").write_text("")
		(data / "yt-dlp/keep").write_text("the updated yt-dlp")
		(data / "filters-subscribed/list.txt").write_text("! a list\n")
		(home / ".config/hydra/hydra.ini").write_text(
		  "[ui]\nappearance=dark\n[phoneLink]\nhost=%s\n[siteApps]\nmessengerBackground=true\n" % ("ab" * 32))
		read, write = os.pipe()
		screen = subprocess.Popen(["Xvfb", "-displayfd", str(write), "-screen", "0", "1280x900x24", "-nolisten", "tcp"],
		                          pass_fds=(write,), stderr=subprocess.DEVNULL)
		os.close(write)
		display = ":" + os.fdopen(read).readline().strip()
		env = {k: v for k, v in os.environ.items()
		       if k in ("PATH", "LANG", "LD_LIBRARY_PATH") or k.startswith("QT")}
		env.update(HOME=str(home), XDG_RUNTIME_DIR=str(run), DISPLAY=display, TMPDIR=scratch,
		           DBUS_SESSION_BUS_ADDRESS="disabled:", QT_QPA_PLATFORM="xcb")
		started = []

		def start(*args, **more):
			log = open(Path(scratch, "log-%d" % len(started)), "w+")
			p = subprocess.Popen([str(HYDRA), *args], env={**env, **more}, stdout=log, stderr=log, cwd=scratch)
			started.append((p, log))
			return p

		def said(p):
			log = next(l for q, l in started if q is p)
			log.flush()
			return Path(log.name).read_text(errors="replace")

		def left():
			return [p.name for p in run.iterdir() if p.name.startswith("hydra-private-")]

		def visited(p, count=1):
			"""The page has run its script, and what it wrote has had time to reach a disk."""
			ok = until(40, lambda: sum(a[0].startswith("/report") for a in asked) >= count)
			time.sleep(3)
			return ok and p.poll() is None

		def end(p, how=signal.SIGTERM):
			p.send_signal(how)
			try:
				return p.wait(30)
			except subprocess.TimeoutExpired:
				p.kill()
				return None

		try:
			before = files_of(home)
			print("\n== a private window ==")
			w = start("--private", site)
			check(visited(w), "the page is opened in it")
			check("the engine agrees" in said(w), "the engine is off the record")
			check(len(left()) == 1, "its files are in one directory: %s" % left())
			mine = run / left()[0] if left() else run
			ini = (mine / "config/hydra/hydra.ini").read_text()
			check("appearance=dark" in ini and "phoneLink" not in ini and "messengerBackground=false" in ini,
			      "it has the person's settings, and not the phone or Messenger")
			check((mine / "data/filters-subscribed/list.txt").exists(), "and their filter lists")
			check(os.stat(mine).st_mode & 0o77 == 0, "which nobody else can read")
			first = Path("/proc/%d/cmdline" % w.pid).read_bytes()
			w2 = start("--private", HYDRA_PRIVATE_OPEN=site)
			asked_before = len(asked)
			check(visited(w2, 2), "a second one opens beside it, with the address it was handed")
			check(site.encode() not in Path("/proc/%d/cmdline" % w2.pid).read_bytes() and first,
			      "which is not in its arguments")
			check(all(not a[1] for a in asked[asked_before:] if a[0] == "/"), "it has none of the first one's cookies")
			check(end(w2) is not None and left() == [mine.name], "closed, its directory goes and the other's stays")
			check(end(w) is not None and left() == [], "and that one's when it closes")
			after = files_of(home)
			changed = sorted(k for k in before.keys() | after.keys() if before.get(k) != after.get(k))
			check(not changed, "not one file of the person's is new or changed%s" % (": %s" % changed if changed else ""))
			check((data / "yt-dlp/keep").read_text() == "the updated yt-dlp", "the yt-dlp it borrowed is still there")
			check(not holding(scratch, MARK) or not [f for f in holding(scratch, MARK) if "/log-" not in f],
			      "and the page is named in no file anywhere")

			print("\n== killed ==")
			del asked[:]
			k = start("--private", site)
			check(visited(k), "the page is opened in it")
			end(k, signal.SIGKILL)
			check(len(left()) == 1, "killed, it leaves its directory")

			print("\n== an ordinary one, the control ==")
			del asked[:]
			o = start(site)
			check(visited(o), "the page is opened in it")
			check(left() == [], "it has removed what the killed one left")
			check(not asked[0][1], "the site knows nothing of the visits before")
			end(o)
			marked = [f for f in holding(home, MARK)]
			check(len(marked) >= 2, "and the same look at the home finds it in %d files" % len(marked))

			print("\n== refused ==")
			r = start("--private", str(data / "tree.txt"))
			check(r.wait(20) == 2 and "has no tree" in said(r) and left() == [], "a tree file is refused, and nothing is left")
		finally:
			for p, log in started:
				if p.poll() is None:
					p.kill()
					p.wait(10)
				log.close()
			if failed:
				for _, log in started:
					print("--- %s\n%s" % (log.name, Path(log.name).read_text(errors="replace")[-2500:]))
			screen.terminate()
			screen.wait(10)
	print("\n%d passed, %d failed" % (passed, failed))
	return 1 if failed else 0


if __name__ == "__main__":
	sys.exit(main())
