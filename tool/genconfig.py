#!/usr/bin/env python3
"""A build directory's configuration: which of hydra's components it has.

usage: genconfig.py [--platform desktop|android] [--abi ABI] COMMAND DIR [ARG]

The model is Linux's, as hal9001 carries it (project.md #build-config):
`Kconfig` at the root declares every component, its help and what it
depends on; `configs/<name>_defconfig` records a configuration as only what
differs from the defaults; a build directory holds its working `.config`,
and from it this writes

  DIR/hydra_config.h   #define CONFIG_X 1 for each component built in; the
                       sources read it through src/config.h
  DIR/config.pri       CONFIG_X = y for each, which hydra.pro includes to
                       choose the sources -- Linux's obj-$(CONFIG_X)

each only when its text changes, so a configuration that did not change
rebuilds nothing, and one that did rebuilds what includes the header.

Commands:

  sync DIR             make DIR/.config from configs/<platform>_defconfig if
                       there is none, bring it up to date with Kconfig (a new
                       option takes its default), write the two files
  defconfig DIR NAME   DIR/.config from configs/NAME_defconfig, then sync
  allnoconfig DIR      every component off that can be, then sync
  allyesconfig DIR     every component on that can be, then sync
  randconfig DIR SEED  each component on or off by SEED, then sync; the seed
                       is printed, so a failing one can be built again
  savedefconfig DIR    DIR/defconfig: DIR/.config as only what differs from
                       the defaults, to copy into configs/
  check-fallback       src/config.h's list for a build that ran no
                       configuration (fmake) must be every component;
                       exits 1 naming the difference

The platform is a fact, not a choice: Kconfig's ANDROID follows
HYDRA_PLATFORM, which --platform sets (desktop when not given). So is what
the machine has: HAVE_LIBTORRENT is found here, by pkg-config on the
desktop and by the static library for --abi on Android.
"""

import os
import random
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "third_party", "kconfiglib"))
import kconfiglib  # noqa: E402


def detect(platform, abi):
	"""What the build machine has, for Kconfig's HAVE_ symbols."""
	import subprocess
	if platform == "android":
		lib = os.path.join(ROOT, "deps", "android", abi or "arm64-v8a", "lib")
		have = (os.path.exists(os.path.join(lib, "libtorrent-rasterbar.a")) and
		        os.path.exists(os.path.join(lib, "libssl_3.so")))
	else:
		have = subprocess.call(["pkg-config", "--exists", "libtorrent-rasterbar"],
		                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) == 0
	os.environ["HYDRA_HAVE_LIBTORRENT"] = "y" if have else "n"


def load_kconfig(platform, abi=""):
	detect(platform, abi)
	os.environ["HYDRA_PLATFORM"] = platform
	os.environ.setdefault("srctree", ROOT)
	return kconfiglib.Kconfig(os.path.join(ROOT, "Kconfig"), warn_to_stderr=True)


def choosable(kconf):
	"""The bool symbols a person can set: those with a prompt."""
	return [s for s in kconf.unique_defined_syms
	        if s.type == kconfiglib.BOOL and any(n.prompt for n in s.nodes)]


def replace_if_changed(path, text):
	try:
		with open(path) as f:
			if f.read() == text:
				return False
	except FileNotFoundError:
		pass
	tmp = path + ".new"
	with open(tmp, "w") as f:
		f.write(text)
	os.replace(tmp, path)
	return True


