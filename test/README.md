# Test harnesses

Two kinds live here.

- **`test/*.cpp`** — offline suites. Deterministic, no display needed. These
  are the ones to run routinely.
- **`test/live/try_*.cpp`** — live drivers. They build the *whole shell* and
  drive it on a real X display, which is how several defects in this project
  were found that no offline test could see. Expensive to build; see the
  warning below.

Nothing here is wired into a test runner, and the app's own `hydra.pro` does
not reference it. Building the app never builds the tests.

## ⚠️ Build this with a job limit

**Do not run `make -j` with no number.** Each live driver compiles **~76** app sources and links Qt
WebEngine; there are **39** of them, and unbounded parallelism on a many-core
machine will try to hold well over 20 GB. (Both numbers said something smaller
for a long time, because nothing counts them — `ls src/*.cpp | wc -l` and
`ls test/live/try_*.cpp | wc -l` do.)
That has taken a desktop session down on this machine — twice — and it is worse
if a local model is loaded at the same time, because a 14B model holds ~10 GB
before the compiler starts.

```sh
make test                          # every offline suite, built and run
make test-one T=test_seam          # or one at a time
make -C test -j2 offline          # or drive the test tree directly;
                                   # a limit, always
```

Free memory first if a model is running:

```sh
pkill -f 'ollama serve'
```

## Running them

### Need nothing but a build

Twelve of these were written in one sweep through code that no test had ever
named. Four of the nine files that sweep covered were wrong — see `project.md` —
and every one of those bugs produced a plausible answer rather than a crash, so
the suites below are worth more than their pass counts suggest.

| suite | covers |
|---|---|
| `test_seam` | the download transport seam: routing, consent gate, per-source concurrency, cancel, failure paths, pump re-entrancy |
| `test_pick` | which file in a multi-file job Watch aims at, driven through the visible tree |
| `test_fetcher` | the blocking fetcher: a real socket, the page's context, the cap, the timeout, and that a blocked caller times out rather than hanging |
| `test_helpers` | the §11.5.1 helper tier: the allowlist, the budgets, the transcript, and a script following a manifest through the sandbox |
| `test_streamtype` | the §10 content-type tier: classification, and a fake origin answering as the real one does |
| `test_extractor` | the generated-extractor sandbox and the rules that a proposal cannot invent a URL, return a segment, or return the page itself |
| `test_scripts` | every piece of JavaScript this browser injects, parsed — read out of `src/` rather than from a list, because seven of the eleven are file-local `const char *` no test can name |
| `test_extloop` | the review loop end to end with a stub provider standing in for a model |
| `test_settings` | settings persistence, the uninstalled-player fallback, the custom-player command template |
| `test_ytdlp` | parsing yt-dlp's answer and the format preference — the risky part is reading the JSON, not running the process |
| `test_bridge` | calling a shell object from a page by name, and above all what it refuses — `deleteLater()`, signals, unchecked argument types |
| `test_hls` | the HLS manifest parser: variants, segments, byte ranges, and the tags that carry their URI inline and would steal the next line |
| `test_assembler` | assembling a stream into one file against an in-process CDN that honours `Range`, including the byte-range playlist the parser fix was for |
| `test_tree` | the tree file and the AI payload, round-tripped — including a title containing the field separator, which used to lose the url |
| `test_state` | per-node suspended state: byte-for-byte blobs, binary with NULs, and two ids that must not share one file |
| `test_crypto` | the crypto shim's edges — wrong key, tampered byte, short buffer — and the contract when libsodium is absent |
| `test_picker` | what "zap this" hands the shell, and that a page cannot say which site it is |
| `test_autofill` | the gate between a page and the vault: origin, HTTPS, policy, and the order the refusals come in |
| `test_diff` | "no node left behind" — the reorganizer's repair rules and the undo snapshot |
| `test_model` | the tree model against Qt's own `QAbstractItemModelTester`, plus sorting and the search that must keep a hit's ancestors |
| `test_signals` | the evidence the filter loop reasons from, and why observed and suspect are different lists |
| `test_kiosk` | kiosk mode's borrow-and-return contract: the widget goes back where it came from |
| `test_bundle` | every setting through one INI file and back, and the refusals — an import that quietly applies nothing looks exactly like one that worked |
| `test_theme` | which colour scheme the desktop is in: `decide()` over what each source said, including the combination this machine produces, where Qt's own answer is `Unknown` |
| `test_session` | reading another browser's open tabs off disk: the mozlz4 container, both LZ4 decoders against a *reference implementation* on this machine's real Firefox session, and the profiles.ini trap where `Default=1` names a stub; the poller, driven against a real file rewritten underneath it; and the Chromium SNSS replay, against both a live session and a log the suite builds itself, its bytes read by what situ generated from `src/wire/session_file.situ` |
| `test_bookmarks` | a browser's bookmarks file in and out of the tree: folders, names, dates and tags, what is left out, and damaged and very deep files |
| `test_tab_bundle` | one Hydra's tabs in a file and merged into another's tree: what goes, what is recognised the second time, and what a damaged file may do |
| `test_vault` | a KeePass file opened, changed and written by Hydra: damaged ones, another program's changes meanwhile, whose page an entry is for, a login filled and saved -- and, with `keepassxc-cli` there, KeePassXC reading ours and the other way round. Every file is made for the run |
| `test_spelling` | which dictionaries are used for the system's languages, and the choice as it is kept: following writes nothing |
| `test_private_session` | a private window's directory: what comes along and what does not, a protection that cannot be copied refusing the window, and the sweep taking a killed one's and no open one's |
| `test_phone_link` | the link to a phone: what is a number to call, whose key an offer carries, and with `hydra-link` built a whole pairing and call over loopback, the suite playing the phone |
| `test_stored_cookies` | the engine's own cookie file read at start: what is kept, what is left out and said, and the file yt-dlp reads them in |
| `test_credstore` | where the KeePassXC pairing lives between runs: the encoding exhaustively, and — given a Secret Service and `HYDRA_SECRET_KIND` — a real save/load/replace/clear round trip |

