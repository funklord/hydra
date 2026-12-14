#!/bin/sh
# A site app's hidden page is never put on screen (holder, 2026-12-14:
# "facebook blocking the whole browser with some cookie prompt on the mobile
# making hydra impossible to use"; project.md #android-hidden-page).
#
#   test/android/hidden_page.sh SERIAL HYDRA_APK
#
# SERIAL must be a throwaway phone -- an emulator (emulator-NNNN) or a hull
# phone on a loopback address: this clears hydra's data and writes its
# settings. With Messenger's background reading turned on, the hidden page is
# made at start and loads; the check is that android_view never shows it --
# no "view N: shown" for the page whose size is the holder's, 1400x2400
# logical pixels. And with the setting left alone, no page is made at all.
# Exits 0 when both hold, 1 naming each that does not. Bounded: every adb
# call by `timeout`, each wait by a count.
set -u
serial=${1:?SERIAL}; hydra_apk=${2:?HYDRA_APK}
case $serial in
emulator-*|127.*:*) ;;
*) echo "refusing $serial: not a throwaway phone; this clears hydra's data" >&2; exit 2 ;;
esac
adb=${ADB:-adb}
hydra=se.vibes.hydra
failed=0

a() { timeout 60 "$adb" -s "$serial" "$@"; }
sh_() { a shell "$@" | tr -d '\r'; }
pass() { echo "ok   $1"; }
fail() { echo "FAIL $1" >&2; failed=1; }
start() {
	sh_ am force-stop "$hydra"
	sh_ logcat -c
	sh_ am start -n "$hydra/.HydraActivity" > /dev/null
}
# The views made, as "N WxH", and the ones shown, as "N".
views() { sh_ logcat -d -s hydra.view:I | sed -n 's/.*view \([0-9]*\): at [0-9]*,[0-9]* \([0-9]*x[0-9]*\)$/\1 \2/p'; }
shown() { sh_ logcat -d -s hydra.view:I | sed -n 's/.*view \([0-9]*\): shown$/\1/p'; }
# The hidden page: the view 1400x2400 logical pixels, whatever the density.
hidden_view() {
	density=$(sh_ wm density | sed -n 's/.*: //p' | tail -1)
	w=$((1400 * density / 160)); h=$((2400 * density / 160))
	views | awk -v w="$w" -v h="$h" '{ split($2, s, "x"); if (s[1] - w < 3 && w - s[1] < 3 && s[2] - h < 3 && h - s[2] < 3) print $1 }' | head -1
}

a install -r "$hydra_apk" > /dev/null || { echo "hydra did not install" >&2; exit 1; }

# Left alone: background reading is the desktop's, and no page is made.
sh_ pm clear "$hydra" > /dev/null
start
sleep 25
if [ -z "$(hidden_view)" ]; then pass "with the setting left alone, no hidden page is made"
else fail "with the setting left alone, a hidden page was made"; fi

# Chosen: the page is made and loads, and is never on screen.
sh_ am force-stop "$hydra"
for d in files/settings/hydra files/.config/hydra; do
	sh_ "run-as $hydra sh -c 'mkdir -p $d && printf \"[siteApps]\\nmessengerBackground=true\\n\" > $d/hydra.ini'"
done
start
i=0
until [ -n "$(hidden_view)" ] || [ "$i" -ge 40 ]; do sleep 1; i=$((i + 1)); done
page=$(hidden_view)
if [ -z "$page" ]; then
	fail "with the setting chosen, the hidden page was made (no view of its size in 40 s)"
else
	sleep 20
	loading=$(sh_ logcat -d -s hydra.view:I | grep -c "view $page: load started")
	if shown | grep -qx "$page"; then fail "the hidden page (view $page) was put on screen"
	else pass "the hidden page (view $page) loads ($loading load) and is never put on screen"; fi
fi
sh_ am force-stop "$hydra"
exit $failed
