#
# The test tree, for plain Make. Written to be compared against a
# CMakeLists.txt beside it, and now the only build it has: `make test` at the
# top level drives this file. See project.md for what the comparison found.
#
#   make -C test -j2          # everything
#   make -C test offline -j2  # just the suites that need nothing but a build
#
# Always name a job count. `-j` with no number is *unlimited* under Make, and
# each live driver links Qt WebEngine -- that has taken this machine's desktop
# session down twice.
#
# **Per-binary link sets, and no archive.** This used to build the app's
# sources into one `libhydra_app.a` and link all seventy-odd binaries against
# it, on the reasoning that an archive contributes only the members that
# resolve something -- true, and it still meant rebuilding the archive whenever
# any input changed and relinking everything that used it, a flat 19s whether
# the change reached three files or eight. `build-and-commit.md` has a rule
# against exactly that.
#
# The archive was standing in for a computation: which objects does this binary
# actually need. `tool/objsets.py` asks fmake to perform it -- compile, read
# the symbol tables, close transitively over undefined symbols, which is what
# the linker does when picking archive members -- and writes the answer to
# `objsets.mk`. Each binary now links its own closure and relinks only when
# something in it changed. It also stops linking the test-side moc into all of
# them: two programs need it.

# **`SANITIZE=1` gets its own build directory, and that is the load-bearing
# half.** Objects compiled with the sanitizers cannot be linked against objects
# compiled without them: the plain ones carry no `__ubsan_*` or `__asan_*`
# symbols and the link fails as an undefined reference a long way from the
# cause, which is exactly how this was met -- a hand-rolled sanitized build
# reusing a directory whose objects had been compiled with different
# `-fsanitize=` arguments, and a link error naming a moc file.
#
# `?=` on both so a caller naming BUILD_DIR still wins.
ifdef SANITIZE
BUILD_DIR ?= build-san
else
BUILD_DIR ?= build-make
endif
SRC        = ../src
CXX       ?= g++
JOBS      ?= 2

# The same flags the app is built with. Qt's pkg-config files are the whole
# discovery mechanism here: `find_package` has no equivalent, and everything
# CMake knew about Qt comes back through these.
# **Two link sets, because Qt WebEngine is not like the other modules.** Not one
# of the thirty-eight offline suites references the engine, and linking it into
# all of them anyway is most of what made this slower than the CMake build it
# replaces: WebEngineCore is the largest library on the machine and every link
# paid to scan it. Thirty of thirty-two live drivers do need it, and say so by
# building the real shell.
#
# Compile flags stay uniform. An unused `-I` costs nothing; an unused `-l`
# costs a scan of every symbol in the library.
QT_MODULES  = Qt6Widgets Qt6Network Qt6Qml Qt6WebChannel Qt6Test Qt6DBus
QT_ENGINE   = Qt6WebEngineWidgets
QT_CFLAGS  := $(shell pkg-config --cflags $(QT_MODULES) $(QT_ENGINE))
QT_LIBS    := $(shell pkg-config --libs $(QT_MODULES))
ENGINE_LIBS := $(shell pkg-config --libs $(QT_ENGINE))

# Optional dependencies, each costing one feature and no more. Asked with
# `--exists` so a missing one is a smaller build rather than a failure -- and
# the qualified `libtorrent-rasterbar`, never the bare `libtorrent`, which
# resolves to a different library with a different API.
OPT_PKGS := $(strip $(foreach p,libsodium libsecret-1 liblz4 sqlite3 libcrypto zlib libtorrent-rasterbar,\
              $(shell pkg-config --exists $(p) && echo $(p))))