```sh
make test                    # all of them, from the repo root
make test-one T=test_seam    # or just one
```

`make test` builds and runs every suite in this section, reports each one's
count, and names the ones it did **not** run and why — a suite that needs a
helper server or a model is listed rather than quietly skipped. It sets
`QT_QPA_PLATFORM=offscreen` and gives `test_credstore` a keyring item of its
own, which are the two things easy to forget by hand. Driven directly it is:

```sh
QT_QPA_PLATFORM=offscreen ./test/build-make/test_seam
```

#### Under the sanitizers

```sh
make test-sanitize                    # all of them
make test-sanitize T=test_settings    # or just one
```

Same suites, built with ASan and UBSan into `test/build-san` and run out of
it, so the ordinary build is untouched and the two can coexist. It is a
separate target because a sanitized suite runs at roughly the factor ASan
costs, which turns the sweep into a long job rather than a quick one.

Two things worth knowing before using it. **`make` rebuilds on timestamps, not
on flags**, so changing the sanitizer arguments invalidates nothing — clear
`test/build-san` when you change them, or you will debug an error you have
already fixed. And **leaks are off** (`detect_leaks=0`): Qt and Chromium hold
allocations at exit by design and their reports bury the use-after-free and
overflow findings this is for. Turning leaks on is one word in the root
Makefile and is worth its own pass, a suite at a time.

`policy_engine`'s rule-set lock is the worked example of what it catches —
see `project.md`.

### Need a helper server

Start the helper, run the suite, stop the helper.

| suite | helper |
|---|---|
| `test_helpers_live` | the helper tier against a real CDN, with a hand-written extractor so a failure is the tier's and not a prompt's — takes a fresh capture from `try_extract` |

### Needs a running KeePassXC

**Unattended, in a machine: `make hull-keepass`.** It runs `try_keepass`
twice (pairing, then the stored pairing with nobody to ask) and then
`try_autofill` against the shell, inside a hull machine that brings its own
throwaway vault, KeePassXC, display, session bus and keyring, with no
network (`test/hull/keepass`). The rig answers KeePassXC's association and
generator windows with xdotool and locks the vault over KeePassXC's D-Bus
for the last check. It needs `hull` at `$(HULL)` (default
`~/src/hull/build/hull`); the image is built once, with the network, by
`make hull-keepass-image`. This is the way to test against KeePassXC: it
cannot reach your own vault, whose socket lives in a runtime directory the
machine does not share.

**By hand**, `try_keepass` drives the §13.1 bridge against a real KeePassXC.
Set up one that touches nothing of yours — its own config, its own database:

```sh
KP=/tmp/hydra-kp; mkdir -p $KP
printf 'hydratest\nhydratest\n' | keepassxc-cli db-create $KP/test.kdbx --set-password
printf 'hydratest\ns3cr3t-from-vault\n' | keepassxc-cli add $KP/test.kdbx \
    --username alice --url http://127.0.0.1:9931 --password-prompt "Test Site"
printf '[Browser]\nEnabled=true\nAlwaysAllowAccess=true\n' > $KP/keepassxc.ini
printf 'hydratest\n' | keepassxc --config $KP/keepassxc.ini \
    --localconfig $KP/local.ini --pw-stdin $KP/test.kdbx &
./test/build-make/try_keepass
```

**Check the database actually opened.** `--pw-stdin` is taken from standard
input, and a shell that backgrounds the process may hand it nothing — the window
then sits on a password prompt with the vault locked, and the driver reports
*"Database not opened (code 1)"* where it would otherwise say *"association
failed (code 8)"*. Both are correct refusals, so the run still passes; but
pairing needs the vault open. Unlock it in the window with `hydratest` if it is
waiting.

Everything up to pairing runs unattended: the socket, the key exchange, and the
answer a saved-but-unknown pairing gets. The precondition **connects** rather
than checking the path exists — that path is a symlink which outlives the
process, so an exited KeePassXC leaves one behind and a driver that only looks
for it reports a listening server that is not there. **Pairing itself needs you**, because
KeePassXC asks a human whether this program may read the vault, and a browser
that could answer that for itself would be the bug. For the rest:

