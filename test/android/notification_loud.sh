#!/bin/sh
# A loud notification does what the rules say on the phone -- the alarm,
# the screen woken, the torch where there is one -- and stops when the
# notification goes. The original is left as its app posted it.
#
#   test/android/notification_loud.sh SERIAL HYDRA_APK PROBE_APK
#
# SERIAL must be an emulator (emulator-NNNN): this clears hydra's data and
# grants it notification access, which on a phone would take its
# notifications over. PROBE_APK is test/android/assistant_probe's build.sh
# output. Exits 0 when every case holds, 1 naming each that does not.
#
# Bounded: a fixed list of cases, each waited for at most $settle seconds,
# every adb call under timeout. Afterwards the listener's access is taken
# back and the probe's notifications withdrawn, on any exit; an alert left
# running stops by itself within a minute.
set -u
serial=${1:?SERIAL}; hydra_apk=${2:?HYDRA_APK}; probe_apk=${3:?PROBE_APK}
case $serial in
emulator-*) ;;
*) echo "refusing $serial: not an emulator; this takes over its notifications" >&2; exit 2 ;;
esac
adb=${ADB:-adb}
settle=${SETTLE:-15}
hydra=se.vibes.hydra
probe=se.vibes.hydra.assistantprobe
listener=$hydra/.NotificationSorter
failed=0

a() { timeout 60 "$adb" -s "$serial" "$@"; }
sh_() { a shell "$@" | tr -d '\r'; }
finish() {
	a shell cmd notification disallow_listener "$listener" > /dev/null 2>&1
	a shell am force-stop "$probe" > /dev/null 2>&1
	a shell cmd notification cancel_all "$probe" > /dev/null 2>&1 || true
}
trap finish EXIT INT TERM

post() { sh_ am broadcast -n "$probe/.ProbePoster" -a post "$@" > /dev/null; }
take_back() { sh_ am broadcast -n "$probe/.ProbePoster" -a cancel --es tag "$1" > /dev/null; }
pass() { echo "ok   $1"; }
fail() { echo "FAIL $1" >&2; failed=1; }
said() { sh_ logcat -d -s hydra.notifications:I | grep -c "$1"; }
# Waits until the log has said $1 $2 times, at most $settle seconds.
wait_said() {
	i=0
	while [ "$(said "$1")" -lt "$2" ] && [ "$i" -lt "$settle" ]; do sleep 1; i=$((i + 1)); done
}
awake() { sh_ dumpsys power | grep -q 'mWakefulness=Awake'; }
# A player on the alarm stream, playing.
alarm_playing() { sh_ dumpsys audio | grep 'state:started' | grep -q 'USAGE_ALARM'; }

a install -r "$hydra_apk" > /dev/null || { echo "hydra did not install" >&2; exit 1; }
a install -r "$probe_apk" > /dev/null || { echo "probe did not install" >&2; exit 1; }
sh_ pm clear "$hydra" > /dev/null
sh_ pm grant "$probe" android.permission.POST_NOTIFICATIONS
sh_ run-as "$hydra" mkdir -p files
sh_ cmd notification cancel_all "$probe" > /dev/null 2>&1
printf 'loud torch alarm screen app "%s" text "ring"\nloud quiet app "%s" text "hush"\n' "$probe" "$probe" |
	a shell "run-as $hydra sh -c 'cat > files/notification-rules.txt'"
sh_ logcat -c
sh_ cmd notification allow_listener "$listener" > /dev/null
i=0
until [ "$(said listening)" -ge 1 ]; do
	i=$((i + 1)); [ "$i" -ge 30 ] && { echo "the listener never connected" >&2; exit 1; }
	sleep 1
done

# The screen off first, so that waking it is something seen.
sh_ input keyevent KEYCODE_SLEEP
sleep 2
awake && echo "     (the screen would not go off; the wake is not measured)"
post --es tag ring --es text ring
wait_said 'alerting:' 1
[ "$(said 'alerting:.* alarm.* screen')" -ge 1 ] && pass "a loud one alerts as its rule says" \
	|| fail "a loud one alerts as its rule says ($(sh_ logcat -d -s hydra.notifications:I | grep 'alerting:' | head -1))"
sleep 1
awake && pass "the screen is woken" || fail "the screen is woken"
alarm_playing && pass "the alarm plays, on the alarm stream" || fail "the alarm plays, on the alarm stream"
sh_ dumpsys notification --noredact | grep -q "pkg=$probe .*tag=ring" \
	&& pass "the original is left in the shade" || fail "the original is left in the shade"

take_back ring
wait_said 'alert stopped: answered' 1
[ "$(said 'alert stopped: answered')" -ge 1 ] && pass "it stops when the notification goes" \
	|| fail "it stops when the notification goes"
sleep 1
alarm_playing && fail "the alarm is quiet again" || pass "the alarm is quiet again"

post --es tag hush --es text hush
wait_said 'loud se.vibes' 2
sleep 2
[ "$(said 'alerting:')" -eq 1 ] && pass "a quiet loud one does nothing on the phone" \
	|| fail "a quiet loud one does nothing on the phone"

# An ongoing one posted again with the same words is an update, not news.
post --es tag stuck --es text ring --ez ongoing true
wait_said 'alerting:' 2
post --es tag stuck --es text ring --ez ongoing true
wait_said 'loud se.vibes' 4
sleep 2
[ "$(said 'alerting:')" -eq 2 ] && pass "an update with the same words alerts once" \
	|| fail "an update with the same words alerts once ($(said 'alerting:') alerts)"
take_back stuck
wait_said 'alert stopped' 2

exit "$failed"
