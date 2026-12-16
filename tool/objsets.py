#!/usr/bin/env python3
"""Per-binary link sets for the test tree, computed by fmake.

`test/Makefile` used to build one `libhydra_app.a` and link every binary
against it. That is against a written rule in `build-and-commit.md` and it
cost what the rule says it costs: the archive is rebuilt when any of its
inputs changes and all seventy binaries then relink, measured at a flat 19s
whether the change reached three files or eight.

The archive was standing in for a computation -- which objects does this
binary actually need -- and fmake performs exactly that computation: compile,
read the symbol tables with `nm`, and close transitively over undefined
symbols. That is the same thing the linker does when deciding which members
to pull from an archive, so the answer is exact rather than a guess from the
include graph.

So: ask fmake once, rewrite its answer into the object names `test/Makefile`
uses, and write `test/objsets.mk`. No archive, and each binary relinks only
when something it genuinely contains has changed.

**The generated file carries the source list it was generated from**, and
`test/Makefile` refuses to build when that no longer matches the tree. A
generated file which silently describes a tree that has moved on is the exact
failure this project keeps finding, and a stale link set fails as an undefined
symbol a long way from the file somebody added.
"""

import os
import re
import shutil
import glob
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# fmake writes `$(FM_BUILD_DIR)/<path>.cpp.o`; test/Makefile has three object
# namespaces and they are not the same shape.
RE_APP  = re.compile(r"^\$\(FM_BUILD_DIR\)/src/(.+)\.cpp\.o$")
# What situ generated, in C.
RE_WIRE = re.compile(r"^\$\(FM_BUILD_DIR\)/src/wire/generated/(.+)\.c\.o$")
RE_MOC  = re.compile(r"^\$\(FM_BUILD_DIR\)/moc/src/moc_(.+)\.cpp\.o$")
RE_TMOC = re.compile(r"^\$\(FM_BUILD_DIR\)/moc/test/moc_(.+)\.cpp\.o$")
RE_SELF = re.compile(r"^\$\(FM_BUILD_DIR\)/test/(?:live/)?(.+)\.cpp\.o$")
# qtkit, the submodule compiled in: its sources, and the moc of a Q_OBJECT
# header in either of its two directories.
RE_QTKIT = re.compile(r"^\$\(FM_BUILD_DIR\)/qtkit/src/(.+)\.cpp\.o$")
RE_QTKIT_MOC = re.compile(r"^\$\(FM_BUILD_DIR\)/moc/qtkit/(?:include/qtkit|src)/moc_(.+)\.cpp\.o$")


def translate(obj, program):
	"""One fmake object path in test/Makefile's naming, or None to drop it."""
	m = RE_APP.match(obj)
	if m:
		return "$(BUILD_DIR)/app/%s.o" % m.group(1)
	m = RE_WIRE.match(obj)
	if m:
		return "$(BUILD_DIR)/wire/%s.o" % m.group(1)
	m = RE_MOC.match(obj)
	if m:
		return "$(BUILD_DIR)/moc/moc_%s.o" % m.group(1)
	m = RE_TMOC.match(obj)
	if m:
		return "$(BUILD_DIR)/tmoc/moc_%s.o" % m.group(1)
	m = RE_QTKIT.match(obj)
	if m:
		return "$(BUILD_DIR)/qtkit/%s.o" % m.group(1)
	m = RE_QTKIT_MOC.match(obj)
	if m:
		return "$(BUILD_DIR)/qtkit/moc_%s.o" % m.group(1)
	m = RE_SELF.match(obj)
	if m:
		# The program's own object is already the first prerequisite of the
		# link rule, so listing it again would put it on the command line
		# twice. Harmless to the linker, confusing to read.
		return None if m.group(1) == program else "$(BUILD_DIR)/%s.o" % m.group(1)
	return None


# **The test directory, named once.** It was spelled three different ways in
# this file and a rename to the singular changed one of them, which left the
# generator unable to list its own inputs -- while the file it generates, which
# had been corrected by hand, went on describing the tree correctly. A
# generated artifact that is right and a generator that cannot run is the worst
# arrangement of the two: nothing reports it until somebody needs to regenerate.
TESTS = "test"