```sh
HYDRA_KEEPASS_INTERACTIVE=1 ./test/build-make/try_keepass   # then accept the dialog
HYDRA_KEEPASS_WRITE=1 ./test/build-make/try_keepass         # also checks saving
```

**The second one writes to the database**, which is why it is a separate
variable rather than part of the first. It saves a password for
`http://127.0.0.1:9932`, asks for it back, saves again naming the uuid that
came with it, and checks the site still has *one* entry rather than two --
the measurement that says whether an update is an update. It leaves that
entry behind, so run it against a throwaway vault and delete the entry
afterwards.

**Start this only when you are at the machine.** It waits three minutes for the
dialog and then reports the pairing as failed, which is honest but measures
nothing — several runs were lost that way. An unconfirmed run now says so and
declines the checks that depend on it, rather than reporting passes for an id
and key the test itself planted.

**And only the first run needs you.** The pairing is stored in the session
keyring, so every later run restores it, `test-associate`s it, and goes straight
to the login requests with no dialog at all. That is the whole point of
`credential_store`, and it is why `get-logins` is reachable unattended.

**Restart KeePassXC before an interactive run.** Measured, after five attempts
that produced nothing: a freshly started KeePassXC raises the *New key
association request* window, and an instance that has already served one
association stops raising it — same unlocked vault, same socket, same code-8
answer to a bogus pairing in the same run. One instance also exited mid-run
having written the association to the vault, leaving a stale socket behind, so
check `pgrep keepassxc` afterwards: the driver's precondition connects, and a
server that was alive when it connected can still be gone a minute later.

**Type a name in the dialog.** Accepting it with the name box empty creates no
association and sends no reply at all, so the driver waits out its full three
minutes and reports exactly what it reports when nobody clicked. The vault's
modification time is how to tell the two apart afterwards.

The driver writes to its **own** keyring item (`HYDRA_SECRET_KIND` defaults to
`keepassxc-association-try-keepass` here) so a test run can never overwrite or
delete a pairing you actually use. `test_credstore` refuses to touch the service
at all unless that variable names something other than the real item.

### Need libtorrent, and are held back for their runtime

`test_torrent` and `test_watch` build only when `libtorrent-rasterbar` is found.

`test_route` runs itself a second time through `route_tunnel.sh`, in a private
namespace with a real WireGuard device, so where downloads leave is read from a
server's log. It needs `unshare`, `wg`, `ip` and `nsenter` and no root, and prints
`HYDRA-SKIP:` where the kernel will not make the device.
They stand up a real seeder in-process and move a torrent over loopback — no
tracker, no DHT, the seeder connects directly, and **nothing has to be started
by hand**.

So they are not in `make test` for a different reason from the suites above:
they run here and pass here, and they are slow. Measured 2026-09-22, 36 s and
33 s against a 93-second `make test` — the pair nearly doubles the target a
person runs before every commit. Run one with `make test-one T=test_torrent`;
`make test` names them separately from the ones it genuinely cannot run.

**If a "throttled" local transfer finishes instantly**, that is not a bug in the
test: libtorrent puts loopback peers in `local_peer_class`, which is exempt from
rate limits. `test_watch` clears that class for 127/8 with
`set_peer_class_filter`, and any new test that needs a slow local transfer must
do the same.

### Need a model

`test_ytdlp_live` takes a URL and needs `yt-dlp` (PATH or the vendored
submodule). `test_live_model` needs Ollama serving; pass the model name:

```sh
QT_QPA_PLATFORM=offscreen ./test/build-make/test_live_model qwen2.5-coder:14b
```

With a second argument it replays evidence captured from a real page by
`try_extract` instead of the built-in synthetic set — which is the only way to
measure anything that transfers, since the two disagree (real segments arrive
disguised as `.woff2` web fonts, the synthetic ones as `.ts`):

```sh
DISPLAY=:0 ./test/build-make/try_extract https://site/watch/thing/ 60 /tmp/ev.json
HYDRA_MODEL_TIMEOUT_MS=900000 QT_QPA_PLATFORM=offscreen \
    ./test/build-make/test_live_model qwen2.5-coder:14b /tmp/ev.json
```

## Drivers are silent and offscreen

Both are defaults rather than options, and both were earned.

`QT_QPA_PLATFORM=offscreen` keeps twenty-seven windows off the screen of
whoever is using the machine, and every driver passes under it -- `try_menus`
scores *better* offscreen, because it stops competing with whatever else is
mapped. `SWEEP_ONSCREEN=1` uses the real display, which is only wanted when
appearance rather than behaviour is the question.

`QTWEBENGINE_CHROMIUM_FLAGS=--mute-audio` keeps them quiet. These drivers load
real pages, and a capture run against a video site plays it -- through the
speakers of the person sitting at the machine, for as long as the run takes.
Chromium's own flag, appended rather than assigned so a flag set for other
reasons survives.

The general rule behind both: **a test that takes over the machine it runs on
is a worse test**, whatever it proves. The same reasoning is why the scale
suite caps its own memory and why nothing here uses a capture tool that can
grab the X pointer.

## The tab tree at scale

