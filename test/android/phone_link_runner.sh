#!/bin/sh
# One hydra-link on the phone, whatever is asked of it and when (project.md
# #phone-call-link): offered several times before there is a process, offered
# again while it waits to start again, forgotten and offered in one breath,
# and found with its keys half made.
#
#   test/android/phone_link_runner.sh SERIAL HYDRA_APK
#
# SERIAL must be a throwaway phone -- an emulator (emulator-NNNN) or a hull
# phone on a loopback address -- whose adb can be root: this clears hydra's
# data and sends it what only its own window may. Exits 0 when all of it
# holds, 1 naming each that does not. Bounded: every adb call by `timeout`,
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
want() { sh_ am broadcast -a "$hydra.PHONE_LINK" -p "$hydra" --ez on "$1" > /dev/null; }
links() { sh_ 'ps -A -o PID,ARGS' | grep '[l]ibhydra_link.so' | grep -c -- '--socket='; }
log() { sh_ logcat -d -s hydra.link; }
said() { log | grep -c "$1"; }
# $1 tries of a second for $2... to hold.
within() {
	n=$1; shift
	while [ "$n" -gt 0 ]; do "$@" && return 0; n=$((n - 1)); sleep 1; done
	return 1
}
started() { [ "$(said 'hydra-link started')" -ge "$1" ]; }
# The host's key, 64 digits from the prekey's fifth; what follows changes.
# Asked as the app: hydra-link answers no other user, root included.
key() { sh_ "run-as $hydra sh -c 'echo get prekey | toybox nc -U -w 3 files/link/s'" | sed -n 's/^ok ....\([0-9a-f]\{64\}\).*/\1/p'; }

a install -r "$hydra_apk" > /dev/null || { echo "hydra did not install" >&2; exit 1; }
a root > /dev/null; sleep 3
timeout 30 "$adb" connect "$serial" > /dev/null 2>&1
[ "$(sh_ id -u)" = 0 ] || { echo "this phone's adb is not root; nothing tested" >&2; exit 2; }
sh_ pm clear "$hydra" > /dev/null
sh_ logcat -c
sh_ cmd notification disallow_listener "$hydra/$hydra.NotificationSorter"
sh_ cmd notification allow_listener "$hydra/$hydra.NotificationSorter"
sorter() { [ -n "$(sh_ pidof $hydra:sorter)" ]; }
within 30 sorter || { echo "the sorter never ran; nothing tested" >&2; exit 2; }
sleep 2

sh_ "for i in 1 2 3; do am broadcast -a $hydra.PHONE_LINK -p $hydra --ez on true; done" > /dev/null
within 20 started 1; sleep 4
[ "$(links)" = 1 ] && [ "$(said 'hydra-link started')" = 1 ] && pass "offered three times, one runs" \
	|| fail "offered three times: $(links) running, started $(said 'hydra-link started') times"
first=$(key)

sh_ pkill -9 -f libhydra_link.so
sleep 1; want true; want true
within 20 started 2; sleep 4
[ "$(links)" = 1 ] && [ "$(said 'hydra-link started')" = 2 ] && pass "ended and offered again, one runs" \
	|| fail "ended and offered again: $(links) running, started $(said 'hydra-link started') times"
[ -n "$first" ] && [ "$(key)" = "$first" ] && pass "with the keys it had" || fail "with other keys than it had"

sh_ "am broadcast -a $hydra.PHONE_LINK -p $hydra --ez on false; am broadcast -a $hydra.PHONE_LINK -p $hydra --ez on true" > /dev/null
within 20 started 3; sleep 4
now=$(key)
[ "$(links)" = 1 ] && [ -n "$now" ] && [ "$now" != "$first" ] && pass "forgotten and offered at once, one runs with new keys" \
	|| fail "forgotten and offered at once: $(links) running, keys '$first' then '$now'"

want false; sleep 5
[ "$(links)" = 0 ] && [ -z "$(sh_ "ls -d /data/data/$hydra/files/link 2>/dev/null")" ] && pass "forgotten, nothing runs and nothing is left" \
	|| fail "forgotten: $(links) running, '$(sh_ "ls /data/data/$hydra/files/link 2>/dev/null")' left"

# As a phone switched off while the keys were made leaves it.
sh_ "run-as $hydra sh -c 'mkdir -p files/link/store && echo x > files/link/store/half && touch files/link/on'"
sh_ "kill -9 \$(pidof $hydra:sorter)"
within 60 started 4; sleep 4
now=$(key)
case $now in
?*) [ "$(links)" = 1 ] && [ "$(said 'half made')" = 1 ] && pass "keys half made are made again" \
	|| fail "keys half made: $(links) running, said $(said 'half made') times" ;;
*) fail "keys half made: it does not serve ('$now')" ;;
esac
[ "$failed" = 0 ] || log | tail -40 >&2
exit $failed
