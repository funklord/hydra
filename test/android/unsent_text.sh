#!/bin/sh
# Text typed into a page and not sent outlives the limit on loaded tabs on a
# phone (project.md #unsent-work): with one tab kept loaded, a page with a box
# made by script is typed into and another page is opened.
#
#   test/android/unsent_text.sh SERIAL HYDRA_APK
#
# SERIAL must be a throwaway phone -- an emulator (emulator-NNNN) or a hull
# phone on a loopback address -- whose adb can be root: this clears hydra's
# data. Exits 0 when it holds, 1 naming what does not. Bounded: every adb call
# by `timeout`, each wait by a count; the server here ends with the script.
set -u
serial=${1:?SERIAL}; hydra_apk=${2:?HYDRA_APK}
case $serial in
emulator-*|127.*:*) ;;
*) echo "refusing $serial: not a throwaway phone; this clears hydra's data" >&2; exit 2 ;;
esac
adb=${ADB:-adb}
hydra=se.vibes.hydra
failed=0
work=$(mktemp -d) || exit 2
port=18473

a() { timeout 60 "$adb" -s "$serial" "$@"; }
sh_() { a shell "$@" | tr -d '\r'; }
pass() { echo "ok   $1"; }
fail() { echo "FAIL $1" >&2; failed=1; }
open_page() { sh_ am start -a android.intent.action.VIEW -d "http://127.0.0.1:$port/$1" -p "$hydra" > /dev/null; sleep 7; }
# What the page last told the server its box holds.
held() { sed -n "s/.*GET \/held?$1=\([^ ]*\) .*/\1/p" "$work/log" | tail -1; }

cat > "$work/app.html" <<'P'
<title>composer</title><meta name=viewport content="width=device-width"><body style="margin:0"><script>
const d = document.createElement('div'); d.contentEditable = true; d.style = 'height:90vh;font:30px sans-serif'; document.body.append(d);
const born = Date.now();
setInterval(() => { if (!document.hidden) fetch('/held?' + born + '=' + encodeURIComponent(d.textContent.trim() || 'nothing')) }, 1000);
fetch('/born?' + born);
</script>
P
echo '<title>other</title>other' > "$work/other.html"
echo '<title>plain</title>plain' > "$work/plain.html"
(cd "$work" && exec timeout 600 python3 -u -m http.server "$port" --bind 127.0.0.1 > "$work/out" 2> "$work/log") &
server=$!
trap 'kill $server 2>/dev/null; rm -f "$work/app.html" "$work/other.html" "$work/plain.html" "$work/log" "$work/out"; rmdir "$work"' EXIT

a install -r "$hydra_apk" > /dev/null || { echo "hydra did not install" >&2; exit 2; }
sh_ pm clear "$hydra" > /dev/null
for d in files/settings/hydra files/.config/hydra; do
	sh_ "run-as $hydra sh -c 'mkdir -p $d && printf \"[tabs]\\nliveViews=1\\n\" > $d/hydra.ini'"
done
a reverse "tcp:$port" "tcp:$port" > /dev/null
sh_ am start -n "$hydra/.HydraActivity" > /dev/null; sleep 12

open_page app.html
size=$(sh_ wm size | sed -n 's/.*: //p' | tail -1)
first=$(sed -n 's/.*GET \/born?\([0-9]*\) .*/\1/p' "$work/log" | tail -1)
# Tapped again if need be: a page just up takes no tap yet.
i=0
while [ "$i" -lt 5 ]; do
	sh_ input tap $((${size%x*} / 2)) $((${size#*x} / 2)); sleep 3
	sh_ input text half; sleep 3
	case $(held "$first") in *half*) break ;; esac
	i=$((i + 1))
done
case $(held "$first") in *half*) ;; *) echo "nothing was typed ('$(held "$first")'); nothing tested" >&2; exit 2 ;; esac
open_page other.html; sleep 5
# The state of a row, from the tree file: "open" is loaded, "suspended" is not.
state() { sh_ "run-as $hydra sh -c 'find files -name tree.txt -exec cat {} +'" | sed -n "s/.*\] *\([a-z]*\) .*$1.*/\1/p" | tail -1; }
sh_ logcat -d | grep -q 'still there: "true"' && pass "asked, the page says it holds text" || fail "the page was not asked, or said no"
[ "$(state app.html)" = open ] && pass "and stays loaded past a limit of one" || fail "its tab is '$(state app.html)'"
# The control: one with nothing typed, opened and left the same way.
open_page plain.html; open_page other.html; sleep 5
[ "$(state plain.html)" = suspended ] && pass "a page with nothing typed is put to sleep" || fail "the control's tab is '$(state plain.html)'"
exit $failed