def write_outputs(kconf, directory):
	on = [s.name for s in kconf.unique_defined_syms
	      if s.type == kconfiglib.BOOL and s.tri_value == 2]
	header = ["/* hydra_config.h: written by tool/genconfig.py from .config; do not edit */",
	          "#pragma once", ""]
	header += ["#define CONFIG_%s 1" % name for name in on]
	# What a person could have chosen and did not, for `hydra --version`.
	off = [s.name.lower() for s in choosable(kconf) if s.tri_value != 2]
	header += ["", "#define HYDRA_LEFT_OUT \"%s\"" % " ".join(off)]
	pri = ["# config.pri: written by tool/genconfig.py from .config; do not edit"]
	pri += ["CONFIG_%s = y" % name for name in on]
	replace_if_changed(os.path.join(directory, "hydra_config.h"), "\n".join(header) + "\n")
	replace_if_changed(os.path.join(directory, "config.pri"), "\n".join(pri) + "\n")
	# The full configuration, normalised, for menuconfig and the next sync;
	# only when it changed, so its time says when the choice last moved.
	full = os.path.join(directory, ".config")
	tmp = full + ".tmp"
	kconf.write_config(tmp, header="# hydra configuration (project.md #build-config)\n")
	with open(tmp) as f:
		text = f.read()
	os.remove(tmp)
	replace_if_changed(full, text)


def set_all(kconf, value_of):
	"""Set every choosable symbol, again until nothing moves: a symbol whose
	dependency is set later in the order takes its value on a later pass."""
	for _ in range(len(kconf.unique_defined_syms) + 1):
		moved = False
		for sym in choosable(kconf):
			want = value_of(sym)
			if want in sym.assignable and sym.tri_value != want:
				sym.set_value(want)
				moved = True
		if not moved:
			return


def fallback_list():
	"""The components src/config.h turns on for a build with no configuration."""
	with open(os.path.join(ROOT, "src", "config.h")) as f:
		text = f.read()
	m = re.search(r"#else\b(.*?)#endif", text, re.S)
	return set(re.findall(r"#define CONFIG_([A-Z0-9_]+) 1", m.group(1) if m else ""))


def main(argv):
	platform = "desktop"
	abi = ""
	while len(argv) > 2 and argv[1] in ("--platform", "--abi"):
		if argv[1] == "--platform":
			platform = argv[2]
		else:
			abi = argv[2]
		argv = argv[:1] + argv[3:]
	if platform not in ("desktop", "android"):
		sys.exit("genconfig: --platform is desktop or android, not %r" % platform)
	if len(argv) < 2:
		sys.exit(__doc__)
	command = argv[1]
	kconf = load_kconfig(platform, abi)

	if command == "check-fallback":
		# Every component, as allyesconfig on the desktop gives it.
		set_all(kconf, lambda s: 2)
		want = {s.name for s in choosable(kconf) if s.tri_value == 2}
		have = fallback_list()
		if want == have:
			return 0
		print("genconfig: src/config.h's fallback differs from Kconfig's components:"
		      " missing %s, extra %s" % (sorted(want - have) or "none", sorted(have - want) or "none"))
		return 1

	if len(argv) < 3:
		sys.exit(__doc__)
	directory = argv[2]
	os.makedirs(directory, exist_ok=True)
	full = os.path.join(directory, ".config")

	if command == "sync":
		if not os.path.exists(full):
			kconf.load_config(os.path.join(ROOT, "configs", platform + "_defconfig"))
		else:
			kconf.load_config(full)
	elif command == "defconfig":
		if len(argv) < 4:
			sys.exit("genconfig: defconfig DIR NAME")
		kconf.load_config(os.path.join(ROOT, "configs", argv[3] + "_defconfig"))
	elif command == "allnoconfig":
		set_all(kconf, lambda s: 0)
	elif command == "allyesconfig":
		set_all(kconf, lambda s: 2)
	elif command == "randconfig":
		seed = int(argv[3]) if len(argv) > 3 else random.SystemRandom().randrange(1 << 31)
		pick = random.Random(seed)
		choice = {s.name: pick.choice((0, 2)) for s in choosable(kconf)}
		set_all(kconf, lambda s: choice[s.name])
		print("genconfig: randconfig seed %d" % seed)
	elif command == "savedefconfig":
		kconf.load_config(full)
		kconf.write_min_config(os.path.join(directory, "defconfig"))
		return 0
	else:
		sys.exit("genconfig: unknown command %r\n\n%s" % (command, __doc__))
	write_outputs(kconf, directory)
	return 0


if __name__ == "__main__":
	sys.exit(main(sys.argv))
