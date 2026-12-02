#!/usr/bin/env python3
"""Hold packaging/hydra.1 to the --help text in src/main.cpp.

    python3 tool/man_check.py

The manual page is written by hand, since a page generated from --help at
build time needs help2man, which is not on every machine that builds this.
A hand-written page drifts, so every option and environment variable the
usage text names must appear in the page, and the reverse: an option the
page documents that the program does not take is a claim nothing backs.

Exit 0 when they agree, 1 when they do not, 2 when the check could not read
what it compares, which is never a pass.
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
MAIN = ROOT / "src" / "main.cpp"
PAGE = ROOT / "packaging" / "hydra.1"


def help_names(main_cpp):
	"""Options and variables in the usage string, as written there."""
	m = re.search(r'"Usage: hydra.*?\);', main_cpp, re.S)
	if not m:
		return None
	text = "".join(re.findall(r'"((?:[^"\\]|\\.)*)"', m.group(0)))
	opts = set(re.findall(r"(?<![\w-])(--?[a-z][\w-]*)", text))
	# Qt's own, named in passing rather than taken by hydra.
	opts -= {"-platform", "-style"}
	env = set(re.findall(r"\b(HYDRA_[A-Z_]+)\b", text))
	return opts, env


def page_names(page):
	plain = page.replace("\\-", "-")
	opts = set()
	for line in plain.splitlines():
		if line.startswith((".B ", ".BR ", ".TP")):
			opts |= set(re.findall(r"(?<![\w-])(--?[a-z][\w-]*)", line))
	opts -= {"-platform", "-style"}
	env = set(re.findall(r"\b(HYDRA_[A-Z_]+)\b", plain))
	return opts, env


def control():
	main = '"Usage: hydra\\n"\n"  --one  x\\n"\n"  HYDRA_X  y\\n");'
	got = help_names(main)
	if got != ({"--one"}, {"HYDRA_X"}):
		return "the usage parser read %r from a known text" % (got,)
	if page_names(".B \\-\\-one\n.B HYDRA_X\n") != ({"--one"}, {"HYDRA_X"}):
		return "the page parser missed a known option"
	return None


def main():
	failed = control()
	if failed:
		print("man-check: the control failed -- %s." % failed, file=sys.stderr)
		return 2
	for p in (MAIN, PAGE):
		if not p.is_file():
			print("man-check: %s is not there" % p.relative_to(ROOT),
			       file=sys.stderr)
			return 2
	got = help_names(MAIN.read_text(encoding="utf-8"))
	if not got or not got[0]:
		print("man-check: read no options from the usage text in main.cpp; "
		       "the parser has stopped matching.", file=sys.stderr)
		return 2
	help_opts, help_env = got
	page_opts, page_env = page_names(PAGE.read_text(encoding="utf-8"))
	problems = []
	for o in sorted(help_opts - page_opts):
		problems.append("--help names %s and hydra.1 does not" % o)
	for o in sorted(page_opts - help_opts):
		problems.append("hydra.1 documents %s and --help does not" % o)
	for v in sorted(help_env - page_env):
		problems.append("--help names %s and hydra.1 does not" % v)
	for v in sorted(page_env - help_env):
		problems.append("hydra.1 documents %s and --help does not" % v)
	for p in problems:
		print("man-check: " + p, file=sys.stderr)
	if problems:
		return 1
	print("man-check: hydra.1 and --help agree on %d option(s) and %d "
	       "variable(s)" % (len(help_opts), len(help_env)))
	return 0


if __name__ == "__main__":
	sys.exit(main())
