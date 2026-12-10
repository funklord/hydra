#!/bin/sh
# No notification is lost to the listener: each one another app posts is,
# once the listener has acted, still in the shade -- as the app's own or as
# hydra's copy of it -- unless a rule the person wrote hid it, and then the
# history has it.
#
#   test/android/notification_no_loss.sh SERIAL HYDRA_APK PROBE_APK
#
# SERIAL must be an emulator (emulator-NNNN): this clears hydra's data and
# grants it notification access, which on a phone would take its
# notifications over. PROBE_APK is test/android/assistant_probe's build.sh
# output. Exits 0 when every case holds, 1 naming each that does not.
#
# Bounded: a fixed list of cases, each waited for at most $settle seconds,
# every adb call under timeout. Afterwards the listener's access is taken
# back and the probe's notifications withdrawn, on any exit.
set -u
serial=${1:?SERIAL}; hydra_apk=${2:?HYDRA_APK}; probe_apk=${3:?PROBE_APK}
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
	a shell cmd notification disallow_listener "$listener" 0 > /dev/null 2>&1
	a shell am force-stop "$probe" > /dev/null 2>&1
	a shell cmd notification cancel_all "$probe" > /dev/null 2>&1 || true
}
trap finish EXIT INT TERM

# Who has what posted: "PACKAGE TAG" per active notification.
posted() {
	sh_ dumpsys notification --noredact |
		sed -n 's/.*NotificationRecord(0x[0-9a-f]*: pkg=\([^ ]*\) user=[^ ]* id=[0-9-]* tag=\([^ ]*\) .*/\1 \2/p'
}
post() { sh_ am broadcast -n "$probe/.ProbePoster" -a post "$@" > /dev/null; }
history_has() { sh_ run-as "$hydra" cat files/notification-history.jsonl 2> /dev/null | grep -c "$1"; }
pass() { echo "ok   $1"; }
fail() { echo "FAIL $1" >&2; failed=1; }

# Kept: the original under its own tag, or a copy whose tag is its key.
kept() {
	printf '%s\n' "$now" | awk -v p="$probe" -v h="$hydra" -v t="$1" '
		($1 == p && $2 == t) || ($1 == h && $2 ~ ("\\|" p "\\|1\\|" t "\\|")) { n++ }
		END { exit n ? 0 : 1 }'
}
is_copy() {
	printf '%s\n' "$now" | awk -v h="$hydra" -v p="$probe" -v t="$1" '
		$1 == h && $2 ~ ("\\|" p "\\|1\\|" t "\\|") { n++ } END { exit n ? 0 : 1 }'
}
is_original() { printf '%s\n' "$now" | awk -v p="$probe" -v t="$1" '$1 == p && $2 == t { n++ } END { exit n ? 0 : 1 }'; }

# Wait until the listener has acted on everything: nothing of the probe's
# changes for three seconds running, or $settle seconds have gone.
wait_quiet() {
	last=; same=0; i=0
	while [ "$i" -lt "$settle" ] && [ "$same" -lt 3 ]; do
		sleep 1; i=$((i + 1))
		now=$(posted)
		if [ "$now" = "$last" ]; then same=$((same + 1)); else same=0; last=$now; fi
	done
}

a install -r "$hydra_apk" > /dev/null || { echo "hydra did not install" >&2; exit 1; }
a install -r "$probe_apk" > /dev/null || { echo "probe did not install" >&2; exit 1; }
sh_ pm clear "$hydra" > /dev/null
sh_ pm grant "$probe" android.permission.POST_NOTIFICATIONS
sh_ run-as "$hydra" mkdir -p files
sh_ cmd notification cancel_all "$probe" > /dev/null 2>&1
sh_ logcat -c
sh_ cmd notification allow_listener "$listener" > /dev/null
i=0
until sh_ logcat -d -s hydra.notifications:I | grep -q listening; do
	i=$((i + 1)); [ "$i" -ge 30 ] && { echo "the listener never connected" >&2; exit 1; }
	sleep 1
done

# A rule, for the one case that is hidden on purpose.
printf 'hide app "%s" text "banme"\n' "$probe" |
	a shell "run-as $hydra sh -c 'cat > files/notification-rules.txt'"

# Hydra not allowed to post: every copy is refused, without an error.
# The Fold3 was in this state on 2026-12-10, its first install.
post --es tag refused --es text refused
wait_quiet
is_original refused && pass "with hydra not allowed to post, the original stays" \
	|| fail "with hydra not allowed to post, the original stays"
sh_ pm grant "$hydra" android.permission.POST_NOTIFICATIONS
sh_ am broadcast -n "$probe/.ProbePoster" -a cancel --es tag refused > /dev/null

post --es tag single --es text plain
post --es tag buttons --es text three --ei actions 3
post --es tag stuck --es text ongoing --ez ongoing true
post --es tag chat --es text grouped --es group g1
post --es tag banned --es text banme
# Two rounds of 40: the probe stays under the system's limit of 50 active
# notifications per app, so all it posts is posted, and hydra's copies go
# past it, at the rate one app's burst allows. The API 33 emulator kept all
# 82 of hydra's (2026-12-10); a system that drops some must cost no original.
post --es tag burst --es text many --ei count 40
wait_quiet
post --es tag again --es text more --ei count 40
wait_quiet

is_copy single && ! is_original single && pass "a plain one is replaced by its copy" \
	|| fail "a plain one is replaced by its copy"
is_original buttons && pass "one with three buttons is left as it is" || fail "one with three buttons is left as it is"
is_original stuck && pass "an ongoing one is left as it is" || fail "an ongoing one is left as it is"
kept chat && pass "a grouped one is kept" || fail "a grouped one is kept"
! is_original summary-g1 && pass "its group's summary, with nothing left under it, goes" \
	|| fail "its group's summary, with nothing left under it, goes"
! kept banned && [ "$(history_has banme)" -ge 1 ] && pass "a banned one is hidden, and in the history" \
	|| fail "a banned one is hidden, and in the history"
lost=0; copies=0
for t in burst again; do
	for n in $(seq 0 39); do
		kept "$t-$n" || lost=$((lost + 1))
		is_copy "$t-$n" && copies=$((copies + 1))
	done
done
echo "     80 in two bursts: $copies copied, $((80 - copies - lost)) left as posted, $lost lost"
[ "$lost" -eq 0 ] && pass "none of 80 in two bursts is lost" || fail "none of 80 in two bursts is lost"

exit "$failed"