`test_tree_scale` builds deliberately large and awkward trees from one
generator (`tree_gen.h`), parameterised on node count, folder width and nesting
depth. Modest sizes run as part of `make test`; the rest are opt-in:

```sh
HYDRA_SCALE_EXTREME=1 ./test/build-make/test_tree_scale
```

It **caps its own address space** at 2 GB with `setrlimit`, so a shape that
wants more fails inside the test rather than pushing the machine into the OOM
killer, and each case deletes its file as it goes. Both precautions were earned:
the probes behind these numbers filled a 16 GB tmpfs, because the tree file
format is O(depth^2) in bytes.

`tree_invariants::check` is called after every mutation in `test_model` as
well. It states what must be true of the tree -- unique ids, parent pointers
agreeing both ways, no cycles, depth within `tree_limits::max_depth`, a
mirror's children all marked, no tab holding children -- so an operation that
corrupts the tree fails in tests written before it existed.

## Measuring the loop without a model

`test_replay` scores model replies that were **already recorded** against the
current gate. No model, no network, milliseconds. It is the answer to a machine
that is never idle: the model's part of the loop is expensive and rarely what
changed, while the gate's rules, the fields handed to the script and the shape
of the evidence are all deterministic code.

```sh
make replay
```

It needs the corpus in `evidence/replies`, which is not in git — see
`evidence/README.md`. Each reply is compared against **the verdict it got when
it was produced**, one by one. Not a rate: the first version compared rates and
agreed 2 of 5 on a capture while disagreeing about *which* two, a truncated
reply failing and a wrong pick passing, one error cancelling the other.

**It cannot measure a prompt change**, since the corpus is fixed replies and a
new prompt would produce different ones. That needs the model, and

```sh
test/live/measure.sh evidence/kisskh-2026-08-03.json kisskh-new 5
```

runs it at `nice 19` with idle IO — renicing the Ollama server too, since that
is where the work happens — so it takes only what is spare. It records every
reply whole into the corpus, which is what makes the measurement after it free.

`HYDRA_PROBE_DEBUG=1` prints what each content-type probe concluded, which is
the fastest way to see whether the budget went to the stream or to the page's
beacons.

**`HYDRA_DUMP_PAYLOAD=<path>` writes exactly what was sent to the model**, and
it is what turns a miss into a finding. The run already prints how many
addresses were annotated, but a count cannot say *which* — and a miss with the
stream absent from the payload measures the probe budget, while a miss with it
present and annotated measures the model. Those are different bugs in different
files. The second site's 0 of 5 was the first kind and was read as the second
for a while; do not repeat that by reasoning from the counts.