OPT_CFLAGS := $(if $(OPT_PKGS),$(shell pkg-config --cflags $(OPT_PKGS)))
OPT_LIBS   := $(if $(OPT_PKGS),$(shell pkg-config --libs $(OPT_PKGS)))
OPT_DEFS   := $(if $(filter libsodium,$(OPT_PKGS)),-DHYDRA_HAVE_SODIUM) \
               $(if $(filter libsecret-1,$(OPT_PKGS)),-DHYDRA_HAVE_SECRET) \
               $(if $(filter liblz4,$(OPT_PKGS)),-DHYDRA_HAVE_LZ4) \
               $(if $(filter sqlite3,$(OPT_PKGS)),-DHYDRA_HAVE_SQLITE) \
               $(if $(filter libcrypto,$(OPT_PKGS)),-DHYDRA_HAVE_CRYPTO) \
               $(if $(filter zlib,$(OPT_PKGS)),-DHYDRA_HAVE_ZLIB) \
               $(if $(filter libtorrent-rasterbar,$(OPT_PKGS)),-DHYDRA_HAVE_LIBTORRENT) \
               -DHYDRA_HAVE_DBUS

# -Os, and `?=` so a debug build can replace it *from the environment*:
# `CXXFLAGS='-Og -g' make ...`. Not as a command-line argument, which overrides
# the whole variable including every -I appended below, leaving compiles that
# fail instantly -- measured, and it read as a suspiciously fast rebuild.
CXXFLAGS ?= -Os -g
WIRE_CFLAGS = -std=c11 -fPIC -Os -g -Wall -Wextra -I$(SRC)/wire/generated
# `HYDRA_SRC_DIR` is for `test_scripts`, which reads the injected JavaScript
# out of the tree rather than from a list it carries: most of those blobs are
# file-local `const char *` in an anonymous namespace and no test can name
# them, and a list would cover whatever its author wrote down. Absolute, from
# `abspath`, so a suite run from anywhere finds it.
CXXFLAGS += -std=gnu++17 -fPIC -Wall -Wextra -I$(SRC) -I$(SRC)/wire/generated -I. -I$(BUILD_DIR) \
             -I../qtkit/include -DQTKIT_HAVE_DBUS \
             -DHYDRA_SRC_DIR=\"$(abspath $(SRC))\" \
             $(QT_CFLAGS) $(OPT_CFLAGS) $(OPT_DEFS)
LDFLAGS  += -Wl,--as-needed
LDLIBS   += $(QT_LIBS) $(OPT_LIBS)

# The sanitizers, mirroring the switch the application build already has in the
# root Makefile. Appended after the block above so a caller's `CXXFLAGS=` from
# the environment is still honoured, and on the LINK line as well as the
# compile -- forgetting that half is what produces an undefined `__asan_init`.
#
# `-fno-omit-frame-pointer` is not decoration: without it an ASan report names
# the failing frame and little above it, and what makes such a report useful is
# the chain from the frame back to the caller that supplied the pointer.
#
# **`-fno-sanitize=vptr`, and it is not caution.** UBSan's dynamic-type check
# emits a reference to a class's typeinfo at every polymorphic cast, and this
# tree's per-binary link sets are a closure computed over the symbols the
# ordinary build needs (`tool/objsets.py`). A class whose typeinfo nothing else
# in that closure requires is then simply absent, and the link fails with
# `undefined reference to typeinfo for consent_blocker` -- measured, on
# test_settings, while the plain build of the same suite links. The choice is
# between dropping the check and widening every object set to satisfy it; the
# rest of UBSan -- the integer, bounds and alignment checks -- costs nothing and
# stays.
#
# **`float-cast-overflow` named, because `undefined` leaves it out** in GCC.
# A double out of an integer's range converted to one is undefined, and a
# page can hand over 1e300 in a postMessage: `mse_tap::report` did exactly
# that conversion, and a sweep of every suite under `undefined` said nothing
# (2026-12-07). Clang's `undefined` does not include it either.
ifdef SANITIZE
CXXFLAGS += -fsanitize=address,undefined,float-cast-overflow -fno-sanitize=vptr \
            -fno-omit-frame-pointer