def sources():
	"""Every source the test tree builds a program from, as the guard sees it."""
	out = []
	for d, pattern in ((TESTS, "test_"), (TESTS + "/live", "try_")):
		full = os.path.join(ROOT, d)
		for name in sorted(os.listdir(full)):
			if name.startswith(pattern) and name.endswith(".cpp"):
				out.append("%s/%s" % (d, name))
	return out


def main():
	# **fmake compiles the tree to answer this, so it needs the job limit the
	# rest of the build has.** Reading symbol tables means producing objects
	# first, and fmake defaults `-j` to the cpu count -- so this script, which
	# looks like a metadata step and is documented as a thing to run before
	# `make test`, was quietly the least bounded build in the project. Measured
	# once it was looked at: twelve concurrent compilers, on a machine already
	# under load from elsewhere.
	#
	# Two is the Makefile's `JOBS`, and the reason is written out there: each
	# live driver links Qt WebEngine, and unbounded parallelism has taken this
	# machine's desktop session down twice, the OOM killer taking dbus and
	# pipewire with it. A helper that bypasses that cap undoes the care taken
	# in the file that documents it.
	#
	# Overridable by the same name the Makefile uses, so `JOBS=8` means the
	# same thing to both and there is one habit rather than two.
	jobs = os.environ.get("JOBS", "2")

	# **Which fmake answered, recorded in what it produced.**
	#
	# This file is generated by a tool that is not in the tree, and there is no
	# way to ask that tool which build it is. `/usr/bin/fmake` here was a copy
	# ten days old while the source it came from had moved 86 commits; both
	# report `fmake 1.0`, so `--version` distinguishes nothing. The difference
	# between them was 23 targets silently dropped -- and the only reason that
	# surfaced at all is the missing-link-set check below, which fires long
	# after the fact and says nothing about why.
	#
	# So the path and its mtime go into the generated file. That is provenance
	# in the artifact rather than a line printed once and scrolled past: when
	# `objsets.mk` is wrong, the file itself says what made it. `FMAKE` names a
	# different one, which is what a machine with a stale install needs.
	fmake = os.environ.get("FMAKE") or shutil.which("fmake")
	if not fmake:
		return "no fmake on PATH, and FMAKE names none"
	stamp = time.strftime("%Y-%m-%d %H:%M",
	                       time.localtime(os.path.getmtime(fmake)))

	# **Provenance in the artifact did not stop it happening again, and the
	# reason it could not is in the paragraph above.** It says `--version`
	# distinguishes nothing. It does: every build prints `fmake 1.0` and then its
	# own build identity in parentheses, and those differ.
	#
	#     /usr/bin/fmake            fmake 1.0 (5af02348)
	#     ~/src/fmake/fmake         fmake 1.0 (c45bf146)
	#
	# Reported by fmake 2026-09-29, after this script's recorded path and mtime
	# failed a second time to stop the same substitution: `FMAKE` was unset, PATH
	# gave the packaged copy from 2026-08-04, and the failure it produced was
	# reported to fmake as a fault in their current build before anybody compared
	# the two binaries. The provenance was in the file the whole time, and a line
	# you have to already suspect is not a check.
	#
	# So the identity is what gets recorded and compared. It is the right
	# discriminator and the mtime is not: a rebuild moves the mtime whether or
	# not the tool changed, so an mtime comparison cries wolf on every build of
	# fmake and stays silent about a second copy with an older date. A different
	# identity may well be the one you want -- a newer build usually is -- but
	# that is a decision to make here rather than to discover in a link error a
	# week later.
	ident = ""
	try:
		v = subprocess.run([fmake, "--version"], capture_output=True, text=True,
		                    timeout=30)
		# Printed in brackets after the version until fmake 1.01-002, on a
		# line of its own as "content hash <hex>" since (2026-12-12): a
		# hash of the program's content, which is what this compares.
		m = (re.search(r"^content hash ([0-9a-f]{6,})$", v.stdout, re.M) or
		     re.search(r"\(([0-9a-f]{6,})\)", v.stdout))
		if m:
			ident = m.group(1)
	except (OSError, subprocess.SubprocessError):
		pass
	if not ident:
		return ("%s printed no build identity for --version, so this cannot "
		         "tell it from another copy.\nIt is the one thing that "
		         "distinguishes two fmakes; refusing rather than recording "
		         "nothing." % fmake)

	recorded = None
	try:
		with open(os.path.join(ROOT, TESTS, "objsets.mk"), encoding="utf-8") as f:
			for line in f:
				m = re.match(r"^#\s+(\S.*?)\s+\(build ([0-9a-f]+), "
				              r"mtime ([0-9: -]+)\)", line)
				if m:
					recorded = (m.group(1), m.group(2), m.group(3).strip())
					break
	except OSError:
		pass          # no previous file, or one from before this was recorded
	if recorded and recorded[1] != ident:
		if not os.environ.get("OBJSETS_ACCEPT_FMAKE"):
			return ("this is not the fmake that produced the current link "
			         "sets.\n"
			         "  recorded:      %s  (build %s)\n"
			         "  about to run:  %s  (build %s)\n"
			         "Both print \"fmake 1.0\", so nothing else will notice.\n"
			         "Name the one you mean with FMAKE=..., or take this one "
			         "with\nOBJSETS_ACCEPT_FMAKE=1, which is the right answer "
			         "when fmake\nhas legitimately moved on."
			         % (recorded[0], recorded[1], fmake, ident))

		# **The override is set before the answer is known, and that is the
		# hole the comparison above left.** It fires when nobody has waived
		# it; a session that waives it in advance -- expecting fmake to have
		# moved on, which is what the message tells it to expect -- gets no
		# line at all saying which binary answered, and `FMAKE` unset still
		# resolves `/usr/bin/fmake`. That substitution has now happened three
		# times in this file's history: the first two were answered by
		# recording the provenance and then by comparing the identity, and
		# both were passed over, because each is something you have to
		# already suspect.
		#
		# So going BACKWARDS refuses. The override's own message says it is
		# for a tool that "has legitimately moved on", and taking an older
		# build is outside what it offers rather than a case it covers.
		# `mtime` is a poor identity -- a rebuild moves it -- but between two
		# builds already known to differ it says which way you are going, and
		# the packaged copy is always the old one.
		older = bool(recorded[2]) and stamp < recorded[2]
		if older and not os.environ.get("OBJSETS_ACCEPT_OLDER_FMAKE"):
			return ("this fmake is OLDER than the one that produced the "
			         "current link sets.\n"
			         "  recorded:      %s  (build %s, mtime %s)\n"
			         "  about to run:  %s  (build %s, mtime %s)\n"
			         "OBJSETS_ACCEPT_FMAKE=1 is for a tool that has moved on, "
			         "and this\nhas moved back -- most likely the packaged "
			         "copy on PATH with FMAKE\nunset. Name the one you mean "
			         "with FMAKE=..., or insist with\n"
			         "OBJSETS_ACCEPT_OLDER_FMAKE=1."
			         % (recorded[0], recorded[1], recorded[2],
			             fmake, ident, stamp))
		# Printed before the compile, which is the only time it is any use:
		# the run it precedes takes minutes, and a line read afterwards is a
		# line read too late. It survives the run being killed -- measured
		# under `timeout`, with and without an explicit flush, and the flush
		# made no difference, so there is none.
		sys.stderr.write(
		    "objsets: taking %s (build %s, mtime %s)\n"
		    "         in place of %s (build %s, mtime %s)%s\n"
		    % (fmake, ident, stamp, recorded[0], recorded[1], recorded[2],
		        " -- OLDER, insisted on" if older else ""))

	# **An Android build in the tree makes this fail, unhelpfully.** fmake
	# compiles what it finds from the repository root, and
	# `build-android-<abi>/` holds moc output generated by the Android kit's
	# Qt. Compiling that against the desktop Qt stops at
	#
	#     #error "This file was generated using the moc from 6.12.0. It"
	#
	# fifty times over, and the summary fmake prints names moc files rather
	# than the directory they are in, so the reader is left looking for a Qt
	# version mismatch in a tree that does not have one. That cost a quarter
	# of an hour here before the path in the error was read closely enough.
	#
	# Refused up front, with the fix in the message. Not moved automatically:
	# a build directory holds an apk somebody may be about to install, and a
	# tool that quietly relocates half a gigabyte is worse than one that asks.
	# **Only the ones fmake would actually compile.** Both the packaged fmake
	# and the current one skip what git ignores, and say so:
	#
	#     * 117 source file(s) not built: git is told to ignore
	#       build-android-arm64-v8a, test/build-make and 2 more directory(ies)
	#
	# `.gitignore` has carried `/build-android*/` since the per-ABI naming was
	# settled, so the ordinary case -- a build somebody just made -- is already
	# invisible to fmake, and refusing on it cost a move of half a gigabyte to
	# reach the same result. Measured: with this filter the regeneration runs
	# with an arm64 build in place and produces the same link sets, object for
	# object.
	#
	# The refusal stays for a directory git is *not* told to ignore, which is
	# the case the message above was written for: there fmake really would
	# compile the Android kit's moc output against the desktop Qt.
	def ignored(path):
		return subprocess.run(["git", "check-ignore", "-q", path],
		                       cwd=ROOT).returncode == 0

	strays = sorted(os.path.basename(d)
	                 for d in glob.glob(os.path.join(ROOT, "build-android*"))
	                 if os.path.isdir(d) and not ignored(d))
	if strays:
		return ("cannot regenerate with an Android build present: "
		         + ", ".join(strays)
		         + "\nfmake compiles from the repository root and those hold moc"
		           " output from the Android kit's Qt, which will not compile"
		           " against the desktop one.\nMove or remove them, regenerate,"
		           " and put them back -- `make veryclean` also clears them.")

	fragment = subprocess.run([fmake, "-j", jobs, "--eject", "make-fragment"],
	                           cwd=ROOT, capture_output=True, text=True)
	if fragment.returncode != 0:
		sys.stderr.write(fragment.stderr[-2000:])
		return "fmake --eject failed"

	# FM_<NAME>_OBJS = \<tab>obj \ ... -- one block per program.
	blocks = re.findall(r"^FM_([A-Z0-9_]+)_OBJS = \\\n((?:\t.*\\?\n)+)",
	                     fragment.stdout, re.M)
	sets = {}
	for name, body in blocks:
		program = name.lower()
		objs = [o.strip().rstrip("\\").strip() for o in body.split("\n")]
		translated = [translate(o, program) for o in objs if o]
		sets[program] = [t for t in translated if t]

	wanted = [os.path.basename(s)[:-4] for s in sources()]
	missing = [w for w in wanted if w not in sets]
	if missing:
		return ("fmake produced no link set for: %s" % " ".join(missing[:5]))

	lines = [
		"# Generated by tool/objsets.py -- do not edit.",
		"#",
		"# Per-binary link sets, closed over symbols by fmake. Regenerate with",
		"#",
		"#     make -C %s objsets" % TESTS,
		"#",
		"# The list below is the tree this was generated from. test/Makefile",
		"# compares it against the tree it finds and refuses to build when they",
		"# differ, because a link set describing a tree that has moved on fails",
		"# as an undefined symbol a long way from the file somebody added.",
		"#",
		"# Which fmake answered. Every build prints `fmake 1.0`, so the version",
		"# alone tells two of them apart from nothing -- the build identity in",
		"# parentheses after it does, and that is what is recorded here. The",
		"# difference between two copies was once 23 targets quietly missing,",
		"# and a stale install has since cost an hour a second time, so",
		"# `tool/objsets.py` refuses to run when this identity is not the one",
		"# it is about to use. `FMAKE` names a different binary;",
		"# `OBJSETS_ACCEPT_FMAKE=1` takes it when fmake has moved on.",
		"#",
		"#     %s  (build %s, mtime %s)" % (fmake, ident, stamp),
		"",
		"OBJSETS_SOURCES = \\",
	]
	src = sources()
	for i, s in enumerate(src):
		lines.append("\t%s%s" % (s, " \\" if i + 1 < len(src) else ""))
	lines.append("")
	for program in sorted(sets):
		if program not in wanted:
			continue
		objs = sets[program]
		lines.append("OBJS_%s = \\" % program)
		for i, o in enumerate(objs):
			lines.append("\t%s%s" % (o, " \\" if i + 1 < len(objs) else ""))
		if not objs:
			lines[-1] = "OBJS_%s =" % program
		lines.append("")

	path = os.path.join(ROOT, TESTS, "objsets.mk")
	with open(path, "w") as fh:
		fh.write("\n".join(lines) + "\n")

	total = sum(len(v) for k, v in sets.items() if k in wanted)
	print("objsets.mk: %d programs, %d objects, %.1f each on average"
	      % (len(wanted), total, total / max(1, len(wanted))))
	return None


if __name__ == "__main__":
	sys.exit(main() or 0)
