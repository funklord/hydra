#!/usr/bin/env python3
"""`hydra --messages --read`, against a stand-in for the running Hydra
(project.md #messenger-pace). Facebook is nowhere in it.

	test/live/read_command.py [--give-up] [HYDRA]

The stand-in listens where the running copy would, in a home and a runtime
directory made here, and answers from a script. Bounded: each run of the
command by a timeout, and the stand-in ends with this process.
"""

import hashlib
import json
import os
import socket
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent.parent
arguments = [a for a in sys.argv[1:] if a != "--give-up"]
HYDRA = Path(arguments[0] if arguments else ROOT / "build/hydra").resolve()

passed = failed = 0


def check(ok, what):
	global passed, failed
	passed, failed = passed + bool(ok), failed + (not ok)
	print("  %s  %s" % ("ok  " if ok else "FAIL", what), flush=True)


class stand_in:
	"""Answers one connection after another; `status` is what read-status
	is told, in turn, the last of them from then on."""

	def __init__(self, path):
		self.status, self.asked = [], []
		self.server = socket.socket(socket.AF_UNIX)
		self.server.bind(str(path))
		self.server.listen(8)
		threading.Thread(target=self.serve, daemon=True).start()

	def serve(self):
		while True:
			peer, _ = self.server.accept()
			with peer:
				peer.settimeout(5)
				data = b""
				while not data.endswith(b"\n"):
					piece = peer.recv(4096)
					if not piece:
						break
					data += piece
				request = data.decode().lstrip("\x1b").rstrip("\n")
				self.asked.append(request)
				peer.sendall(self.answer(request).encode() + b"\n")
				try:
					peer.recv(1)   # until it has been read
				except OSError:
					pass

	def answer(self, request):
		word = request.split("\t")[0]
		if word == "read-thread":
			return "reading"
		if word == "read-status":
			return self.status.pop(0) if len(self.status) > 1 else self.status[0]
		return "saved" if word == "save-site-apps" else "cancelled"


def main():
	with tempfile.TemporaryDirectory(prefix="hydra-read-") as scratch:
		data, runtime = Path(scratch, "data"), Path(scratch, "run")
		store = data / "Hydra"
		store.mkdir(parents=True)
		runtime.mkdir(mode=0o700)
		lines = [{"id": "m%d" % i, "text": "line %d" % i} for i in range(3)]
		(store / "site-apps.json").write_text(json.dumps(
			{"version": 1, "sites": {"messenger": [{"id": "500", "title": "Dag", "lines": lines}]}}))
		digest = hashlib.sha1(str(store).encode()).hexdigest()[:16]
		hydra = stand_in(runtime / ("hydra-%s.socket" % digest))
		home = dict(os.environ, HOME=scratch, XDG_DATA_HOME=str(data), XDG_RUNTIME_DIR=str(runtime),
		            QT_QPA_PLATFORM="offscreen")

		def read(status, *more, limit=60):
			hydra.status, hydra.asked = status, []
			return subprocess.run([HYDRA, "--messages", "--read", "500", *more], env=home,
			                      capture_output=True, text=True, timeout=limit)

		if "--give-up" in sys.argv:
			began = time.monotonic()
			r = read(["reading 3 shown 3 asks 2"], limit=700)
			took = time.monotonic() - began
			check(r.returncode == 1 and 590 < took < 680, "it gives up on one that does not move (%d s)" % took)
			check("read-cancel\t500" in hydra.asked, "and has the reading ended")
			check(r.stdout.count("\n") == 3, "and prints what was read (%d lines)" % r.stdout.count("\n"))
			return

		r = read(["reading 3 shown 1 asks 1", "done 3 start"], "--older", "all")
		check(r.returncode == 0 and r.stdout.count("\n") == 3 and "back to the start" in r.stderr,
		      "a reading is followed to its end and printed (%s)" % r.stderr.strip())
		check(hydra.asked[0] == "read-thread\t500\t-1", "kept lines are not asked for again (%r)" % hydra.asked[0])
		read(["done 3"], "--older", "all", "--again", "--structure")
		check(hydra.asked[0].split("\t")[3:] == ["structure", "again"], "unless told to (%r)" % hydra.asked[0])
		r = read(["reading 3 shown 2 asks 2", "failed: the page could not be loaded"])
		check(r.returncode == 1 and r.stdout.count("\n") == 3 and "could not be loaded" in r.stderr,
		      "one that fails says so, and what was read is printed (%d lines)" % r.stdout.count("\n"))
		r = read(["reading 3 shown 2 asks 60 until 14:05", "done 3 limit"])
		check("until 14:05" in r.stderr and "the most Facebook is asked" in r.stderr,
		      "a wait, and the limit of one reading, are said (%s)" % r.stderr.strip().replace("\n", " / "))


main()
print("%d passed, %d failed" % (passed, failed))
sys.exit(1 if failed or not passed else 0)