**Point `try_extract` at the player mirror, not the watch page.** The measured
site's player fails to initialise when embedded — "Failed to setup player" —
and a capture from the watch page is 60-odd requests of furniture with no stream
in it. The mirror on its own (`https://<player-host>/#<id>`, the address the
watch page's iframe uses) initialises immediately and streams. The screenshots
`try_extract` writes are how you tell the two apart in ten seconds.

**Look at the player in the screenshot before believing anything else.** A
poster image behind the play button means the mirror is alive; **a black
rectangle with only a play triangle means it is not**, and that is the cheapest
triage available — it costs one glance and saves a capture, five model runs and
the write-up of a number that measured nothing. Confirmed the expensive way:
a black-player capture of dramafren's VidHide mirror produced exactly **one**
request to the media host, no segments at all, and a manifest that answered 502
to everything. Everything downstream of that is arithmetic on nothing.

The reason it is worth stating as a rule: **a mirror that has no video still
loads, still runs its ads, and still looks like a player.** These are
ad-revenue pages, and showing you a play button for something that is not there
is not a malfunction from their point of view. So "the page loaded and the
player appeared" is not evidence that there is a video, and neither is a capture
with eighty requests in it.

**Mirrors are not interchangeable, and which ones work is platform-dependent.**
On Linux, dramafren's **Upnshare** and **VidHide** are the ones worth trying;
the others may be Windows-only or simply broken. When one gives a black player,
try the next rather than concluding the site is down — measured the same
afternoon, VidHide gave a dead 502 manifest and Upnshare gave a complete stream
from the same episode.

**Find the mirror's own address rather than clicking blind.** dramafren's mirror
list carries each player's iframe base64-encoded in a `data-em` attribute, so
the direct url is one decode away and can be handed straight to `try_extract`:

```sh
curl -s <watch-page> | python3 -c "
import re,sys,base64
for m in re.finditer(r'data-em=\"([^\"]+)\"\s*data-index=\"(\d)\"[^>]*>\s*(\w+)', sys.stdin.read(), re.S):
    print(m.group(2), m.group(3), re.search(r'SRC=\"([^\"]+)\"', base64.b64decode(m.group(1)).decode(), re.I).group(1))"
```

**Unless the mirror refuses to be loaded on its own**, which the second one
does — it bounces to its vendor's homepage without the embedding page's referer.
For those, pass a CSS selector as the fourth argument and the driver clicks it
before hunting for the player, which is how a user reaches it too:

```sh
DISPLAY=:0 ./test/build-make/try_extract https://site/watch/thing/ 80 /tmp/ev.json \
    'ul.mirror li:nth-child(2) a'
```

`HYDRA_CLICKS` (default 3) sets how many times the player is clicked.

**If a player ignores every click, suspect our own ad blocking before the
driver.** The second mirror loads `fuckadblock.min.js` and will not start while
it sees a blocker; its play button simply stays put, which looks exactly like a
click that missed. `HYDRA_ALLOW_ADS=1` turns the ad list off for one capture and
`HYDRA_ALLOW_POPUPS=1` lets the page open windows. Both are off by default,
because a capture that quietly stopped blocking would be measuring a browser
nobody runs — and when you use them, say so beside the numbers.

`try_extract` writes its own one-node tree beside the output and starts it on
`about:blank`, so each run gets a fresh state directory and the repo's
`sample-tree.txt` is left alone. That is not tidiness: sharing the tree meant a
run restored whatever the last one left open, and a previous page's slow
subresources land in this capture's evidence under this capture's host once the
navigation commits.

Recapture immediately before each run. The CDN tokens are short-lived, so
evidence even an hour old probes as 403, and the run then measures the
un-annotated case while looking like it measured the annotated one — the
harness prints "N addresses answered" so this cannot pass unnoticed.

Raise `HYDRA_MODEL_TIMEOUT_MS` (default 240000) for real evidence: the payload
is far longer than the synthetic one and a 14B on CPU scales with it, so the
default ceiling expires mid-answer. Captured evidence carries live CDN tokens
and analytics ids, so keep it out of the repo and recapture rather than reusing
a stale file — the tokens expire regardless.

## Live drivers

Each builds the real `main_window` with the real factory, policy and filter,
shows it on `$DISPLAY`, and drives it by triggering the actual `QAction`s and
clicking the actual buttons. There is no synthetic input available here (no
`xdotool`), so they trigger actions directly — but everything below that is the
shipping path.

Set `HYDRA_TEST_OUT` to choose where screenshots and captures land; it defaults
to `/tmp/hydra-test-<uid>/`, which `live/live_paths.cpp` creates before `main()`
runs. **Per-uid because the fixed name was not:** on a machine where two
accounts work in this tree, `/tmp/hydra-test` belongs to whichever got there
first, and the second one cannot write in it — which made thirty-three drivers
exit 1 before printing anything, since their setup's failure paths are bare
`return 1`s. `sweep.sh` had already fixed the same shape for its own logs.

**Their browsing profile is not yours.** `live/live_paths.cpp` is linked into
every driver by `test/Makefile` and puts `QStandardPaths` into test mode before
`main()` runs, so application data, cache and settings land under `~/.qttest`
instead of `~/.local/share/<driver>` and `~/.config`. It has to be there rather
than in each `main()` because the factory builds a *named*
`QWebEngineProfile`, which is persistent: without it every run left a cookie
jar, a history database and a disk cache behind — and `try_settings`,
`try_watch` and `try_downloads`, which copy `main()`'s `setApplicationName`,
left them in the profile of the browser you are actually using. Clear the lot
with `rm -rf ~/.qttest`; nothing shipping reads it.

**What exists.** The ones that assert print `N passed, M failed` and return
non-zero on failure, so they can be run like suites; the rest are observational
and report what they saw, which is the honest shape for a driver pointed at a
site nobody controls.

| driver | needs | what it drives |
|---|---|---|
| `try_cookies` | nothing | the cookie filter, first- and third-party, over HTTP and TLS |
| `try_spelling` | an English dictionary (Debian: hunspell-en-us) | a misspelled word typed into the real engine is offered the right one, and none with checking off |
| `try_download_lost` | nothing | a page's download whose connection is lost for good is paused, says why, and goes on to a whole file; paused by hand it stands still |
| `try_messenger_quiet` | nothing | Facebook is not loaded where Messenger was never used, and a sign-in page is let go: a stand-in counts the requests |
| `try_tray` | nothing | closing the window with Hydra staying in the tray: what is saved and put to sleep, what comes back, and the closings that still quit |
| `try_vault` | nothing | a KeePass file made for the run, opened from Tools > Passwords: found, copied, added, deleted, and a page's login filled from it and saved to it |
| `try_beside` | nothing | two pages side by side: the side clicked in is the one in front, links and tabs open there, and closing, fullscreen, the limit and a narrow window each leave what they should |
| `try_sleep` | nothing | a tab put to sleep by the limit comes back at its place on the page, and muted if it was |
| `try_unsent` | nothing | a tab with text typed into it outlives the limit on loaded tabs until the text is sent, and a page that warns of unsaved changes is asked about on close, delete and quit |
| `try_kiosk` | nothing | a kiosk with somebody at it: using the page puts off the return home, its home and the site's settings on entering, new-window links, the pointer, input turned off |
| `try_tab_use` | nothing | a tab playing sound outlives the limit on loaded tabs and shows a speaker, a site's icon is on its rows, a page's Copy button copies and a page by itself does not |
| `try_inspect` | nothing | Inspect on a page's element opens the developer tools on it, one window a tab, gone with the tab |
| `read_command.py` | nothing | `hydra --messages --read` against a stand-in for the running Hydra: what it asks, what it prints when a reading fails part of the way; with `--give-up`, eleven minutes, that it ends a reading that has stopped moving |
| `private_window.py` | Xvfb | a private window leaves nothing: the real program in a home of its own, every file there compared before and after, an ordinary run as the control |
| `try_cookie_restart` | nothing | a login kept from an earlier run is in Hydra's own jar after a restart: two runs of the real engine on one profile |
| `try_consent` | nothing | the consent blocker end to end, and that it follows the visible tab |
| `try_permissions` | nothing | geolocation, camera, microphone, notifications, observed from the page's side |
| `try_filters` | nothing | whether an accepted filter rule actually stops a request, and the cosmetic half |
| `try_adblock_fix` | nothing | a page that will not run with ads blocked, fixed automatically — and a site the user ruled on being left alone |
| `try_subframe` | nothing | whether the media tap sees a player inside a third-party iframe |
| `try_settings_ui` | nothing | the settings window's layout and its site-defaults page |
| `try_keepass` | a running KeePassXC | the §13.1 bridge — see above for the setup |
| `try_flicker` | nothing | what is actually on screen in the moments after a tab opens |

`try_flicker` reports and asserts nothing by default: what the page area holds at
a given millisecond depends on how busy the machine is, and a check on that would
fail for the machine rather than for the code. Two variables give it expectations:

```sh
# force the gap between navigation and first paint, and judge it
HYDRA_FLICKER_SLOW=3000 QT_QPA_PLATFORM=offscreen ./test/build-make/try_flicker
# the same, against a page that states no background of its own
HYDRA_FLICKER_SLOW=3000 HYDRA_FLICKER_PLAIN=1 ... ./test/build-make/try_flicker
```

With `HYDRA_FLICKER_SLOW` the page is served over loopback after a delay, so the
gap is forced rather than hoped for, and the early grabs have a defined answer --
the shell's own background rather than flat white. It prints a tally in that mode
and is judged on it; **the sweep runs it without either variable and it stays
report-only there**, which is why a regression in the opening background is
caught by running the line above and not by a sweep. Set `appearance=dark` in the
drivers' settings to take the dark case, and put it back afterwards: under Qt's
test mode that file is `~/.qttest/config/hydra/hydra.ini`, which every driver
reads.
| `try_downloads`, `try_watch` | network | a real HTTP download and a real torrent side by side in the downloads window |
| `try_capture` | a site url | arming a capture from a page and watching it land in the downloads window |
| `try_cancel` | a site url | cancelling a capture mid-recording |
| `try_tap`, `try_taprow` | a site url | the MSE tap on a real player, and how its row reads in the media dialog |
| `try_mse` | a site url | whether a main-world tap sees the bytes whatever the transport |
| `try_media` | a site url | the media path pointed at a real site, reporting what it sees |
| `try_frame` | a site url | whether a player iframe loads in a *plain* view, with none of our machinery |
| `try_extract` | a site url | a full turn of the extractor loop on evidence from a live page |
| `try_handoff` | nothing | handing an address to another application, proved by that application *fetching* it from a server the test runs — checking `openUrl` returned true would prove almost nothing. **Launches your default browser** on a local page |
| `try_lock` | nothing | a locked tab through the real shell: the pin takes the page that is *showing* rather than the address the node was created with, Back and Forward grey out, navigating opens a sub-tab below instead of moving the tab, and the sub-tab then browses freely. Writes five PNGs to `HYDRA_TEST_OUT` |
| `try_rename` | nothing | renaming through the real properties dialog: the typed name reaches the tree and is marked chosen, the page cannot take it back, Cancel changes nothing, and emptying the field hands the tab back to the page |
| `try_import` | nothing | both importers through the real shell: the menu items build a mirror each from the live profiles, they coexist, and **neither is in the tree file after a save** — the invariant that would otherwise write hundreds of somebody else's tabs into the canonical record |
| `try_autofill` | nothing | the key on the toolbar: that it appears for a page with a login form *whether or not* the fill is allowed, carries the reason, answers a click, and goes down on navigation. Needs no KeePassXC — autofill is HTTPS-only, so a login form over plain http is refused for a reason the shell knows on its own |
| `try_ytdlp` | a site url | yt-dlp resolution driven through the shell's own menus |
| `try_settings` | nothing | the Settings dialog driven through the real window |
| `try_forget` | nothing | clearing browsing data end to end: the settings dialog's **Clear now** button, kiosk's `clear_between_sessions` in a live session, its idle timer -- the clearing moment an unattended screen actually runs on -- and the page-requested-fullscreen path that must clear *nothing*. Measured by whether a local server is still sent a `Cookie:` header |
| `try_files` | nothing | the File System Access prompt: a page asking for a folder, driven through a real click and a real file chooser, answered both ways, and measured by what the page's promise was given. Also what could **not** be reached, and the trace that says why |
| `try_share` | nothing | `getDisplayMedia` through the real shell, cut where the *dialogs* differ rather than where the outcomes do: the shield's prompt and the picker inside it, the picker alone, and an answer from the callback with no dialog anywhere. It fails on every variant for a reason outside this tree -- see `repro_share` below -- and stays because it will pass the day that stops being true |

**`repro_share` is not a driver and is not in the table**, because it links Qt
and nothing of this project: it shows what display capture needs of Qt with no browser
around it, which a driver linking the whole shell cannot do. It once blamed Qt
for this project's own missing setting, and `REPRO_NO_ATTRIBUTE=1` repeats that. It builds against whichever kit `PKG_CONFIG_PATH`
points at, so a distribution's Qt and an official one can be compared without
editing anything, and it takes its rpath from the same query so the binary runs
as it is:

```sh
make -C test repro && xvfb-run -a -s "-screen 0 1280x800x24" \
    ./test/build-make/repro_share
env PKG_CONFIG_PATH=~/Qt/6.12.0/gcc_64/lib/pkgconfig BUILD_DIR=build-qt612 \
    make -C test repro
```

Exit 0 means the page got a stream, 1 an error, 2 that nothing answered and 3
that it could not write its page. It prints the Qt version it is running
against, how many screens and windows the request offered, and what the page
finally saw. `project.md` records what three builds answered, and the control
that has to sit beside them: two failures on a display nobody has shown to be
capturable would say only that Xvfb cannot be shared.

`try_cookies` needs no server of its own and no network — it stands one up in
process and serves the page from `127.0.0.1` and a third-party image from
`127.0.0.2`, which is what makes a stored or refused cookie attributable. It
prints pass/fail and returns non-zero on failure, so it can be run like a suite:

```sh
DISPLAY=:0 ./test/build-make/try_cookies
```

It runs the same three cases twice, over plain HTTP and over TLS, and only the
TLS ones can say anything about the third-party branch: over HTTP the engine
refuses such a cookie whatever our filter says, because `SameSite=None` needs
`Secure` and `Secure` needs TLS. Those HTTP rows are printed as notes rather
than asserted — do not "fix" them by asserting the observed behaviour, which is
indistinguishable from a working filter.

The TLS origin needs `openssl` on PATH; the certificate is generated per run
rather than committed, and the driver sets
`QTWEBENGINE_CHROMIUM_FLAGS=--ignore-certificate-errors` for its own process so
the engine will load a self-signed page. Without `openssl` those cases are
skipped and say so.

`try_permissions` is the same shape for geolocation, camera, microphone and
notifications, and also exits non-zero on failure. Two traps it encodes, both of
which produced a convincing false failure first:

- **A permission answer is remembered per origin, and an origin includes the
  port.** Asking twice on one port means the second answer comes from Chromium's
  memory and never reaches our decider. It uses a fresh port per case.
- **Geolocation cannot be judged from the page here.** With no location provider
  in the build, a *granted* request still ends as `PERMISSION_DENIED` — the same
  code as a refusal. `HYDRA_PERM_DEBUG=1` makes `qtwebengine_view` log what was
  asked and what was answered, which is where that case is checked instead.

`try_forget` is the clearing feature from the button down to the cookie, and
it exits non-zero on failure. It stands up its own loopback origin with two
paths — one that hands out a cookie, one that only reports the `Cookie:` header
it was sent — because the whole point is to measure the browser's claim against
somebody else's record rather than against a `clear_report`. `shell_fixture`
cannot be used here: it serves `file://` pages, which Chromium gives an opaque
origin and no cookie jar at all.

Three things it encodes, and the third is why it exists:

- **It refuses to run unless the profile it is about to empty is under
  `~/.qttest`.** It reads `persistentStoragePath()` and `cachePath()` off the
  factory's own profile — the object that is actually about to be cleared —
  rather than trusting that `live/live_paths.cpp` is still linked in. A driver
  whose job is deleting cookies is one wrong link rule away from deleting the
  ones you use.
- **The modal surfaces are polled for, not guessed at.** Both the settings
  dialog and its confirmation are `exec()`d, so the timer that drives them has
  to be armed before the call that blocks; a single shot fired too early finds
  nothing and leaves the driver stuck in `exec()` with no output, which is a
  shell timeout rather than a result. Both waits retry on a bounded count and
  then close whatever is up.
- **The idle timer is attributed rather than assumed.** All three of kiosk's
  clearing moments call the same function on the same stores, so the idle
  section works to exclude the other two: the cookie is put back only after the
  *entering* clear has been seen to finish -- waited for by its own log line,
  not by a guessed delay -- every reading is taken while kiosk is still up so
  the leaving clear has not happened, and the log slice covering the
  measurement must hold `cleared on idle` and neither of the others. Both
  halves of what the timer does are checked, because a screen that walks home
  and forgets nothing looks right from in front of it: the navigation is
  measured as a request for a path used nowhere else in the run, the forgetting
  as the `Cookie:` header the server stops being sent.
- **The negative is built so that it could fail.** The last section asserts
  that a *page* asking for fullscreen clears nothing, with
  `clear_between_sessions` still switched on in the store — the only difference
  from the section above it is which route reaches the controller. An assertion
  that nothing happened passes just as loudly when the code never ran, so the
  cookie is re-established and seen coming back first, kiosk's own log is
  required to have reported two clears in the previous section before its
  silence here counts for anything, and the fullscreen path is asserted to have
  actually entered kiosk. A guard that was never reached is not a guard that
  held.

`try_files` reaches the File System Access prompt, which had been compiled and
reviewed and never once run -- `showDirectoryPicker()` needs a user gesture and
then opens a file chooser before our question appears. Offline, self-checking,
non-zero on failure. Three things it encodes:

- **A real mouse event grants the gesture.** `runJavaScript` grants none, so the
  driver sends `QMouseEvent`s to the render widget the way `try_extract` clicks
  a player, and the page reports `navigator.userActivation.isActive` from inside
  its handler -- so a click that missed is a failure rather than the same
  silence a broken prompt produces.
- **`AA_DontUseNativeDialogs`, set by the driver.** The engine's chooser is Qt's
  own `QFileDialog` and can be answered from `topLevelWidgets()`; a native one
  is not a `QWidget` and the run would hang in it. Offscreen there is no native
  dialog to get, but a driver that relied on that would break on a real display.
- **The re-entry guard could not be entered, and the driver says so.** Two
  sections try, with the second request parked at the server until a question is
  actually on screen, a control that proves the route, and a timestamped trace.
  Both report INCONCLUSIVE and assert nothing about the guard, because the trace
  shows why: while one of these questions holds the loop, nothing from the page
  reaches the browser -- not a `fetch`, not the effect of an injected click.
  Everything the page sent arrived within milliseconds of the question closing.
  The naive version of the same test is kept as an observation, since it passes
  whether the guard exists or not; and a driver's own sequential code cannot
  even watch for this, because a modal `exec()` opens a loop deeper than the one
  `spin()` is in and nothing in `main()` runs again until the question is
  answered.

`try_subframe` covers the MSE tap when the player is in an iframe — same origin
and cross-origin — which is the shape most watch pages have. Offline and
self-checking. Three things it encodes, each of which produced a wrong answer
first:

- **A control comes before the cases.** Its first phase loads the same player as
  its own document, so a later silence cannot be confused with a fixture that
  never played anything. That is not hypothetical: the fixture *was* wrong the
  first time.
- **The hook only reports past 256 KiB of appends.** A smaller fixture looks
  idle while working perfectly.
- **It waits for a report, not for a number of seconds.** The relay cannot
  deliver until its QWebChannel connects, and on a page with an iframe that took
  longer than the fixed window this driver used to allow — which read as "the
  channel never connects" and produced a confident, wrong diagnosis that reached
  a commit. Any new phase here should use the same wait.

`try_consent` drives the cookie-consent blocker against fixture banners — a
reject-offering one, an accept-only one, a decoy that is not a consent banner,
and one that locks scrolling — plus the policy side and the option turned off.
Offline, self-checking, non-zero on failure. Fixtures rather than a live CMP on
purpose: a test pinned to one vendor's markup measures that vendor and expires
with it.

It also covers the discovery half — a banner in a language the built-in patterns
do not know, recorded rather than silently skipped, turned into a generic rule
flagged for the shipped defaults, accepted **through the dialog** by clicking it,
and then applied to the same banner on the next load.

It removes `consent-rules.json` from the output directory at startup, and that
is not tidiness: the shell loads rules from there, so a file left by the previous
run means the next one begins already knowing what it was supposed to learn.

Note that it starts its policy phase from cookies **blocked**. An earlier
version did not, so the relaxation had nothing to do and the check passed while
testing nothing.

`try_settings_ui` drives the settings window offscreen — the category list and
page stack, every per-site feature having a control, the kiosk round trip, filter
removal, and the learned-rule list with its import judgement. It needs no display
server and no network, so it runs like an offline suite despite living here.

Lessons that cost time, so they are written down:

- **`import -window root` returns black once the screen blanks**, and hangs
  while a modal dialog holds an X grab. Capture with `QWidget::grab()`
  in-process instead; it is immune to both. Use `import` only to prove
  something is genuinely on screen.
- **A tab switch and its screenshot must not share a timer tick** — the capture
  runs before the repaint and you photograph the previous page.
- **Screen recording finds what screenshots cannot.** The first-load window
  flicker was invisible to stills at ~1.5 s per capture; `ffmpeg -f x11grab` at
  30 fps showed the window vanishing for ~12 frames.
- Some drivers modify `sample-tree.txt`, because opening a tab legitimately
  updates it. `git checkout -- sample-tree.txt` afterwards.
- **A click at the middle of the viewport misses the player.** The video is
  usually an iframe below the fold, so the centre of the *view* lands on its
  top edge or on the page behind it. `try_extract` runs `scrollIntoView` on the
  iframe first and clicks the centre of the rect it reports back; before that
  it looked exactly like a site that requests nothing until you press play.
- **Screenshot before concluding "nothing happened".** A player that failed to
  initialise and a player nobody clicked produce the same empty request log.
  One screenshot said "Failed to setup player" and saved the guessing.
