#!/bin/sh
# A page's own fullscreen is the page's, in Hydra's window, and never kiosk
# mode (holder, 2026-12-15: "take kiosk off fullscreen";
# project.md #page-fullscreen-in-place).
#
#   test/android/page_fullscreen.sh SERIAL HYDRA_APK
#
# SERIAL must be a throwaway phone -- an emulator (emulator-NNNN) or a hull
# phone on a loopback address: this clears hydra's data. Opens a page that is
# one button asking for fullscreen, taps it, and presses Back, twice: each
# time the window must say it gave the page the screen, the view must go
# fullscreen and come back, and Hydra must still be running. Exits 0 when all
# hold, 1 naming each that does not. Bounded: every adb call by `timeout`,
# each wait by a count.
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
log() { sh_ logcat -d; }

a install -r "$hydra_apk" > /dev/null || { echo "hydra did not install" >&2; exit 1; }
sh_ pm clear "$hydra" > /dev/null
sh_ am start -n "$hydra/.HydraActivity" > /dev/null
sleep 12
sh_ logcat -c
url='data:text/html,<body style="margin:0"><button style="width:100vw;height:100vh" onclick="document.body.requestFullscreen()">go</button></body>'
sh_ am start -a android.intent.action.VIEW -d "'$url'" -n "$hydra/.HydraActivity" > /dev/null
# Where the page is: the last placement of the view that loaded it.
i=0; at=
until [ -n "$at" ] || [ "$i" -ge 30 ]; do
	sleep 1; i=$((i + 1))
	at=$(log | sed -n 's/.*hydra.view: view [0-9]*: at \([0-9]*\),\([0-9]*\) \([0-9]*\)x\([0-9]*\)$/\1 \2 \3 \4/p' | tail -1)
done
[ -n "$at" ] || { echo "FAIL the page was never placed (no view in 30 s)" >&2; exit 1; }
set -- $at
x=$(($1 + $3 / 2)); y=$(($2 + $4 / 2))
sleep 3

for round in 1 2; do
	sh_ logcat -c
	# A finger's tap, not `input tap`, which has no length.
	sh_ input swipe "$x" "$y" "$x" "$y" 90
	sleep 3
	if log | grep -q 'fullscreen: the page asked for the screen' && log | grep -q 'fullscreen on'
	then pass "round $round: the page got the screen"
	else fail "round $round: the page asked and did not get the screen"; fi
	if log | grep -q 'kiosk:'; then fail "round $round: kiosk mode took part"; fi
	sh_ input keyevent BACK
	sleep 3
	if log | grep -q 'fullscreen off'; then pass "round $round: Back gave the screen back"
	else fail "round $round: Back did not end the page's fullscreen"; fi
done
if [ -n "$(sh_ pidof "$hydra")" ]; then pass "Hydra is still running"
else fail "Hydra is not running"; fi
sh_ am force-stop "$hydra"
exit $failed