WIRE_CFLAGS += -fsanitize=address,undefined
LDFLAGS  += -fsanitize=address,undefined,float-cast-overflow -fno-sanitize=vptr
endif

# --- the app, compiled once ------------------------------------------------
#
# Android's four sources are excluded by the word in front of their names, the
# way the app's own build excludes them. Nothing else in src/ names a platform.
APP_SRCS  := $(filter-out $(SRC)/android_%,$(wildcard $(SRC)/*.cpp))
APP_OBJS  := $(patsubst $(SRC)/%.cpp,$(BUILD_DIR)/app/%.o,$(APP_SRCS))
# What situ generated, in C (src/wire/session_file.situ), another namespace.
WIRE      := $(SRC)/wire/generated
WIRE_OBJS := $(patsubst $(WIRE)/%.c,$(BUILD_DIR)/wire/%.o,$(wildcard $(WIRE)/*.c))
APP_OBJS  += $(WIRE_OBJS)

# **qtkit, compiled in as the app's build does** (`include(qtkit/qtkit.pri)`):
# its sources are another object namespace, `qtkit/`, and its Q_OBJECT
# headers another moc one. `tool/objsets.py` maps fmake's names onto both.
QTKIT     = ../qtkit
QTKIT_SRCS := $(wildcard $(QTKIT)/src/*.cpp)
QTKIT_OBJS := $(patsubst $(QTKIT)/src/%.cpp,$(BUILD_DIR)/qtkit/%.o,$(QTKIT_SRCS))
QTKIT_MOC_HDRS := $(shell grep -l Q_OBJECT $(QTKIT)/include/qtkit/*.h $(QTKIT)/src/*.h 2>/dev/null)
QTKIT_MOC_SRCS := $(patsubst %.h,$(BUILD_DIR)/qtkit/moc_%.cpp,$(notdir $(QTKIT_MOC_HDRS)))
QTKIT_MOC_OBJS := $(patsubst %.cpp,%.o,$(QTKIT_MOC_SRCS))

# **Every header carrying Q_OBJECT needs moc run on it**, and the list is
# computed rather than written: a header that gains Q_OBJECT and is not moc'd
# links with an undefined vtable, which is a confusing error a long way from
# its cause. `grep -l` is the whole mechanism CMake's AUTOMOC wraps.
# **Emptiness has to read as absence, not as a directory called "".**
#
# pkg-config answers an UNDEFINED variable on a PRESENT module with an empty
# string and exit 0, and an ABSENT module with an empty string and exit 1 --
# so the status is the only thing separating "no such Qt" from "no such
# variable", and appending /moc to either gives the literal `/moc`. The build
# then fails with a shell error naming a path that was never a path, instead
# of naming the Qt that is missing. fmake's PkgConfig.variable records the
# same rule; this is that rule in make.
QT_LIBEXECDIR := $(shell pkg-config --variable=libexecdir Qt6Core 2>/dev/null)
MOC       := $(if $(QT_LIBEXECDIR),$(QT_LIBEXECDIR)/moc,)

# Checked where moc is USED, not here: a missing Qt must not stop `make
# clean`, which needs no moc at all. One logical line, so it can be a recipe
# line rather than a `define` -- a multi-line define expanded at column zero
# is parsed as rules, and make reports it as "overriding recipe for target
# '@test'", which names nothing a reader can act on.
MOC_GUARD = test -n "$(MOC)" || { \
	   echo "tests: cannot find moc." >&2; \
	   echo "tests:   pkg-config gave no libexecdir for Qt6Core: either Qt 6" >&2; \
	   echo "tests:   is absent or its .pc file defines no such variable." >&2; \
	   echo "tests:   Install the Qt 6 development files, or name it:" >&2; \
	   echo "tests:   make -C test MOC=/path/to/moc" >&2; \
	   exit 1; }
MOC_HDRS  := $(shell grep -l Q_OBJECT $(SRC)/*.h | grep -v '$(SRC)/android_')
MOC_SRCS  := $(patsubst $(SRC)/%.h,$(BUILD_DIR)/moc/moc_%.cpp,$(MOC_HDRS))

# **One object per header, not one for all of them.** A unity translation unit
# the way AUTOMOC builds it was tried and measured, and it is the wrong trade
# *here*: it compiles the test tree about 20% faster and makes every test binary
# seven times larger -- 1.25 MB against 172 KB stripped, 2.5 GB against 1.7 GB
# across seventy -- because one object holding forty-six mocs is pulled whole by
# any suite needing one of them, and it drags most of the app in behind it.
#
# CMake gets both, and not by being cleverer: each of its targets has its own
# mocs_compilation.cpp of its own headers, which it can only do because each
# target also has its own hand-written source list. With one archive serving
# seventy binaries, granularity is what makes the archive work at all.
MOC_OBJS  := $(patsubst %.cpp,%.o,$(MOC_SRCS))

# A Q_OBJECT inside a .cpp is included by the file itself as `<name>.moc`, so
# it is generated but never compiled separately. src/network_fetcher.cpp is the
# one such file; the rule finds any other by the same test.
MOC_CPP_HDRS := $(shell grep -l Q_OBJECT $(SRC)/*.cpp)
MOC_CPP_SRCS := $(patsubst $(SRC)/%.cpp,$(BUILD_DIR)/%.moc,$(MOC_CPP_HDRS))

# The test tree has its own Q_OBJECT users, and both shapes appear here.
# `test_bridge.cpp` and `test_extloop.cpp` carry one in the .cpp and include
# their own `<name>.moc`; `fake_sources.h` carries one in a header, which needs
# a separate translation unit. CMake's AUTOMOC covers both without being told,
# and this is what being told looks like.
TMOC_CPP  := $(shell grep -l Q_OBJECT test_*.cpp live/*.cpp 2>/dev/null)
TMOC_INC  := $(patsubst %.cpp,$(BUILD_DIR)/%.moc,$(notdir $(TMOC_CPP)))
TMOC_HDRS := $(shell grep -l Q_OBJECT *.h live/*.h 2>/dev/null)
TMOC_SRCS := $(patsubst %.h,$(BUILD_DIR)/tmoc/moc_%.cpp,$(notdir $(TMOC_HDRS)))
TMOC_OBJS := $(patsubst %.cpp,%.o,$(TMOC_SRCS))

# --- the link sets ---------------------------------------------------------
#
# Generated, and committed, so an ordinary build needs `make` and nothing else.
# fmake is needed only to regenerate them, which is `make -C test objsets`.
include objsets.mk

# **The guard, and it is the point of the file carrying its own source list.**
# A generated link set that describes a tree which has moved on does not fail
# where the mistake is: it fails as an undefined symbol while linking a binary
# nobody touched, or -- worse -- links successfully against a stale set and
# leaves a suite testing code that is no longer reached. So the comparison is
# made on every build, against the same glob the rules below use, and a
# mismatch stops the build with the command that fixes it.
#
# Sorted on both sides: the file is written in sorted order and `$(wildcard)`
# is not guaranteed to be, so comparing them raw reports a difference that is
# only an ordering.
OBJSETS_FOUND := $(sort $(wildcard test_*.cpp) $(patsubst %,live/%,$(notdir $(wildcard live/try_*.cpp))))
OBJSETS_HAVE  := $(sort $(patsubst test/%,%,$(OBJSETS_SOURCES)))

#
# **Except when the goal is the regeneration itself, which the guard used to
# block.** `$(error)` is evaluated while the makefile is being read, before
# make has looked at a single target, so it fired for `make objsets` too --
# the one command that fixes the condition being reported, and the command the
# message names. Adding one source made the whole test tree unbuildable with
# no way out through make at all; the way through was to run
# `python3 ../tool/objsets.py` by hand, which is the target's own recipe and
# is not written down anywhere a reader would look.
#
# A guard whose remedy it refuses to run is worse than no guard, because the
# reader now has two problems and the second one is invisible.
ifeq ($(filter objsets,$(MAKECMDGOALS)),)
ifneq ($(OBJSETS_FOUND),$(OBJSETS_HAVE))
$(warning objsets.mk was generated from a different set of sources)
$(warning   only in the tree: $(filter-out $(OBJSETS_HAVE),$(OBJSETS_FOUND)))
$(warning   only in the file:  $(filter-out $(OBJSETS_FOUND),$(OBJSETS_HAVE)))
$(error run `make -C test objsets` to regenerate it)
endif
endif

# --- the suites ------------------------------------------------------------
OFFLINE_SRCS := $(wildcard test_*.cpp)
LIVE_SRCS    := $(wildcard live/try_*.cpp)
OFFLINE      := $(patsubst %.cpp,$(BUILD_DIR)/%,$(OFFLINE_SRCS))
LIVE         := $(patsubst live/%.cpp,$(BUILD_DIR)/%,$(LIVE_SRCS))

# Which of them reach the engine. **Structural for the drivers, grepped for the
# suites**, and the first version had it the other way round: a grep over the
# driver sources missed the two that reach the engine through the shell rather
# than by naming it, and they failed at link on `QWebEngineProfile`. Every live
# driver builds the real window, so every live driver gets the engine; that is a
# property of what a driver *is*, not of what its text happens to mention.
#
# The suites are still grepped, because they are the ones where the answer
# varies. For a long time not one of them reached it; `test_rotation` is the
# first that does, because turning a window is a property of `main_window`
# and there is no smaller thing to ask. It pays a WebEngine link and does not
# start an engine: the view factory it hands the window is a fake.
NEEDS_ENGINE := $(shell grep -lE 'main_window\.h|qtwebengine|QWebEngine|web_view_factory' \
                  $(OFFLINE_SRCS) 2>/dev/null)
ENGINE_BINS  := $(LIVE) $(patsubst %.cpp,$(BUILD_DIR)/%,$(NEEDS_ENGINE))
$(ENGINE_BINS): LDLIBS += $(ENGINE_LIBS)

# **Where a live driver's browsing profile goes.** `live/live_paths.cpp` puts
# `QStandardPaths` into test mode, which moves application data, cache and
# settings under `~/.qttest`; the file says what it cost not to. It is linked
# into every live driver and into nothing else -- the app under `src/` must
# keep the real paths, and an offline suite has no profile to move.
#
# **Linked rather than called**, because the failure it prevents is silent: a
# driver that forgot the call would write into the user's own browser profile
# and report nothing. Adding it here covers the driver somebody writes next
# month, which a rule in a comment does not.
LIVE_PATHS_OBJ := $(BUILD_DIR)/live_paths.o

# **The toolbar's own icons, which no test binary had.**
#
# `icon/hydra.qrc` is in the application's `RESOURCES` and qmake compiles it;
# nothing here did, so every driver fell back to the host icon theme -- the
# exact dependency the bundled svgs were added to remove. Offscreen that meant
# Qt's built-ins, and for the shield it meant `SP_VistaShield`, which is empty
# on Linux: the button drew the word "Shield" while every other one drew a
# picture. `try_look` photographed that toolbar for months and its header
# blamed the platform theme, which was the wrong cause -- the files were not in
# the binary at all.
#
# Live drivers only. They are the ones that build the real window and the ones
# whose output is a picture; an offline suite asserts on text and would pay
# 180 KB for a resource it never draws. The `icon:` warnings still appear
# there, and that is now their only cause.
RCC := $(if $(QT_LIBEXECDIR),$(QT_LIBEXECDIR)/rcc,)
QRC_SRC := $(BUILD_DIR)/qrc_hydra.cpp
QRC_OBJ := $(BUILD_DIR)/qrc_hydra.o

$(QRC_SRC): ../icon/hydra.qrc $(wildcard ../icon/ui/*.svg) | $(BUILD_DIR)
	@test -n "$(RCC)" || { echo "no rcc: install Qt6Core's dev files" >&2; exit 1; }
	$(RCC) --name hydra $< -o $@

# **An explicit rule, and it has to be.** Left to make's built-in `%.o: %.cpp`
# the object is an *intermediate*, and an intermediate named in `.SECONDARY` is
# one make will not rebuild when it is missing and the thing depending on it
# already exists. That is the trap `.SECONDARY` carries a paragraph about at
# the bottom of this file, and the first version of this block walked into it:
# the driver relinked without the resource, silently, and the icons were still
# absent from the pictures.
$(QRC_OBJ): $(QRC_SRC)
	$(CXX) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(LIVE): EXTRA_OBJS = $(LIVE_PATHS_OBJ) $(QRC_OBJ)
$(LIVE): $(LIVE_PATHS_OBJ) $(QRC_OBJ)

# --- the upstream reproducer -----------------------------------------------
# `live/repro_share.cpp` links Qt and nothing of this project, so that a
# display-capture failure can be attributed to Qt rather than to the browser
# around it. It is deliberately outside `LIVE_SRCS`: those glob `try_*` and
# every one of them links the shell, which is exactly what this must not do.
#
# It asks pkg-config for its own flags rather than reusing `QT_CFLAGS`, so
# that pointing `PKG_CONFIG_PATH` at another kit builds it against that kit
# with no edit here -- which is the whole point of having it. The rpath is
# taken from the same query, so the binary runs without `LD_LIBRARY_PATH`.
REPRO_SRC    := live/repro_share.cpp
REPRO        := $(BUILD_DIR)/repro_share
REPRO_CFLAGS := $(shell pkg-config --cflags Qt6WebEngineWidgets Qt6Widgets)
# The rpath is assembled in the shell rather than with `$(if ...)`, because a
# comma inside a make function argument is an argument separator.
REPRO_LIBS   := $(shell pkg-config --libs Qt6WebEngineWidgets Qt6Widgets) \
                 $(shell d=$$(pkg-config --variable=libdir Qt6WebEngineWidgets); \
                          [ -n "$$d" ] && echo "-Wl,-rpath,$$d")

repro: $(REPRO)

$(REPRO): $(REPRO_SRC) | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(REPRO_CFLAGS) $< -o $@ $(REPRO_LIBS)

.PHONY: all offline live live-objs repro clean help objsets
all: offline live
offline: $(OFFLINE)
live: $(LIVE)

# **Compile every live driver without linking one.** A driver's object needs
# only headers, so this costs thirty-five translation units; linking them costs
# thirty-five Qt WebEngine links and a display to run them on, which is why CI
# does not build them and why a change that breaks a driver's *compilation* has
# been reaching the tree unnoticed. It did repeatedly in one session: the
# drivers were fixed by hand each time, after the fact.
#
# This is the half that is cheap and catches most of it.
live-objs: $(patsubst live/%.cpp,$(BUILD_DIR)/%.o,$(LIVE_SRCS)) \
            $(LIVE_PATHS_OBJ)

# --- rules -----------------------------------------------------------------
$(BUILD_DIR)/moc/moc_%.cpp: $(SRC)/%.h | $(BUILD_DIR)/moc
	@$(MOC_GUARD)
	@$(MOC) $< -o $@

$(BUILD_DIR)/%.moc: $(SRC)/%.cpp | $(BUILD_DIR)
	@$(MOC_GUARD)
	@$(MOC) $< -o $@

$(BUILD_DIR)/%.moc: %.cpp | $(BUILD_DIR)
	@$(MOC_GUARD)
	@$(MOC) $< -o $@

# **And the live drivers, which were scanned for `Q_OBJECT` and then had no way
# to be moc'd.** `TMOC_CPP` globs `live/*.cpp` alongside `test_*.cpp`, and the
# object rules further down have a `live/` variant beside the plain one -- so the
# intent was there and this rule was the piece missing. The first driver to
# declare a `Q_OBJECT` in `live/` stopped with "no rule to make target
# build-make/try_notify.moc", which is at least a loud way to find out.
$(BUILD_DIR)/%.moc: live/%.cpp | $(BUILD_DIR)
	@$(MOC_GUARD)
	@$(MOC) $< -o $@

$(BUILD_DIR)/tmoc/moc_%.cpp: %.h | $(BUILD_DIR)/tmoc
	@$(MOC_GUARD)
	@$(MOC) $< -o $@

# **`-MMD -MP` here too, which was missing and cost a link error.** These two
# rules were the only ones on this page compiling without dependency output, so
# a moc object recorded nothing about the headers it had read. A moc'd class
# picks up its base class's declarations transitively -- `moc_qtwebengine_view`
# reads `web_view_backend.h` through `qtwebengine_view.h` -- and when the
# permission decider's signature changed there, nothing knew to rebuild it. The
# stale object kept a vtable entry for a function that no longer existed.
#
# It surfaced as an undefined reference, which is the lucky outcome. A signature
# change that stays link-compatible would have produced an object disagreeing
# with the rest of the program about a virtual call, and no error at all.
$(BUILD_DIR)/tmoc/%.o: $(BUILD_DIR)/tmoc/%.cpp
	$(CXX) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(BUILD_DIR)/moc/%.o: $(BUILD_DIR)/moc/%.cpp
	$(CXX) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(BUILD_DIR)/app/%.o: $(SRC)/%.cpp $(MOC_CPP_SRCS) | $(BUILD_DIR)/app
	$(CXX) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(BUILD_DIR)/wire/%.o: $(WIRE)/%.c | $(BUILD_DIR)/wire
	$(CC) $(WIRE_CFLAGS) -MMD -MP -c $< -o $@

$(BUILD_DIR)/qtkit/%.o: $(QTKIT)/src/%.cpp | $(BUILD_DIR)/qtkit
	$(CXX) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(BUILD_DIR)/qtkit/moc_%.cpp: $(QTKIT)/include/qtkit/%.h | $(BUILD_DIR)/qtkit
	@$(MOC_GUARD)
	@$(MOC) $< -o $@

$(BUILD_DIR)/qtkit/moc_%.cpp: $(QTKIT)/src/%.h | $(BUILD_DIR)/qtkit
	@$(MOC_GUARD)
	@$(MOC) $< -o $@

$(BUILD_DIR)/qtkit/moc_%.o: $(BUILD_DIR)/qtkit/moc_%.cpp
	$(CXX) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(BUILD_DIR)/%.o: %.cpp $(TMOC_INC) | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(BUILD_DIR)/%.o: live/%.cpp $(TMOC_INC) | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -MMD -MP -c $< -o $@

# **Secondary expansion**, because the object set depends on which program is
# being linked and `$*` is not available in a prerequisite list on the first
# pass. `$$(OBJS_$$*)` is evaluated on the second, by which point it is.
.SECONDEXPANSION:
# **Every test binary carries its own deadline** (`watchdog.cpp`), so one run
# directly rather than through a target is bounded too.
WATCHDOG_OBJ = $(BUILD_DIR)/watchdog.o
# **And uBlock's served-as-is resources**, `ublock.qrc`:
# the redirect catalog reads them from it, so a binary without it would find
# `google-ima.js` named and empty. Every binary, because which ones reach the
# catalog through the archive is the linker's business, not this file's.
UBLOCK_QRC_SRC := $(BUILD_DIR)/qrc_ublock.cpp
UBLOCK_QRC_OBJ := $(BUILD_DIR)/qrc_ublock.o
$(UBLOCK_QRC_SRC): ../ublock.qrc ../third_party/ublock/google-ima.js | $(BUILD_DIR)
	@test -n "$(RCC)" || { echo "no rcc: install Qt6Core's dev files" >&2; exit 1; }
	$(RCC) --name ublock $< -o $@
$(UBLOCK_QRC_OBJ): $(UBLOCK_QRC_SRC)
	$(CXX) $(CXXFLAGS) -MMD -MP -c $< -o $@
$(BUILD_DIR)/%: $(BUILD_DIR)/%.o $$(OBJS_$$*) $(WATCHDOG_OBJ) $(UBLOCK_QRC_OBJ)
	$(CXX) $(LDFLAGS) $< $(OBJS_$*) $(EXTRA_OBJS) $(WATCHDOG_OBJ) $(UBLOCK_QRC_OBJ) $(LDLIBS) -o $@

$(BUILD_DIR) $(BUILD_DIR)/app $(BUILD_DIR)/wire $(BUILD_DIR)/moc $(BUILD_DIR)/tmoc $(BUILD_DIR)/qtkit:
	@mkdir -p $@

# **Named, never bare.** A bare `.SECONDARY:` applies to every target matched by
# any pattern rule, and Make does not rebuild a *missing* secondary file when
# the thing depending on it already exists -- which is how adding a source once
# left an archive unchanged and every symbol in it undefined at link time.
.SECONDARY: $(MOC_SRCS) $(MOC_CPP_SRCS) $(APP_OBJS) $(MOC_OBJS) \
             $(QTKIT_OBJS) $(QTKIT_MOC_SRCS) $(QTKIT_MOC_OBJS) \
             $(LIVE_PATHS_OBJ) \
             $(TMOC_INC) $(TMOC_SRCS) $(TMOC_OBJS) \
             $(patsubst %.cpp,$(BUILD_DIR)/%.o,$(OFFLINE_SRCS)) \
             $(patsubst live/%.cpp,$(BUILD_DIR)/%.o,$(LIVE_SRCS))

# Read back, test objects included. A test object whose `.d` is never read does
# not rebuild when a header it includes changes, so a struct that gains a field
# ends up with one layout in the archive and another in the binary linked
# against it -- a pile of nonsense assertion failures, not a build error.
-include $(shell find $(BUILD_DIR) -name '*.d' 2>/dev/null)

# Named targets only: no wildcard sweep, no `rm -rf` of a directory. A clean
# target is the one thing everybody runs without reading.
clean:
	@rm -f $(QRC_SRC) $(QRC_OBJ) $(UBLOCK_QRC_SRC) $(UBLOCK_QRC_OBJ) \
	       $(APP_OBJS) $(MOC_OBJS) $(MOC_SRCS) $(MOC_CPP_SRCS) \
	       $(QTKIT_OBJS) $(QTKIT_MOC_SRCS) $(QTKIT_MOC_OBJS) \
	       $(TMOC_INC) $(TMOC_SRCS) $(TMOC_OBJS) \
	       $(OFFLINE) $(LIVE) $(LIVE_PATHS_OBJ) \
	       $(patsubst %.cpp,$(BUILD_DIR)/%.o,$(OFFLINE_SRCS)) \
	       $(patsubst live/%.cpp,$(BUILD_DIR)/%.o,$(LIVE_SRCS)) \
	       $(REPRO)
	@find $(BUILD_DIR) -name '*.d' -delete 2>/dev/null || true
	@echo "removed the test objects and $(words $(OFFLINE) $(LIVE)) binaries"

# Recompute the link sets. Needs fmake; nothing else here does.
objsets:
	@python3 ../tool/objsets.py

help:
	@echo "make -C test [offline|live|all|repro|clean] -j2"
	@echo "  $(words $(OFFLINE_SRCS)) offline suites, $(words $(LIVE_SRCS)) live drivers"
	@echo "  optional packages found: $(OPT_PKGS)"
