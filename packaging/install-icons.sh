#!/bin/sh
# Install the icon set and the desktop entry into a hicolor theme.
#
# **`icons`, plural, and that is not this project's name to choose.** The
# directory is fixed by the XDG Icon Theme Specification: a desktop looks in
# `<data>/icons/<theme>/` and nowhere else, so the name is a tool's
# requirement rather than a convention, and `harmonization.md` puts exactly
# that above the singular-directory rule -- the test being whether something
# breaks when the name changes.
#
# It broke. The singular pass of 2026-08-24 renamed this to `icon/` along with
# the source directory it copies *from*, which genuinely is ours. Between then
# and 2026-09-04 every install -- `make install` and the Debian package alike,
# since `debian/rules` runs the same target -- put the icons somewhere nothing
# looks. Reported as a menu entry with no icon, on a desktop that had been
# given one.
#
# The `icon/` this reads from, two lines below, is the repository's own and
# stays singular. One of these two names belongs to us and the other does not.
#
# Sizes go in as separate files rather than one scalable SVG on purpose: the
# 16px cut is drawn pixel by pixel, so letting a theme engine rescale a large
# one would throw away the only version that reads in a tab strip.
#
#   sh packaging/install-icons.sh            # into ~/.local/share
#   sh packaging/install-icons.sh /usr/share # or a system prefix
set -e

share="${1:-$HOME/.local/share}"
here="$(dirname "$0")/.."

# **Installed under the reverse-DNS id, `se.vibes.hydra`**, which the
# freedesktop specification recommends and AppStream and D-Bus activation
# require (holder, 2026-11-24). The files in `icon/` keep the project's name:
# they are the repository's, and only the installed names are the desktop's.
id=se.vibes.hydra
for size in 16 22 24 32 48 64 128 256; do
	dir="$share/icons/hicolor/${size}x${size}/apps"
	mkdir -p "$dir"
	cp "$here/icon/hydra-$size.png" "$dir/$id.png"
done

mkdir -p "$share/applications"
cp "$here/packaging/$id.desktop" "$share/applications/$id.desktop"

# **The names before the rename (2026-12-02), removed by name**, so a
# reinstall does not leave a second Hydra on the menu. A launcher pinned to
# the old entry breaks once and has to be pinned again, and a default-browser
# setting naming `hydra.desktop` has to be made again.
rm -f "$share/applications/hydra.desktop"
for size in 16 24 32 48 64 128 256; do
	rm -f "$share/icons/hicolor/${size}x${size}/apps/hydra.png"
done

# Skipped when staging into a package. Refreshing a cache while building a .deb
# would touch the *build* host, and on the installing machine dpkg's own
# triggers do both of these after unpacking, which is the only correct moment.
if [ -n "${HYDRA_SKIP_CACHE_UPDATE:-}" ]; then
	echo "installed into $share (caches left for the package manager)"
	exit 0
fi

# Harmless if absent; without it a running desktop may not notice the new icon.
if command -v gtk-update-icon-cache >/dev/null 2>&1; then
	gtk-update-icon-cache -q -t -f "$share/icons/hicolor" 2>/dev/null || true
fi
if command -v update-desktop-database >/dev/null 2>&1; then
	update-desktop-database -q "$share/applications" 2>/dev/null || true
fi

echo "installed into $share"
