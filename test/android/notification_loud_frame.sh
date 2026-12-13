#!/bin/sh
# A loud notification on a locked phone: the frame comes up over the lock
# screen, the torch strobes where there is one, and a tap on the frame ends
# the alert (LoudAlert, EdgeFrame; holder, 2026-12-13).
#
#   test/android/notification_loud_frame.sh SERIAL HYDRA_APK PROBE_APK [SHOT.png]
#
# SERIAL must be an emulator (emulator-NNNN): this clears hydra's data and
# grants it notification access. PROBE_APK is test/android/assistant_probe's
# build.sh output. SHOT, when given, names three pictures of the frame, SHOT-1.png... Exits 0
# when every case holds, 1 naming each that does not.
#
# Bounded: four cases, each waited for at most $settle seconds, every adb
# call under timeout. The listener's access is taken back and the probe's
# notifications withdrawn on any exit.
set -u
serial=${1:?SERIAL}; hydra_apk=${2:?HYDRA_APK}; probe_apk=${3:?PROBE_APK}; shot=${4:-}
case $serial in
emulator-*) ;;
*) echo "refusing $serial: not an emulator; this takes over its notifications" >&2; exit 2 ;;
esac
adb=${ADB:-adb}
settle=${SETTLE:-20}
hydra=se.vibes.hydra
probe=se.vibes.hydra.assistantprobe
listener=$hydra/.NotificationSorter
failed=0

a() { timeout 60 "$adb" -s "$serial" "$@"; }
sh_() { a shell "$@" | tr -d '\r'; }
finish() {
	a shell cmd notification disallow_listener "$listener" > /dev/null 2>&1
	a shell cmd notification cancel_all "$probe" > /dev/null 2>&1 || true
}
trap finish EXIT INT TERM
pass() { echo "ok   $1"; }
fail() { echo "FAIL $1" >&2; failed=1; }
log_has() { sh_ logcat -d -s hydra.notifications:I | grep -q "$1"; }
# Waits up to $settle seconds for a line in the listener's log.
wait_log() {
	i=0
	until log_has "$1"; do
		i=$((i + 1)); [ "$i" -ge "$settle" ] && return 1
		sleep 1
	done
}
frame_up() { sh_ dumpsys activity activities | grep -q 'EdgeFrame'; }
wait_frame() {
	want=$1; i=0
	while :; do
		if frame_up; then [ "$want" = up ] && return 0; else [ "$want" = gone ] && return 0; fi
		i=$((i + 1)); [ "$i" -ge "$settle" ] && return 1
		sleep 1
	done
}

a install -r "$hydra_apk" > /dev/null || { echo "hydra did not install" >&2; exit 1; }
a install -r "$probe_apk" > /dev/null || { echo "probe did not install" >&2; exit 1; }
sh_ pm clear "$hydra" > /dev/null
sh_ pm grant "$probe" android.permission.POST_NOTIFICATIONS
sh_ pm grant "$hydra" android.permission.POST_NOTIFICATIONS
sh_ run-as "$hydra" mkdir -p files
printf 'loud app "%s" text "ring"\n' "$probe" |
	a shell "run-as $hydra sh -c 'cat > files/notification-rules.txt'"
sh_ cmd notification cancel_all "$probe" > /dev/null 2>&1
sh_ logcat -c
sh_ cmd notification allow_listener "$listener" > /dev/null
wait_log listening || { echo "the listener never connected" >&2; exit 1; }

# Screen off and locked, as a phone in a pocket.
sh_ input keyevent KEYCODE_SLEEP
sleep 2
sh_ am broadcast -n "$probe/.ProbePoster" -a post --es tag door --es text ring > /dev/null

wait_log 'alerting:' && pass "a loud one alerts" || fail "a loud one alerts"
sh_ logcat -d -s hydra.notifications:I | grep 'alerting:' | tail -1 | sed 's/^/     /'
wait_frame up && pass "the frame is up over the locked screen" || fail "the frame is up over the locked screen"
# Up is not shown: with Hydra's own notifications refused, the frame's
# full-screen intent was dropped and the screen stayed off.
sh_ dumpsys power | grep -q 'mWakefulness=Awake' && pass "and the screen is on" || fail "and the screen is on"
log_has 'torch(strobe' || log_has 'torch(none)' && pass "the torch strobes, or there is none" \
	|| fail "the torch strobes, or there is none"
if [ -n "$shot" ]; then
	# Three pictures half a pulse apart, the band being dark in some.
	for n in 1 2 3; do
		sleep 0.5
		a shell screencap -p /sdcard/loud.png && a pull /sdcard/loud.png "${shot%.png}-$n.png" > /dev/null
	done
	a shell rm /sdcard/loud.png
fi
# A tap on the frame: answered, and the frame gone.
size=$(sh_ wm size | sed -n 's/.*: \([0-9]*\)x\([0-9]*\).*/\1 \2/p' | tail -1)
set -- $size
sh_ input tap $(($1 / 2)) $(($2 / 2))
wait_log 'alert stopped: answered' && pass "a tap on it ends the alert" || fail "a tap on it ends the alert"
wait_frame gone && pass "and the frame goes" || fail "and the frame goes"
# The full-screen intent's own notification (LoudAlert.FRAME_NOTIFICATION,
# 0x4c4f5544) is gone once the frame is up: it copies nothing.
! sh_ dumpsys notification | grep -q "pkg=$hydra .*id=1280267588" \
	&& pass "no notification of hydra's is left in the shade" || fail "no notification of hydra's is left in the shade"
sh_ input keyevent KEYCODE_WAKEUP > /dev/null
exit "$failed"
