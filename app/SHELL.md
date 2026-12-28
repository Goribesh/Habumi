# Shell: Habumi.exe

> **Current status:** the prepared 0.2.4 candidate fixes orphaned processes
> and inherited handles. This document also preserves earlier investigations
> and timeout values; use [KNOWN-ISSUES.md](../KNOWN-ISSUES.md) and
> [RELEASE-NOTES.md](../RELEASE-NOTES.md) for the current limits. APK drag and
> drop is already available; rotating the host window's shape remains pending.

The Win32 supervisor that launches QEMU with Android inside, displays its progress, and shuts it down cleanly however you ask -- from a button, from a window, or from Windows itself.

Sources live in `app/shell/`, compiled into `runtime/bin/Habumi.exe` by `app/scripts/build-shell.sh`.

## What It Is and What It Is Not

It is a supervisor, not a UI frontend: it launches QEMU, monitors it with a state machine (`vm.c`), and shows what is happening in its own window (`window.c`) -- boot phases with their timings, hardware buttons that Android lacks, and the log (`log.c`) where the three sources that matter end up: the shell's decisions, QEMU's stderr, and the guest serial console.

**It does not touch the Android window.** That window is `-display winq` (`qemu/ui-winq/`, see `qemu/HOST-WINDOW.md`): a separate Win32 window where the guest draws and where touch and keyboard input arrive. The shell does not know its contents, only the lifecycle of the process that owns it -- plus a named event (`HabumiShell.close`) that the window signals when the user closes it.

**It is not an installer.** You ship a folder (`runtime/bin/`): the executable, the QEMU DLLs, `adb.exe` alongside them, and `config.txt`. No package, no registry entries, no shortcuts created automatically.

**Audio is present.** The guest kernel now has `virtio-snd` built in, so `/dev/snd` exists and the HAL opens both output **and** input; `audio=on` is the default. What is missing is not audio support itself, but something making sound: see the audio section below, and the limitation on external storage failing to mount.

## How to Build and Test

Toolchain: `clang -std=c11 -Wall -Werror`, always inside MSYS2 CLANGARM64 -- in this subsystem the compiler is clang, not gcc -- and always with absolute quoted paths, because that shell starts in its own home directory rather than the project root.

```bash
# build runtime/bin/Habumi.exe
MSYSTEM=CLANGARM64 /c/msys64/usr/bin/bash.exe -lc "bash <radice>/app/scripts/build-shell.sh"

# VM-free tests: log, config, vm, dpi, adb, apk, file, drop, archive,
# clipboard-framing, variants, data
MSYSTEM=CLANGARM64 /c/msys64/usr/bin/bash.exe -lc "bash <radice>/app/scripts/test-shell.sh"
```

Expected output of the second line (**556** tests total):
```
test-registro: 30 su 30 passati
test-config: 60 su 60 passati
test-vm: 77 su 77 passati
test-dpi: 30 su 30 passati
test-adb: 33 su 33 passati
test-apk: 16 su 16 passati
test-file: tabella ANSI di questa macchina = 1252
test-file: 22 su 22 passati
test-rilascio: percorsi 2000 file in 0.5 ms
test-rilascio: 72 su 72 passati
test-archivio: 36 su 36 passati
test-appunti-trama: 50 su 50 passati
test-varianti: 95 su 95 passati
test-dati: 35 su 35 passati
```

The total at the top is the **sum of those numbers**, not a standalone number: twice in two days
a total was written here that no longer matched (first 186, then 286 against 291 actual). Anyone
updating a suite must also update the sum, or remove it.

**It happened a FIFTH time.** This block stayed stuck at 399 even after
the `mt-` (key mapping) and `sv-` (variant selector) plans changed almost
every number listed -- `test-vm` from 55 to 77, `test-config` from 55 to 60, and two brand-new
suites, `test-varianti` and `test-dati` -- without anyone going back to re-sum them. Fixed
by recounting with the same command instead of in our head: **556**.

**The dependencies declared in `test-shell.sh` are the EXECUTABLE documentation of the module boundaries.**
Each test links only the modules its target module is allowed to use: if `drop.c` started
calling `vm_stato()`, its test **would fail to compile**. That is how "`drop.c` does not depend
on `vm.c`" stays true instead of merely sitting in a comment.

Two lines are not counts and must not be read as such. `test-file` **prints the
ANSI code page** because its accented-filename tests assume 1252: on a machine
with a different code page, that number explains a failure that would otherwise look like a code
bug. `test-rilascio` **prints the elapsed time** to walk two thousand files instead of
asserting a threshold, because a test that asserts timing flakes on someone else's machine.

The `test-adb` and `test-apk` counts shifted without losing anything:
thirteen cases moved from one to the other along with the function
`apk_ultima_riga`, which became `adb_ultima_riga`. The sum was 40 before and remains 40 after. And the
`53` written here earlier for `test-vm` was **already out of sync**: there were 55.

**It happened a third time**, found while adding `test-appunti-trama`:
`test-dpi: 22` was written here while the suite actually prints **30**, so the total `327` only matched
a line nobody had re-read after running it. Both fixed: 30 for `test-dpi`,
and **385** for the sum. **And a FOURTH time the same day**, when adding the
`porta_appunti` key: `test-config` went from 41 to 55 tests and the sum from 385 to **399**,
while the headline still said 385. The lesson is always the same, now with
four occurrences: copy these numbers from a real run; do not update them in your head by adding your own contribution.

None of these tests launch QEMU: each run would cost two minutes. The real lifecycle (`vm_apri`/`vm_passo`/`vm_avvia_spegnimento`) is verified by starting `runtime/bin/Habumi.exe` from the project root and inspecting both the window and `guest/logs/serial.log`.

Two VM-free modes to inspect configuration without paying for a boot:
```
runtime\bin\Habumi.exe --config       (* prints defaults, resolved config, and what was ignored *)
runtime\bin\Habumi.exe --argomenti    (* prints the command line it would pass to QEMU, and exits *)
```

## Configuration Keys

`runtime/bin/config.txt`. It is not required to boot: missing keys fall back to defaults, and an unparseable value stops nothing -- it is ignored and the reason is written to the log (`config_carica` in `app/shell/config.c`, never a generic "invalid value" line).

| key | default | range | notes |
|---|---|---|---|
| `vcpu` | 6 | 1..64 | |
| `memoria` | 6144 | 1024..65536 (MB) | |
| `larghezza` | 1280 | 320..8192 (px) | |
| `altezza` | 800 | 320..8192 (px) | |
| `gl` | wgl | wgl / angle | wgl gives ES 3.1 via D3D12, angle falls back to ES 2.0 |
| `riprove` | 3 | 1..10 | attempts before declaring the kernel hung |
| `porta_adb` | 15555 | 1024..65535, **never 5554..5585** | see below |
| `audio` | **on** | on / off | output and input via virtio-snd; see the audio section |
| `scala_guest` | no (shipped: si) | si / no | multiplies guest resolution by display scale. **Measured cost**: see below |
| `hz` | 0 | 0 (automatic) or 24..240 | refresh rate advertised to the guest via `WINQ_HZ`; shipped at 120. See below |
| `densita` | 0 | 0 (untouched) or 120..640 | `wm density <value>` applied once as soon as Android is ready; shipped at 426. See below |

**Why not 5554-5585 for `porta_adb`.** adb scans that range in pairs (console on the even port, adb protocol on the odd port) to auto-discover emulators. With forwarding inside that range, adb mistakes our port for an emulator, invents an `emulator-5554` entry, attempts the console handshake on that port, finds nothing, and leaves BOTH that invented entry and our real one OFFLINE -- even though adbd is running normally inside the guest. The failure is intermittent because it depends on timing: it worked for hours and then stopped with nothing changed on the guest side. `config_carica` rejects a `porta_adb` in that range and logs the reason instead of accepting it silently.

**Why `audio=on` by default.** Previously it was off for a good reason: the kernel had `CONFIG_SND=m` with no modules installed, so `/dev/snd` did not exist and enabling the key would have exposed a device nobody opened. Now all four symbols (`SOUND`, `SND`, `SND_PCM`, `SND_VIRTIO`) are built in, the device nodes exist, and the HAL opens both directions: the key became a real feature. A silent emulator surprises anyone opening a video, so the default is on; turning it off removes both `-audiodev` and the device.

**Why `scala_guest=si` is the shipped default, and what it actually costs.** With `no`, the guest renders at the configured resolution and the window receives the screen's real pixels: two scalings in sequence drop to one, gaining sharpness at zero cost. With `si`, the resolution requested from the guest is multiplied by the display scale, and on this machine (200%) the guest becomes **2560x1600** -- **four times** the pixels of 1280x800. The cost is no longer unknown; it is **measured**: at 2560x1600@60, median GPU time rises from 4 to 7 ms, total frame time from 13 to 24 ms, janky frames from 1.14% to 8.47% (legacy: 14.86% to 52.54%), SurfaceFlinger CPU from 570 to 980 ms, and GPU-missed frames from 89 to 458. Any scale-up that would push a side past 8192 is rejected **as a whole**, with the reason logged: clamping only one side would distort the guest's aspect ratio.

**Why `hz` and `densita` exist, and why they ship at 120 and 426.** Raising resolution with `scala_guest` has two side effects that these two keys fix. The first is refresh rate: at 2560x1600@120, janky frames climb further, from 8.47% to 34.40% (legacy: 52.54% to 94.80%), because the frame budget drops from 16.7 to 8.3 ms while median GPU time alone is already 9 ms. **60 would be defensible** -- it divides both 60 and 120 evenly, staying stutter-free in either state of the panel's variable refresh -- but **120 is a deliberate choice made knowing those numbers**, not an oversight. The second is density: `wm density` comes from the EDID that QEMU generates from the geometry, and at 2560x1600 with the density of a 1280x800 display (213), the UI becomes tiny -- measured, the feed column occupied one third of the screen. `densita=426` (213 doubled along with the resolution) fixes this, applied once by `main.c` (`VM_PRONTO` branch) via `wm density`, which writes to `/data` and therefore persists until `data.img` changes -- verified by rebooting the VM.

## The Five Exit Paths

All measured on this machine, each with the final serial line confirming it.

| path | how it exits | measured outcome | final serial line |
|---|---|---|---|
| close the shell window | `WM_CLOSE` on `HabumiShell` | clean Android shutdown, then QEMU exits on its own | `reboot: Power down` |
| close the Android window, shell active | `WM_CLOSE` on `winq`, relayed to the shell via named event | QEMU exits on its own in **4485 ms** | `reboot: Power down` |
| shell dies | two opposite cases (see below) | see below | see below |
| Windows shuts down | `WM_QUERYENDSESSION` sent to the shell window | see below | see below |
| **Android power menu** | `KEY_POWER` held down, delivered through the `winq` window | Android shuts itself down, QEMU exits, `data.img` remounts **without ext4 recovery** | `reboot: Power down` |

### The Fifth Path: the Power Key, the Only One That Bypasses adb

**When it is needed.** The first four paths all end up, sooner or later, inside `adb_spegni` --
that is, `adb shell reboot -p`. If `adbd` does not respond, that chain never starts: the shell
signals, nobody picks up, and after 30 s the watchdog armed by `winq` performs a **hard** exit. With
`data.img` mounted `cache=writeback`, a hard exit is equivalent to pulling the plug, which
is precisely what the `WM_CLOSE` path exists to avoid.

This case is not theoretical; it actually happened: turning off Developer Options in the
guest -- something a user does to run an app with integrity checks -- also turns off
`adbd`, and turning them back on **is not enough**, because adbd restarts in USB mode
whereas this channel is TCP over forwarded port 5555. There is no recovery from outside:
adbd needs to be restarted, which would require adb itself.

**How it works.** Post a key event to the Android window, which translates it into a
virtio-keyboard event like any other:

```
atset1 scancode 0x5e with the EXTENDED bit (lParam bit 24) = 0xe05e = POWER
PostMessage(hwnd_winq, WM_KEYDOWN, 0x5F, 0x015E0001)
  ... hold ~1.5 s, or Android treats it as a short press and only turns off the screen ...
PostMessage(hwnd_winq, WM_KEYUP,   0x5F, 0xD15E0001)
```

The HWND is found via `EnumWindows` on class `winq`, **not** `FindWindowA` (see
"Pitfalls"). It is **posted**, not sent, for the same reason as
`WINQ_MSG_DIMENSIONA`: a cross-process `SendMessage` would block the caller
until the window thread services it.

**What happens, measured:** the Android power menu appears.
Tapping "Power off" ("Spegni"), Android closes its own partitions -- which is **cleaner than
`reboot -p`**, because it runs the full framework shutdown sequence instead
of an external command. Verified on the next boot: `reboot: Power down`
in the serial log, and no ext4 error or journal-recovery lines when remounting
`data.img`.

**What this path is NOT.** It is not a product feature and it is not automatic: it opens a
menu, and someone has to tap "Power off". It is a service escape hatch for when adb is
unavailable. The key goes through the existing `atset1` table: nothing was added
to the codebase for it, and in fact it was discovered out of necessity rather than designed.

**Closing the shell window.** `fin_wndproc` intercepts `WM_CLOSE` instead of letting it reach `DefWindowProc`: it posts `WM_APP+1` back to `main.c`, which calls `vm_avvia_spegnimento()` if Android is ready or booting. `adb_spegni` runs `reboot -p`, Android shuts down, QEMU exits on its own, and the shell destroys its window only then (`VM_USCITO`). If QEMU has already exited (`VM_MORTA`) or boot failed (`VM_FALLITA`), it closes without waiting for adb: there is nothing left to shut down.

**Closing the Android window with the shell active.** The `winq` window no longer closes QEMU directly (`qmp_quit`): it signals the named event `HabumiShell.close` and ARMS its own 30 s deadline in case the shell does not respond. The shell sees it on the next tick of its timer (every 500 ms) and takes the same clean shutdown path. Measured: **4485 ms** from `WM_CLOSE` to QEMU exit, final line `reboot: Power down`.

**Shell dies, two opposite cases.**
- *Killed AFTER the close was signaled* (user closes the Android window, shell dies before finishing shutdown): the event has already been read, but the shell is gone and cannot finish `adb_spegni`/wait on QEMU. The 30 s deadline armed by `winq` itself fires: the watchdog inside QEMU exits on its own. Measured: **31.24 s** from `WM_CLOSE`, no zombie process.
- *Killed BEFORE the user closes* the Android window: the named event dies with the shell process (nobody else holds an open handle to it). When the user later closes the window, `winq_segnala_chiusura` tries to open a nonexistent event, fails, and falls back to the old behavior -- direct `qmp_quit`. Measured: HARD exit in **1.15 s**. No worse than before the shell existed, but unprotected: see "Stated Limitations".

*For comparison, without the shell* (`guest/scripts/start-android.ps1`, which calls `qmp_quit` directly on `WM_CLOSE`, as before): hard exit in **1.51 s**. That is the path the legacy launcher always exercises, which is why it stays in the repository (see the note at the top of the file).

**Windows shuts down.** Its own section, because it is the most recently added path and the trickiest to test: see below.

### Windows Shuts Down: How It Was Verified, and What Was NOT Tested

We did not actually shut down Windows: that would have terminated the session of whoever ran this work along with everything running on it. Instead, we manually sent the message Windows sends when it begins shutting down -- `WM_QUERYENDSESSION` (0x0011) -- to the shell window, located via `EnumWindows` (not `FindWindowA`: see "Pitfalls"), using `SendMessage`.

`fin_wndproc` handles `WM_QUERYENDSESSION` identically to a user-initiated `WM_CLOSE`: it posts `WM_APP+1` and returns `TRUE`. Refusing (returning `FALSE`) would block the computer from shutting down, which nobody wants because an emulator was left open. `WM_ENDSESSION` (the follow-up message when Windows has actually committed to proceeding) only writes a line to the log: by that point there is no time left to wait for a clean shutdown.

Literal verification output:

```
finestra del guscio trovata: hwnd=1311816
invio WM_QUERYENDSESSION
risposta a WM_QUERYENDSESSION: 1 (atteso: 1/TRUE)
riga 'reboot: Power down' trovata dopo 4067,59 ms dall'invio
nessun processo Habumi/habumi-qemu vivo dopo 4086,08 ms dall'invio
```

The window replied `TRUE` (did not refuse shutdown), triggered the same clean shutdown as the other exit paths, and both the final serial line and the exit of both processes arrived around **4.07 s** after the message -- consistent with the 4485 ms measured in that check for the same internal path (`vm_avvia_spegnimento` -> `adb_spegni` -> `reboot -p`), which `WM_QUERYENDSESSION` simply triggers via the same `WM_APP+1` as `WM_CLOSE`.

**What this verification does NOT cover, stated rather than hidden.** Manually sending `WM_QUERYENDSESSION` really does exercise the handler logic -- returning `TRUE`, triggering clean shutdown, and `WM_ENDSESSION` logging its line if it arrived -- but it does NOT reproduce the real-time deadline of an actual Windows shutdown. When Windows genuinely shuts down the computer, it gives applications only a few seconds between `WM_QUERYENDSESSION` and forced process termination (the exact value is not reliably documented and varies with Windows version and group policy). The clean shutdown measured in this session takes **about 4 seconds** (4067-4086 ms), consistent with the 4485 ms from that check. It barely fits, and not always: if Windows grants less than what was measured here -- and the margin is tight, not generous -- the processes will be killed midway through Android shutdown, with the same practical outcome as "shell dies AFTER the signal" described above (no zombies, but no guarantee that `reboot -p` cleanly flushed the data partition). That margin was not and could not be measured in this session without genuinely shutting down the machine, which was explicitly forbidden: it would terminate the operator's session.

## Which Rotation Mechanism Was Needed

**Swapping dimensions is not enough.** The named pipe (`\\.\pipe\HabumiShell.commands`, `pipe.c`) sends `winq` the swapped resolution (`larghezza`/`altezza` inverted), and `winq` genuinely applies it to the virtio-gpu device (`dpy_set_ui_info` accepts it, the device raises `VIRTIO_GPU_EVENT_DISPLAY` to the guest). Measured: after the command, `wm size`, `mRotation`, orientation (`dumpsys | grep -E "land|port"`), and a screencap remain EXACTLY as before, not merely "sideways" -- the guest did not reconfigure itself at all in response to the event.

**`user_rotation` via adb was also needed.** The fallback that actually rotates the screen: `adb shell settings put system accelerometer_rotation 0` (otherwise Android reverts to its own choice) followed by `adb shell settings put system user_rotation <0 or 1>`. The direction is decided by reading the very key about to be written and inverting it -- not from `wm size`, which never changes in this QEMU and would therefore always pick the same direction and never rotate back (measured: with that logic, two consecutive presses produced `user_rotation=1` both times).

Measured after the fix: `user_rotation` toggles **0 -> 1 -> 0 -> 1 -> 0** on consecutive presses of the "rotate" button, and a screencap after each change confirms the correct orientation (portrait/landscape, not just the number in settings).

### One Rotation Killed system_server, Once

**Observed by the user, captured, NOT reproduced.** On the first rotation after
a boot, the boot animation reappeared; subsequent rotations worked
fine. It was not QEMU: the log shows only one `tentativo 1 di 3` and guest
uptime **does not reset to zero**. Android userspace restarted.

The exact moment, 840 ms after the resolution change:

```
[1604281 ms] rotazione: verso il verticale, framebuffer chiesto 1600x2560
[1604281 ms] winq: risoluzione del guest -> 1600x2560 a 120 Hz
[1605125 ms] binder_alloc: 434: binder_alloc_buf, no vma
[1605125 ms] binder: cannot allocate buffer: vma cleared, target dead or dying
[1605125 ms] init: starting service 'bootanim'
```

and the real cause, from the logcat `crash` buffer:

```
FATAL EXCEPTION IN SYSTEM PROCESS: android.display
java.lang.RuntimeException: Unknown error
    at android.os.BinderProxy.transactNative(Native Method)
    at android.hardware.display.IDisplayManagerCallback$Stub$Proxy.onDisplayEvent
    at DisplayManagerService$CallbackRecord.notifyDisplayEventAsync
    at DisplayManagerService.deliverDisplayEvent
```

`system_server` delivers the display-changed event to a registered client, the
binder transaction fails, and on the system process's `android.display` thread
that is **fatal**. The kernel lines come AFTER: when
SurfaceFlinger tries to talk to it, `system_server`'s binder mapping is already
gone because it is dying. Everything else -- systemui, media, our clipboard app
-- dies with `DeadSystemException`, which is a consequence, not the cause.

**Reproduction attempts, all failed:**

| test | outcome |
|---|---|
| `wm size 1600x2560` via adb on a fresh boot | survives: LOGICAL resizing is not enough; a real mode change is needed |
| "rotate" button driven via `PostMessage(WM_COMMAND, ID_RUOTA)` after a `wm size` cycle | survives |
| same button as the FIRST action after a fresh boot | survives |
| rotating back to landscape | survives, `user_rotation` 1 -> 0 |
| button pressed **by hand by the user** on a fresh boot | survives: so "first press after boot" is NOT the trigger |
| seven apps opened before rotating, display clients raised from **6 to 13** | survives: client count does not explain it either |

Six rotations across three boots and two different configurations, zero crashes. The original
case additionally had **26 minutes of uptime**, and it was not possible to
reduce it to a smaller condition than that. The suspect remains an
`IDisplayManagerCallback` client ending up in a bad state -- not rotation itself, which
is just the first event that tries to reach it -- but **that is a suspicion, not a
diagnosis**: none of the tests above confirm it.
The button can be pressed programmatically without hands like this:

```powershell
Add-Type -Namespace W -Name N -MemberDefinition '[DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);'
[W.N]::PostMessage((Get-Process -Name Habumi).MainWindowHandle, 0x0111, [IntPtr]1007, [IntPtr]0)
```

**Open point**: why the guest ignores `VIRTIO_GPU_EVENT_DISPLAY` has not been investigated. The host-side device does its part (verified by reading `hw/display/virtio-gpu-base.c` in the local QEMU tree), but this image and kernel do not react to the advertised change in any measurable way. It remains an adb workaround, not a root-cause fix.

**The "rotate" button always requested portrait, and the bug was invisible to anyone watching the video. FIXED.** The `ID_RUOTA` handler derived its target from `adb_risoluzione_guest` (i.e., `wm size`), which NEVER changes in this QEMU, and sent it SWAPPED: `tubo_risoluzione(h, w)`. So every press requested the exact same thing. MEASURED in the product log before the fix -- four presses, four times `1600x2560`, while the direction in the log line alternated properly:

```
rotazione: verso il verticale   (framebuffer 2560x1600 -> 1600x2560)
rotazione: verso il orizzontale (framebuffer 2560x1600 -> 1600x2560)   <- chiede il verticale!
```

Symptom for an observer: **the screen still appears to rotate**, because `user_rotation` (the other half of the mechanism) actually toggles -- but the framebuffer stayed portrait forever, and when Android returned to landscape the content was scaled inside letterbox bars. That is why the bug had been described as "does nothing from the second press onward", which was false: it does something, and it is the wrong thing.

The target is now derived from the **direction** rather than by swapping (`dpi_ruota` in `dpi.c`, unit-tested even on the case that distinguishes the two logics: a starting geometry that is ALREADY portrait must produce the same target). MEASURED on the product after the fix: `1600x2560 -> 2560x1600 -> 1600x2560 -> 2560x1600`, and QEMU's `winq: risoluzione del guest ->` lines show the received alternation. On the fourth press Android is in landscape (`user_rotation=0`, `mBounds 2560x1600`, `land`) and the last requested framebuffer is `2560x1600`: **they match**, which never happened before.

**Still open, and the next piece:** the Android window is fixed at `1280x800` pixels (`winq_create_window(1280, 800)` in `qemu/ui-winq/winq-window.c`), so a portrait framebuffer still gets squashed into a landscape client area. Rotation is correct in the guest and in the framebuffer, not in the shape of the window.

Historical note: the `1280x800 -> 800x1280 -> 1280x800` cycle used earlier to verify DPI geometry was achieved by writing DIRECTLY to the command pipe, not via the button -- that verification remains valid, but it went through a different path than the user's, which is why this bug survived two revisions.

## Dragging an APK onto the Window

Drop an `.apk` onto the shell window, confirm, and it is installed into Android.

| detail | how it works, and why |
|---|---|
| what it accepts | **only** files ending in `.apk`, case-insensitive. Any other file logs a line and shows **no dialog**: copying files into the guest is a separate feature, not a user error |
| confirmation | `MB_OKCANCEL` with **Cancel** as default (`MB_DEFBUTTON2`): an accidental `Enter` must not install anything |
| how many files | up to `RIL_MAX_VOCI` (16) per drop. Beyond that, the drop is rejected **as a whole**, instead of installing some and staying silent about the rest. (It was named `APK_MAX_FILE`: the limit belongs to drops in general, not APKs) |
| how it installs | `adb install -r`, reinstalling and **keeping data**: what you need when rebuilding the same app twenty times |
| where it runs | on a **thread**, not in `wndproc`: `adb install` takes seconds, and inside `wndproc` it would freeze the log panel too -- the very thing meant to report progress |
| concurrency | **one** at a time, using `InterlockedCompareExchange` rather than a `bool`: between "if free" and "take it" there is room for a second drop. Two parallel `adb install` runs against the same device do not produce a clear error; they produce a confusing one |
| what it reads | the **last non-empty line** from adb, i.e., `Success` or `Failure [...]`. It checks stdout rather than the exit code, because adb exits 0 even when it fails |

**What is tested and what is not.** Tested: the three pure decisions (29 tests in `test-apk.c`); that the
window accepts files (`WS_EX_ACCEPTFILES` read externally from the real window: `exstyle=0x110`);
and that the built command actually works -- `adb install -r "<path>"` on an APK pulled from the
guest replied `Performing Streamed Install` / `Success`, and `adb_ultima_riga` (then
`apk_ultima_riga`) on that output returns
exactly `Success`.

**Not tested: the gesture itself.** A synthetic `WM_DROPFILES` from another process is not safely
doable -- `HDROP` is a handle valid only in the creating process's address space,
just like the `RECT` in `WM_DPICHANGED` (see below). A real mouse drag is required.
Every piece of the path is verified except that gesture.

## The Evidence Archive

Two shell files start clean on every launch, and for two good reasons: the serial log
(`guest/logs/serial.log`, deleted in `vm_apri`) because an old log would let us count
lines from a previous boot and declare a hung kernel healthy; and the shell log
(`guest/logs/shell.log`, opened with `"w"`) because an accumulating log makes
you mistake a message from the previous boot for a new one.

**Together they made investigating a rare failure impossible.** `system_server` died
during an install: the kernel line naming the right pid existed, and it was lost
on the next reboot. Only the lines copied by hand before rebooting survived
from that crash.

Now `archive.c` **moves** the previous file instead of destroying it:

```
guest/logs/archive/serial-20260804-151016.log
guest/logs/archive/shell-20260804-151015.log
```

| detail | how it works, and why |
|---|---|
| how many are kept | `ARCH_QUANTI` = 10 for each of the two. The defect that required this module appeared **three times in four days**: ten boots cover the window in which the next occurrence is reasonably expected |
| naming | `YYYYMMDD-hhmmss` (`AAAAMMGG-hhmmss` format) with leading zeros, because **alphabetical** order must match chronological order: pruning deletes the first entries, and without leading zeros "9" would sort after "10" and delete the wrong file |
| two boots in the same second | the second gets a `-2` suffix. The shell retries booting up to three times when the kernel hangs, and `MOVEFILE_REPLACE_EXISTING` would destroy the very evidence we are preserving |
| if archiving fails | the active file is **deleted anyway**, and boot continues. A file surviving across boots is the "`boot_completed` from two hours ago" trap: losing evidence is less harmful than reading stale data thinking it is fresh |
| to roll back | setting `ARCH_QUANTI` to 0 restores the old behavior (delete, no archive) without removing the code |
| where the outcome is NOT logged | inside `registro_apri`, because the log is not open yet and cannot complain about itself. For the serial log, however, the line is logged |

**Verified on the product, not inferred:** launched twice, both files from the previous run are
in the archives with **identical MD5** to the originals (`13be7401…` for serial, `21aa4d61…` for
the shell log) -- moved, not recreated empty -- and the active files started clean. Pruning to ten is
unit-tested with expected filenames, not on the product: that would require eleven boots.

## Dragging a File or Folder onto the Window

Drop any file onto the shell window, confirm, and it lands in
`/sdcard/Download` inside Android. Until 03/08 that gesture produced a log line and
nothing else: only `.apk` files were handled.

| detail | how it works, and why |
|---|---|
| destination | `/sdcard/Download`, **fixed**. It is the folder apps open first; no `config.txt` key until needed |
| folders | **accepted**, recursively. The dialog states how many files and how many bytes, because to say that they must be counted first -- and counting happens before the dialog, inside `wndproc` |
| how many items | up to `RIL_MAX_VOCI` (16) per drop, and up to `RIL_MAX_ALBERO` (2000) files inside folders. Beyond that, the drop is rejected **as a whole** |
| mixed drop (APK + file) | **one single dialog** stating both actions, then `install` first and `push` second. An app installed without its data is an understandable state; data without the app is not |
| replacement | the previous file **is removed**, and the dialog says so in those words -- not "replaced", because a *failed* replacement leaves neither the new nor the old file (measured, see pitfalls). Checking collisions beforehand would cost an `adb` call on the UI path, blocking the window until its timeout |
| uncountable folders | if a tree is deeper than 32 levels, or a subfolder cannot be read, the drop is rejected **as a whole** instead of copying part of it: `adb push` recurses on its own and does **not** know our limits, so it would copy more than the dialog stated and on a low count the timeout would be too short |
| non-ANSI names | the item is **skipped**, with a log line stating *which* item index rather than its name -- printing the name would mean converting it, doing the very conversion we are refusing. Accented names pass (code page 1252) |
| concurrency | **one** at a time, with a **single** `Interlocked` lock shared between install and push: two parallel adb runs on the same device do not produce a clear error, they produce a confusing one |
| if Android is not ready | rejected **before** launching any adb, telling the user to wait for the "ready" phase. Before this, dropping during boot produced `device not found` |
| timeout | scaled to the workload: **20 s + bytes / 10 MB/s + 40 ms per file**, and the log records how many seconds were granted |
| MediaStore | **no command**. A copied file appears on its own within 4 s, because `/sdcard` is mounted by MediaProvider via FUSE |

### The Timeout, and Why It Is Not the Better One

The right design would be an **inactivity** timeout, which distinguishes "slow" from
"stuck". It is not implementable, and that is measured: **adb does not print progress to a redirected
pipe**. With 600 MB transferring, `stdout` and `stderr` stayed at zero bytes for
seven seconds and then received 127 bytes at the end; and `adb help` offers `-q` to
**suppress** progress, with no flag to require it. The signal does not exist.

So time is scaled to the work, and both terms come from measurements:

| term | measurement behind it |
|---|---|
| `bytes / 10 MB/s` | 115 MB/s on 200 MB warm cache, 84 on 600 MB, 57 cold, **27.9 on 1.2 GB through the product**. Throughput degrades as file size grows, so the floor sits 2.8x below the **worst** case, not the average |
| `40 ms per file` | 500 small files cost 3.44 s, i.e., ~6.9 ms each, while their bytes alone account for 4 ms. With bytes only, a folder at the cap would get only the 20 s base against the ~14 it needs: it worked here and would break on the first slower machine |

Numbers and protocol are in `app/misure/pf-misure-preliminari.md`.

### What Is Tested on the Live Product, and with What Numbers

All done with the user's hand:

| test | outcome |
|---|---|
| one file, and **Cancel** | `rilascio: annullato`, nothing copied |
| one file, and OK | `1 file pushed (44 bytes)`, "20 s granted" |
| one folder with 5 files across two levels | `5 files pushed (1575 bytes)`, and inside the guest all of them exist, subfolder included |
| a Cyrillic filename | `la voce 1 ha un nome che questo canale non trasporta, salto`, and **no dialog** |
| APK **plus** a file, together | a single dialog, then `Success` from install **before** the copy |
| **1.2 GB** | "140 s granted", `1 file pushed. 27.9 MB/s (1258291200 bytes in 43.004s)`, and **identical MD5** between host and guest (`d85e2deb…`). 43 seconds versus the previous 20 s timeout: proof that the scaled timeout is necessary |
| **dialog text, read on screen** | a folder of **exactly 1024 bytes** showed "2 file (**1,0 KB**)", not "1024 byte": the unit boundary holds in the product and not only in `test-rilascio`. And the notice shown is the new one (the previous file **is removed**), not the old promise of replacement |

### Pitfalls of This Feature

**The center of the window is not a drop target.** The log panel covers
almost the entire client area, and a child control does not have its own drop target: anyone trying to
drive a drag from a script must pick a point on the margins. You get this wrong once
and it looks like the product refuses files.

**A failed replacement leaves neither the new nor the old file.** Measured: a file had
been copied (44 bytes, verified), the second attempt failed with `remote couldn't
create file`, and in the guest there was **nothing left**. The dialog promises that files with the
same name will be replaced; if replacement fails, the previous file is lost
anyway. This cannot be worked around on our side: adb opens the remote file before knowing whether
it will succeed.

**The adb channel can drop while the VM is alive.** If `system_server` dies -- a known
open defect -- Android recovers but the adb connection stays closed, and the
`vm_stato() == VM_PRONTO` guard **does not notice**, because that is the VM state, not
the channel state. For that reason the drop thread calls `adb_pronto` once per
drop: it reconnects on its own.

### What Is NOT Tested in This Feature, Listed Instead of Omitted

- **The drag gesture** itself: see the stated limitations at the bottom of the document. Everything
  else on the path is verified.
- **Rejection during boot** is unit-tested across all non-ready states, not with the
  gesture: the useful window lasts thirty-five seconds and the manual drop arrived after
  three minutes.
- **Rejection of a second drop while the first is in progress.** The lock exists, is
  single/shared, and is taken with `InterlockedCompareExchange`; the log line exists. But the case
  **has not been exercised** either manually or in unit tests (a unit test would need a real drop
  in progress). The code is the same one already serving APKs.
- **A transfer in progress while the shell closes.** Untested, and for a reason that
  matters: `registro_riga` checks `reg_aperto` and *then* enters the critical section,
  while `registro_chiudi` destroys it. That is a **pre-existing** race (minor finding 2 in the
  plan log), but the drop thread can stay in that window for **minutes**
  instead of the twenty seconds of a short command: the probability grew, even though the bug did not.
- **What `adb push` does with a reparse point.** We skip it (a junction pointing to an
  ancestor would recurse forever) and log it. If adb followed it, it would copy
  more than the dialog stated. Not measured.
- **Whether a real mp3 gets typed** in MediaStore's audio collection: only entry into
  `MediaStore.Files` was tested, with a random-byte fixture.
- **How much `dexopt` costs** during an install: `install`'s timeout reuses the formula
  measured on `push`, and install time does not depend on the APK's byte size.

## Shared Clipboard with Windows

Copy on Windows and paste in Android, and vice versa, **automatically**: no
button, no extra gesture. Text only.

MEASURED on the live product, in both directions:

```
appunti: 22 byte mandati al guest
appunti: 8 byte dal guest negli appunti di Windows
```

and on the guest side, read with a test APK that prints what it sees:
`APPUNTI: voce[0]=<<GODZIDROID-ANDATA-9182>>`, exactly the string copied
on the host.

### The Three Gates Paid BEFORE Designing, and What They Changed

| question | result | consequence |
|---|---|---|
| can Android's clipboard be driven from `adb shell`? | **NO** | an app inside the guest is required |
| is being a system app enough? | **NO**: `READ_CLIPBOARD_IN_BACKGROUND` is `prot=signature\|role`, read from `dumpsys package` | platform signature is required |
| is the image signed with AOSP's public testkey? | **YES**: `framework-res.apk`'s certificate is byte-for-byte identical to `platform.x509.pem`, SHA-256 `c8a2e9bc...51192ab8` | we can sign with it, and the permission is granted |

`cmd clipboard` exists as a service but **has no shell implementation**; the raw binder
can be reached, but the transaction signature has to be guessed and changes across Android
versions, and manually marshaling a `ClipData` for WRITING is impractical. Without the
third gate, this feature would have required a transparent activity flashing on
every copy.

### How It Is Built

| piece | where |
|---|---|
| `guest/appunti-guest/` | the Android app, platform-signed, in `/system/app/` |
| `app/shell/appunti-trama.{c,h}` | PURE module: framing, echo guard, size cap. 50 tests, compiles standalone |
| `app/shell/clipboard.c` | server on `127.0.0.1`, `AddClipboardFormatListener` on the shell window |
| `guest/scripts/android-initramfs-init.sh` | the overlay that places the APK in `/system/app` |

**The channel is TCP to `10.0.2.2`**, i.e., the host as seen from the guest over the existing
SLIRP network. The guest connects, the host listens: that way the shell does not need to know when
the VM exists, and a guest reboot heals itself. Rejected: `virtio-serial`, which would be
more canonical but would cost a `ueventd.rc` rule inside the image; and **adb**, which
already had the layer ready but **dies when Developer Options are turned off** --
precisely when the emulator matters, since apps/games with integrity checks refuse to
run with them enabled.

**Framing: 4-byte big-endian length followed by UTF-8.** Not newline-terminated lines, which
is why the command pipe is NOT reused: that pipe buffers at 512 bytes and uses `\n`
as terminator, so it cannot carry long or multiline text.

**The ECHO GUARD is what makes the whole thing work.** Host writes to guest,
guest listener fires, sends back to host, host writes again: a feedback loop is how
this feature breaks. Each side remembers **the last value received from the other**
-- the value itself, not a flag or a counter -- and does not send it back. On the guest, the value is
recorded BEFORE `setPrimaryClip`, because the listener can fire synchronously inside that
call. The proof that holds up: after a test session the log counted **three**
transfers, where a loop would produce hundreds.

### The Two Bugs Found on the Product, Invisible Without logcat

**1. `RECEIVE_BOOT_COMPLETED` was missing.** Declaring the receiver in the manifest is not enough:
Android rejects delivery and logs it **only once**.

```
BroadcastQueue: Permission Denial: receiving Intent
{ act=android.intent.action.BOOT_COMPLETED } to com.godziller.habumi.clipboard/.AvvioReceiver
requires android.permission.RECEIVE_BOOT_COMPLETED
```

The symptom was "clipboard does not sync", which looks like a channel defect.
It is a NORMAL permission: the platform signature is for READING the clipboard, not for
receiving boot completion.

**2. Android stopped the service after one minute of idle time.**

```
ActivityManager: Stopping service due to app idle: u0a152 -1m19s711ms
com.godziller.habumi.clipboard/.ServizioAppunti
```

The connection dropped as a result, and the symptom would have been "works for a minute and
then stops". Fixed with `android:persistent`, which Android honors **only for apps in
`/system`** -- where the initramfs overlay already places it. The alternative was a foreground
service, which requires a permanent notification in the guest status bar.
Stated cost: one always-alive process, small but not free.

### A Method Trap That Cost Half an Hour

`service call clipboard 1` replied **`No items` even when the clipboard was full**. It is a
read tool that had never been validated against a known state, and for a while it
made us think the app was not writing. Anyone reading the guest clipboard should use an APK
that prints what it sees, not that command.

### Stated Limitations

- **Text only.** No images, no files, no rich formats.
- **1 MiB cap**, above which it **rejects** instead of truncating: silently truncated clipboard
  text is worse than clipboard text that did not transfer.
- **The port is compiled into the APK.** `porta_appunti` in `config.txt` changes
  only the host side: changing it disconnects the guest, and the guest **does not complain** because
  the absence of the shell is a normal state. For that reason the shell compares against the constant
  and logs that the APK must be rebuilt with `guest/appunti-guest/build.sh`.
- **If the shell is absent, text copied in the guest is LOST** instead of being sent on
  reconnect. That is intentional: delivering it later would overwrite the host clipboard with
  something copied ten minutes ago, and for a clipboard only the latest state matters.
- **Single emulator instance**: one port only, no multi-instance support.
- **EXPOSURE:** the listener binds to `127.0.0.1`, so the guest can reach it, and so can
  any other process on this machine, and clipboards sometimes contain
  passwords. On a single-user machine the risk is modest but real. A shared token would close it,
  but it would have to be delivered to the guest, and with adb off that is not trivial.
- Idle power/resource consumption of the persistent connection is **not measured**.

## GodziDroid: Name, Boot Animation, and Language Without Touching the Images

All customization rides in the **initramfs**, which grows from 1.12 to 1.61 MB. What
matters for the release follows directly: **`system.img` and `vendor.img` are not modified**,
so they can be downloaded pristine by the user rather than redistributed by us -- which was
the first stated constraint of any release plan.

> **This sentence was FALSE when it was written, and only became true later.**
> `vendor.img` contained the audio HAL with the 4096-frame ring buffer, installed on
> 02/08 and never moved out. It was caught only three days later, when someone preparing the
> release compared the image against its backup: different MD5s. No test could have
> caught it, because no test inspects the images.
>
> Fixed by moving that file into the overlay -- see "Moving the Audio HAL Out of the
> Image" below. Since then, the sentence is true for both images.
>
> The lesson, which applies beyond this case: **a sentence stating an invariant must be
> verified when you write it, not when you need it.** This one was believed for three
> days and ended up as a premise in a release plan.

| item | destination | how |
|---|---|---|
| clipboard APK | `/system/app/AndroidRuntimeAppunti/` | read-only overlay on `/system` |
| boot animation | `/system/product/media/bootanimation.zip` | same overlay |
| language `en-US` | `/system/build.prop` | same overlay, via `sed` |
| name **GodziDroid** | `/odm/etc/build.prop` | the **vendor** overlay, which already existed |

**The `/system` overlay is possible because `/system` is NOT the root**: the image is
a real rootfs where `/system` is a subdirectory (inode 52), so we mount over it
the exact same way the vendor overlay mounts over `/android/vendor`, before the same
`switch_root`. It is **read-only**, with two `lowerdir`s: no upperdir, no workdir,
no copy-up possible.

**The name does not come from `/system`**, and the log proves it:
`init: Setting product property ro.product.model to '...' (from ro.product.odm.model)`.
For `ro.product.*`, odm wins, and `/odm/etc` lives inside `vendor.img`.

**Silent pitfall:** properties that already exist must be **replaced**,
not appended. The code used to append, which only worked because those properties did not
exist; for `ro.*`, the FIRST assignment wins, and `ro.product.odm.model` and
`ro.product.locale` already exist. An append would do nothing and nobody would
notice. Hence the `imposta_prop` helper, which replaces the line if present and appends
only if missing.

**Stated debt: SELinux.** The initramfs does not run `restorecon` and does not pass `context=`,
so overlay files inherit the `tmpfs` label instead of the right one. It works
only because the command line has `androidboot.selinux=permissive`, and you can already see it
today in the vendor logs (`avc: denied ... permissive=1`). The day we switch to
enforcing, this must be fixed.

**Verified on a fresh `data.img`:** `ro.product.locale=en-US` and
`persist.sys.locale` **empty**. That was the only remaining doubt about language: a
`persist.sys.locale` saved in `data.img` from an earlier boot would override
`ro.*`, and on an old `/data` that can still happen.

The animation is a **placeholder** generated by code (`guest/bootanimation/genera.py`), not
artwork. Two traps in that format, both verified on the artifact: the zip must be
**STORED** and uncompressed, or Android shows a black screen **with no
error**; and `desc.txt` must come first, with UNIX line endings.

## Switching to the VANILLA Image

From here on, the project runs on **LineageOS VANILLA**, i.e., without GAPPS, and
**no longer modifies any image**: the last file that forced writing
into `system.img` was `asound.conf`, and now it arrives from the overlay just like the clipboard
APK, the boot animation, and the properties. What the release needed follows:
`system.img` and `vendor.img` are downloaded **pristine** from upstream, and the project
redistributes nothing that is not its own.

Tested on the live product after the swap:

| item | outcome |
|---|---|
| boot | `sys.boot_completed=1`, zygote started **once** |
| GAPPS | **0** packages across `com.google.android.*` and `com.android.vending` |
| name | `ro.product.model` and `ro.product.name` = `GodziDroid` |
| language | `ro.product.locale=en-US`, `persist.sys.locale` empty |
| launcher | focus on `com.android.launcher3/.uioverrides.QuickstepLauncher` |
| display | 2560x1600, density 426 |
| overlay | `asound.conf` 932 B, `bootanimation.zip` 653,591 B, clipboard APK: all three in `/system` |
| audio | `/proc/asound/cards` -> `0 [SoundCard]: virtio-snd`; AudioFlinger mixer output 48000 Hz, 2 channels, PCM_16_BIT |
| clipboard | **Established** connection on 15556 and `appunti: 23 byte mandati al guest`, the exact length of the string copied on the host |

**Audio is audible**, confirmed by ear -- though not immediately: the
test uncovered two faults in a row, detailed below. **Not manually tested
on this image**: touch and rotation, which had been tested on GAPPS.

### The Guest Was Silent, and Neither Fault Was Audio

No ringtone, no notification, no audio file. **The symptom is misleading**:
the ALSA PCM stays `closed`, so it looks like the HAL or `asound.conf`, where
there is nothing wrong. The PCM never opens because no sample ever
arrives: the chain breaks well before the hardware.

And it was invisible because **game audio worked anyway**: games
decode on their own and hand off PCM, and system sounds were muted
(`sound_effects_enabled=0`). Nothing had ever exercised a decoder.

**First: `debug.stagefright.ccodec=0`, which we put there ourselves.** In
`guest/scripts/android-vendor.props`, with no comment explaining why -- the only line
in a file where every other property has one. Copied from `waydroid.prop`, not chosen.
At 0 it disables Codec2, and on Android 13 Codec2 is the **only** remaining path because
OMX was removed. The codec list came up empty, audio and video together:

```
$ dumpsys media.player
Decoder infos by media types:
=============================
                                  <- nothing
```

Removed rather than set to a number, so the platform default applies.

**Second: `/dev/dma_heap/system` at 0600, while the image's ueventd.rc wants
0444.** FOURTH time this project hit the same pattern, after
binderfs, `/dev/dri`, and `/dev/input`: devtmpfs creates the node at 0600, ueventd finds it
already exists and fixes **only the group**. `media.swcodec` runs as user
`mediacodec`, not `system`, so it cannot open the heap and Codec2 cannot allocate:

```
E MediaCodec: Codec reported err 0xfffffff4/NO_MEMORY ... state 5/STARTING
E NuPlayerDecoder: Failed to start [c2.android.vorbis.decoder] decoder (err=-12)
```

i.e., **"out of memory" with 6 GB free**, and a decoder that is CREATED and fails to
START. We apply `0444`, the mode written in the image, not a number we picked.

The proof that holds up, on the exact same ringtone tap:

```
before: closed closed closed closed closed closed
now:    closed closed RUNNING RUNNING RUNNING RUNNING RUNNING RUNNING
```

**A wrong turn worth recording.** Seeing that `/vendor` declares
all audio codecs as `OMX.google.*` while video codecs are already `c2.android.*`, the
first fix attempted was rewriting those names in the overlay. It was
built, tested, and **removed**: those names were an effect of `ccodec=0`, not
the cause. With Codec2 turned back on, the list populates itself, OMX aliases included.

### THE PITFALL: Changing `system.img` Forces Rebuilding `data.img`

`/data` written by the GAPPS image, booted under VANILLA, puts the system into a
crash loop. **And no message mentions `/data`**:

```
[   20.735522] init: processing action (sys.boot_completed=1) ...
[   21.657030] binder: release 432:499 transaction 25400 in, still active
[   21.734236] init: Service 'zygote' (pid 287) received signal 9
```

Boot gets **all the way to completion**, then `system_server` (pid 432) dies one second
later and restarts forever: **zygote 90 times**, along with netd, media,
cameraserver, and audioserver, which are in its `onrestart`. What shows up in the log
are 198 `failed to set task profiles`, `/dev/stune/... No such file or
directory`, and `service vendor.audio-hal-4-0-msd not found`, all of which are **noise
present in healthy boots too**: chasing them leads you to diagnose audio. With a
fresh `/data`, zygote starts once.

There is no script that creates `data.img`: the initramfs does a plain `mount`
(`mount -o rw /dev/vdc /android/data`) and stops if it fails. It is recreated from
WSL, the same environment that builds the initramfs:

```bash
truncate -s 4294967296 data.img
mke2fs -q -t ext4 -b 4096 -N 262144 -L data data.img
```

**For the release this is an open gap**: installers download the pristine images, but
`data.img` must come from somewhere, and today it is created by hand.

### Two Ways to Waste Time, Both Paid For

**The shell expects the working directory to be the project root**, because internally
it uses relative paths (`runtime\bin\habumi-qemu.exe`). Launched from elsewhere, the
window still opens and port 15556 listens too, but QEMU does not start and the log
stays **empty**: the few lines already written stay buffered because no
`[qemu]` line ever arrives to flush them. It looks like a hang; it is the wrong cwd.

**`debugfs` misreads an uncleanly unmounted `/data`.** It reports `Block bitmap
checksum does not match bitmap`, which reads like corruption; the superblock, however,
has `needs_recovery` and `orphan_present`, meaning it is just **unreplayed journal**, and the
guest repairs it automatically on mount. It is not a bug to chase.

## Mouse Wheel: It Reaches Android, and That Is Not Enough

`WM_MOUSEWHEEL` on the Android window is converted into integer detents (accumulating the
remainder, because precision touchpads send deltas smaller than 120) and sent to QEMU as
`INPUT_BUTTON_WHEEL_UP/DOWN` **with sender `NULL`**. The command line adds a
`-device virtio-mouse-pci` unbound to any console, and binds keyboard and multitouch with
`display=gpu0`: that is how wheel events land on the mouse while touch stays on the multitouch device.

**Measured on the live product, and it works almost all the way:**

| check | outcome |
|---|---|
| mouse exists in guest | `Classes: CURSOR \| EXTERNAL_STYLUS`, `/dev/input/event2` with `REL=103` (REL_X, REL_Y, REL_WHEEL) |
| wheel arrives | `getevent` on `event2`: `0002 0008 ffffffff` = `EV_REL`/`REL_WHEEL`/-1, one per detent |
| routing is right | **nothing** on `event1` (multitouch): the wheel does not reach it, so it steals nothing |
| touch did not regress | synthetic touch injected: down, 3 updates, up, launcher focused |
| Android interprets it | generates `MotionEvent(source=MOUSE, action=SCROLL)` |
| **the list scrolls** | **no** |

**Why not, and this is not a guess:** that event carries `xCursorPosition=0.0, yCursorPosition=0.0`.
Android dispatches scrolling to the window **under the pointer**, and that
device's pointer sits at the top-left corner because we never sent it any movement.
We also tried moving it from outside: `sendevent` cannot (the node is `root:input` and adb shell
cannot write to it), and `input mouse motionevent MOVE 640 500` moves an **injected** pointer, not
the device's -- the next `SCROLL` event still carries `0.0, 0.0`.

**Therefore:** to make the wheel useful, we must also send movement (`REL_X`/`REL_Y`) from the
same device -- meaning having a real pointer in Android.

### DECISION TAKEN: No Pointer, and the Wheel Stays Where It Is

The user chose **no** to the pointer, knowing that leaves the wheel unable to scroll, and
chose **not to remove** the code. Therefore:

- **do not re-propose the pointer** and do not "fix" the wheel by making it move: it is a
  product decision, not an oversight;
- **do not remove** `winq_rotella`, `case WM_MOUSEWHEEL`, or `-device virtio-mouse-pci`
  thinking they are dead code left behind by mistake;
- consciously accepted cost: there is an extra mouse device in the VM, which Android enumerates
  as `CURSOR`, and some app may behave differently thinking it is on a device with a mouse.
  If an app ever acts strangely, this is a suspect to check.

Unverified idea, noted because it is the only path that would give scrolling **without** a
static cursor on screen: in Android the mouse cursor fades out after inactivity
(`PointerController`), so sending movement **only** at the moment of scrolling might make the
cursor appear while scrolling and vanish right after. Needs verification before trusting it.

## Audio, Enabled by Default

`audio=on` is the default. The command line adds `-audiodev dsound,id=a0` and
`-device virtio-sound-pci,audiodev=a0`; turning the key off removes both.

**What was missing, and what changed.** Only the kernel. The guest lacked `/dev/snd` because
`CONFIG_SOUND`, `CONFIG_SND`, and `CONFIG_SND_PCM` were modules (and we install no modules) and
`CONFIG_SND_VIRTIO` was absent altogether. Now all four are **built in**
(`guest/scripts/build-guest-kernel.sh`, with the symbols also in the pre-build check list).
The rest of the chain was already there and untouched: **no change to
`vendor.img`**, no new properties, no custom HAL written by us.

**Measured on the live product:**

| check | outcome |
|---|---|
| ALSA nodes | `/dev/snd/pcmC0D0p` (output) and `/dev/snd/pcmC0D0c` (**capture**), `system:audio` |
| device | `virtio-snd - VirtIO SoundCard at pci/0000:00:06.0/virtio5` |
| AudioFlinger | `Output thread AudioOut_D`, 48000 Hz, `PCM_16_BIT`, stereo |
| HAL, output | `adev_open_output_stream selects channels=2 rate=48000 format=2` |
| HAL, input | `adev_open_input_stream selects channels=2 rate=16000 format=10` |
| HAL errors | no `cannot open pcm_out driver`, no `Failed to open pcm_in` |
| regressions from new kernel | none: 2560x1600, density 426, launcher, touch, and mouse |
| boot time | 30 s versus 26 s baseline. **Not investigated**, and not claimed to be equal |

Android selects `audio.primary.waydroid.so` **on its own**, because `ro.hardware=waydroid` and
`hw_get_module` tries `audio.primary.<ro.hardware>` before `default` -- and `default` is the 11 KB
stub that accepts audio and drops it.

**AUDIO WORKS, and the chain was measured piece by piece.**

In the same run, with a 440 Hz tone generated in the guest browser:

| measurement | value |
|---|---|
| Windows output device peak | **0.027** -- non-zero: sound reaches the host |
| guest kicks on the TX queue | 55 in ten seconds |
| buffers returned to the guest by QEMU | **149** |
| output callback invocations | 72 |
| guest ALSA substream `hw_ptr` | **24320**, i.e., advancing |

No stall: the stream is continuous, and the reported latency cycles regularly
3072 -> 2048 -> 1024 -> 0 on each buffer wrap.

**CORRECTION OF A WRONG CONCLUSION written here a few hours earlier.** I had written that
QEMU's `virtio-snd` consumes two buffers and stops, based on a trace showing only two
`tx queue callback` events and three zero-peak measurements. That was **false**, and the reason is
instructive: during those runs **the tone was not playing**. The synthetic tap on the page's button
did not register, so the guest opened the PCM (hence `state: RUNNING`, which convinced me)
but wrote nothing into it. The zero peak and empty `wav` file were the right
answer to the wrong question: there was nothing to hear. `state: RUNNING` means the stream
is open, **not** that anything is playing into it: the measurement that distinguishes the two is
`hw_ptr`, which advances only if frames actually flow.

**SOUND IS CHOPPY, and resampling was half the problem.** The user described
"stuttered sound, not the real song". Measured with the continuous tone and an objective metric --
the peak of the Windows output device sampled every 100 ms for ten seconds, counting
zero samples, which with a continuous tone are dropouts:

| audiodev | zero samples | mean peak |
|---|---|---|
| `dsound,id=a0` (as before) | 37% | 0.0249 |
| `dsound,id=a0,out.fixed-settings=off` | 14% | 0.0360 |
| **`dsound,out.fixed-settings=off,out.buffer-length=30000,timer-period=2500`** | **0%** | **0.0425** |
| `dsound` + `out.buffer-length=200000` + `timer-period=5000` | 63% | 0.0142 |
| `sdl,id=a0,out.fixed-settings=off` | 42% | 0.0206 |

The cause of the first row shows up in the traces: `dsound_wave_format nSamplesPerSec=44100` and
`audio_voice_pair out: hw=s16/44100/2 sw=s16/48000/2`. QEMU opened output at a fixed 44100 and
**resampled** the guest's 48000 on every frame. With `out.fixed-settings=off`, it opens at the guest's
rate and resampling disappears: dropouts drop by more than half.

The other two rows are attempts **discarded by the same measurement**, kept here because without
this table someone would retry them: a 200 ms buffer with a 5 ms timer makes things more than twice
as bad, and the `sdl` backend (even though it goes through WASAPI instead of DirectSound) sits in the middle.

**SOLVED, and the real cause came from the user's description of the symptom:** it was not stutter, it was
*"one repeated blip over and over, the song does not move forward"*. That is a buffer replaying itself,
not audio skipping. The confirming measurement sits inside the guest:

```
/proc/asound/card0/pcm0p/sub0/hw_params:  period_size 256 frame, buffer_size 1024 frame
/proc/asound/card0/pcm0p/sub0/status:     appl_ptr 1024, hw_ptr 0 -- e hw_ptr NON avanza
```

**The guest opens the PCM with a 21-millisecond buffer.** Within that window the host must
return completions; if it misses it, the guest blocks with `hw_ptr` frozen and
DirectSound keeps replaying the 85 ms sitting in its buffer. Recording to a file shows the same
thing from another angle: 0.77 seconds of audio in ten seconds of playback, i.e., 7%
of real time, with valid samples (amplitude 16384, exactly the tone's 0.5 gain) and
**no repetition inside the file**. The loop was not in the data: it was in the sound card's buffer.

The remedy is therefore the opposite of instinct: **make the host buffer SMALL, not large**,
and the timer fast, to stay inside the guest's 21 ms window. With
`out.buffer-length=30000` and `timer-period=2500`, dropouts drop to **zero** and peak amplitude becomes
flat (0.0425 average vs. 0.0428 max: practically a straight line). The 200 ms buffer tried
earlier did the opposite -- starved the guest -- and is the worst row in the table.

### Where the Hunt Stopped, With Numbers in Hand

With those three options, the song **advances** for about twenty seconds, with a few dropouts, and then
falls back to repeating. The measurement explaining "does not move forward" is `hw_ptr`'s advance in the guest,
sampled every five seconds for a minute and a half:

```
t+15s .. t+90s   avanzamento 41000-45000 frame ogni 5 s
                 ne servirebbero 240000 (48000 al secondo)
                 cioe' il 17-19% del tempo reale, COSTANTE
```

(Advance of 41000-45000 frames every 5 s; 240000 are needed, i.e., 48000/s -- a CONSTANT 17-19% of real time.)

The stream does not stop: **it runs at one-fifth speed**. That is why the song's clock
moves forward (the app drives it) while audio falls behind and the card repeats what it has.

**And it is not a lack of compute, measured:**

| | |
|---|---|
| guest CPU while playing | `600%cpu 4%user 16%sys **568%idle**` -- practically idle |
| host CPU for QEMU | 1.2 s in 5 s across 10 cores |

Neither side is saturated, and the ratio is **constant** (8600 frames/s vs. 48000):
it is not jitter, it is a cap. Suspicion therefore falls on the loop between `virtio_snd_pcm_out_cb` and the
audio subsystem, under the 21 ms buffer the guest enforces.

**The exact next step:** instrument `virtio_snd_pcm_out_cb` to count **bytes per
second** actually written via `audio_be_write`, and compare against the 192000 B/s needed
for 48 kHz stereo 16-bit. The ratio will tell us whether the cap is per-call (how many arrive) or
per-amount (how much each accepts) -- two different bugs with two different fixes. The
diagnostics hook for it is already wired up; we just need to add the counter.

**The diagnostics that clarified everything remain available** behind `WINQ_SND_DIAG=1`, and its
patch is versioned in `qemu/patches/qemu-diagnostica-virtio-snd.patch`: it prints how often the
guest kicks the queue, how often the output callback runs and with how much free space, and
how many buffers return. Without those three lines we would still be arguing over hypotheses.

## Stated Limitations

- **`system_server` dies under network load, taking everything with it.** Seen **twice**,
  the second time while Spotify was playing music (audio was audible: it died after the
  first word). The crash is in the system process, not the app:
  `*** FATAL EXCEPTION IN SYSTEM PROCESS: ConnectivityServiceThread`,
  `java.lang.RuntimeException: Unknown error` from `BinderProxy.transactNative` inside
  `Messenger.send` called by `ConnectivityService.callCallbackForRequest`. Every other
  process follows with `DeadSystemException: The system died`. From below, the kernel reports
  `binder_alloc_buf size 1056768 failed, no address space` and
  `transaction ... failed 419409/29201/-28` -- where 29201 is `0x7211` = `_IO('r',17)` =
  **`BR_FAILED_REPLY`** and -28 is ENOSPC: a binder transaction exceeding the 1 MB per-process
  buffer. Android recovers on its own (launcher returns and audio stays healthy),
  but open apps die.

  **THIRD OCCURRENCE, and it teaches more than the first two.** Same Java exception, but
  on thread **`PackageManager`**, inside `dispatchPackageBroadcast`, during an `adb install`.
  Be careful how NOT to read it: the kernel lines from that session
  (`cannot find target node`, `-22`) have callers pid **1186 and 202**, while
  `system_server` was **397** -- those are apps calling into an **already dead** `system_server`,
  i.e., the cascade, not the trigger. And the accompanying code, 29189, is `0x7205` =
  `_IO('r',5)` = **`BR_DEAD_REPLY`**, which Android translates into `DeadObjectException`, i.e.,
  the **catchable** exception: it cannot cause an uncaught `RuntimeException`.
  Blaming those lines for the crash is a mistake that was made and retracted the same day.

  **What is established, and what is not.** Established: in all three occurrences a binder failure
  surfaces in Java as `RuntimeException` rather than `DeadObjectException`, so it escapes
  the framework's `catch (RemoteException)` blocks and kills the system process. NOT established: the
  failing transaction. For one of them no kernel-level evidence exists; for the
  `BR_FAILED_REPLY`+ENOSPC pair it is consistent, but the log does not record **which pid**
  emitted it. **The two events share the consequence, not the cause**, and calling them "the same
  family" was generous.

  **There was a methodological obstacle, not a code bug, and it has been removed.** Evidence
  was being destroyed on every boot: `vm.c` deleted `guest/logs/serial.log` in `vm_apri` (to
  avoid reading a `boot_completed` from two hours earlier) and `log.c` opened the shell log with `"w"`
  (to avoid mistaking a message from the previous boot for a new one). Two **sound** choices that together
  made it impossible to investigate a fault happening once every few hours: the data
  survived only because it was read by hand before the next reboot. Now `archive.c`
  **moves** both files instead of destroying them (see the archive section above), and the
  active file starts clean as before.

  **How to investigate the next occurrence, in order.** When `system_server` dies, the guest
  recovers: you have time, just **not** after a reboot, because guest `logcat` lives in memory.
  1. immediately, without rebooting anything: `adb logcat -b crash -d > crash.txt` and
     `adb shell dmesg > dmesg.txt`;
  2. from the Java trace, take `system_server`'s **pid** (the column after the date);
  3. search the serial log **only** for binder lines belonging to THAT pid: `binder: <pid>:`. Lines from
     other pids are the cascade, and reading them as the cause is the mistake made here;
  4. decode the error code: `0x7211` = `BR_FAILED_REPLY` (the **uncatchable** failure),
     `0x7205` = `BR_DEAD_REPLY` (which becomes `DeadObjectException`, catchable). The former is the
     lead; the latter is not;
  5. and check `size X-Y`: on 01/08 it was over a megabyte (an oversized transaction); on
     04/08 it was 104 bytes (size had nothing to do with it).

- **Audio leaves the guest, but no built-in app produces it**: see the audio section above. The fault is not in audio; `com.android.providers.media.module` dies in a loop.
- **RESOLVED -- external storage failed to mount, and the cause was one manifest line.** The symptom was a chain: `emulated;0 unmountable`, `/sdcard` returning `Permission denied`, MediaProvider dying in a loop, no `content://media`, no ringtones, no screenshots, and Spotify appearing to crash (it was an ANR). **One single cause:** `/vendor/etc/vintf/manifest.xml` declared `android.hardware.media.omx@1.0` with `IOmx` and `IOmxStore`, and in `/vendor/bin/hw/` that service **does not exist**. Any caller requesting the codec list hung on hwservicemanager: the ANR stack says it outright -- `MediaProvider.onCreate` -> `TranscodeHelperImpl.hasHDRPlugin` -> `MediaCodec.createDecoderByType` -> `MediaCodecList::getInstance` -> `BpMediaPlayerService::getCodecList` -> `ioctl` on binder, forever. Without `onCreate`, no FUSE session; without a session, the volume does not mount; and the provider kept restarting in a loop. **The fix** is removing that declaration from the vendor manifest: software codecs already live elsewhere (APEX `com.android.media.swcodec` and `manifest_media_c2_software.xml`), so nothing is lost. Afterward: `emulated;0 mounted`, `/sdcard` writable, MediaProvider alive, screenshots working, Spotify in the foreground with zero ANRs. `vendor.img` was modified; the previous copy is `guest/images/android/riserva-mesa26.2/vendor.img.pre-omx`.
- **No installer**: you ship a folder (`runtime/bin/`), not a package. No registry entries, no shortcuts created automatically.
- **Hardware buttons cost 100-300 ms each**: every press spawns a new `adb.exe` process (see `app/shell/adb.c`). We have not measured whether this bothers real use: a persistent `adb shell` session to eliminate it is deferred until after measuring.
- **Windows' shutdown timeout is barely cleared, not with headroom.** See the section above: 4485 ms against the few seconds Windows grants. A tight margin, not a comfortable one.
- **The named event signaling Android window closure dies with the shell process.** If the shell dies BEFORE the user closes that window, the subsequent close falls back to the hard exit from before this work (see "shell dies" above). Not a regression, but unprotected.
- **Rotation remains a software workaround** (see above): the host-side device does its part, the guest does not, and the cause is unknown.
- **The mouse wheel still does not scroll**: it arrives in Android as `SCROLL` at pointer position `(0,0)`. See the section above: movement would need to be sent too, and that is a product decision.
- **The drag gesture is not automatically tested**, and will not be: a synthetic `WM_DROPFILES` from another process is not safely doable, because `HDROP` is valid only in the creating process's address space. Everything else on that path is verified. **Attempt, and why it failed:** we tried driving a REAL drag from an OLE source program (`IDataObject` with `CF_HDROP` plus `IDropSource`, moving with `SendInput`) instead of synthesizing the message. It failed, and the reason is instructive: `DoDragDrop` was called from a **windowless** process, after injecting mouse-down over someone else's window, and its modal loop tracks the gesture starting from a window on the calling thread. Creating a real source window would fix it. That path is not closed like the synthetic message; it is simply unfinished.
- **Dropping on the ANDROID window does nothing**, by design: only the shell window has `WS_EX_ACCEPTFILES`. The drop would land in `winq`, inside QEMU, and the named pipe only goes shell -> winq, so a new channel would be needed for something the shell already handles.
- **Drop rejection during boot is unit-tested, not gesture-tested.** The useful window lasts thirty-five seconds and the manual drop arrived three minutes later. The test exists and exercises all eight non-ready states (`test-rilascio`), made possible by a design choice: the state is PASSED into `rilascio_avvia` as a parameter instead of being read via `vm_stato()` inside the module.

## Pitfalls

Each listed with symptom before cause: that is what you see before you know.

**The EDIT panel silently stopped at 15% of a boot.** A Win32 EDIT control without an explicit `EM_SETLIMITTEXT` accepts only 30000 characters by default; beyond that, every `EM_REPLACESEL` is rejected WITHOUT error. A full boot produces **201344 characters** of serial output: the panel stopped updating around 15%, with nothing flagging it. Worse than a slow panel: `registro_nuove` marks lines as delivered as soon as it copies them into the buffer, so lines arriving after the control saturated were not just delayed, they were LOST forever. **The control's cap and the application truncation threshold must be two DISTINCT numbers**: an early fix tied both to the same macro, and with one shared value `GetWindowTextLengthA` can never exceed the control cap, so the truncation condition (`len > soglia`) is never true -- truncation becomes dead code, and you only discover it with a test that genuinely writes past the threshold.

**`FindWindowA` with the shell's class returned handle 0** in this exact environment, while `EnumWindows` found it effortlessly using the same class comparison. It is not a window defect (the class is registered properly, as enumeration confirms): it is the lookup-by-name API proving unreliable here. Every check in this document -- including those from this same task -- uses `EnumWindows`, never `FindWindowA`.

**The log panel is readable from an external process -- with the right method, not just any method.** An attempt to read the EDIT control's text via P/Invoke of `GetWindowTextLengthA`/`GetWindowTextA` (`CharSet=Auto`), from a cross-process verification script, consistently returned length zero / empty string. The cause is NOT UIPI (User Interface Privilege Isolation): if UIPI blocked reading the text, it would also block `SendMessageA` with `WM_GETTEXTLENGTH`/`WM_GETTEXT` between those same two processes -- and that path WORKS. One measurement proved it (`.superpowers/sdd/dpi-task-2-report.md`): switching from `GetWindowText` to explicit `SendMessageA` with `WM_GETTEXTLENGTH`/`WM_GETTEXT` read and transcribed the panel's real first line from outside. The cause is therefore the METHOD: `CharSet=Auto` P/Invoke of `GetWindowTextLengthA`/`GetWindowTextA` does not work reliably on another process's control; `SendMessageA` with `WM_GETTEXTLENGTH`/`WM_GETTEXT` does. The same thing happened elsewhere using the broken method without connecting the two dots. Anyone reading the panel from outside should use `SendMessageA` with `WM_GETTEXTLENGTH`/`WM_GETTEXT`, not `GetWindowText`.

**The named event dies with the shell.** If the shell is already dead when the user closes the Android window, `winq_segnala_chiusura` can no longer find the event (no other process holds a handle to it), and it falls back to hard exit -- no worse than before the shell existed, but unprotected by it. See "shell dies" above for the two measured times.

**`guest/logs/qemu-stderr.log` is never written on the shell path.** That file is only written by `start-android.ps1`, with `-RedirectStandardError`. The shell captures QEMU's stdout/stderr over its own pipe into the internal log (`vm_thread_stderr_corpo`): searching for that file after a shell launch will never find it, by design, not by bug.

**Rotation requires TWO things, not one.** Swapping the framebuffer (width/height) is not enough: Android does not reconfigure itself in response to virtio-gpu hotplug on this image and kernel. `user_rotation` via adb is also required (see above). Open point: why the guest ignores `VIRTIO_GPU_EVENT_DISPLAY` is unknown.

**The command pipe worked only once per session, and the defect was invisible.** The named pipe is created with `nMaxInstances = 1`; the shell opens and closes a client handle on each command, but without server-side `DisconnectNamedPipe` the instance stays latched to a vanished client. From the second command onward, `CreateFileA` failed with `ERROR_PIPE_BUSY` (231) -- yet rotation still worked because it fell back to the adb workaround (`user_rotation`), which does not traverse the pipe. A dead channel masked by a working feature: you could not discover it by testing the result; you had to read the code. MEASURED after the fix (`DisconnectNamedPipe` after each command): three consecutive presses of the "rotate" button gave 3 pipe confirmations (`"risoluzione del guest -> ... a 60 Hz"`), 0 failures (`"il tubo dei comandi non risponde"`).

## DPI, and What About Its Handling Is Untested

The shell declares `PER_MONITOR_AWARE_V2` as the very first statement of `main()`, before `istanza_unica()`: the declaration is not retroactive on an already-created window, so "early" is not enough. The three functions (`SetProcessDpiAwarenessContext`, `GetDpiForWindow`, `GetDpiForSystem`) are resolved via `GetProcAddress` on `user32.dll` rather than linked directly: an unresolvable import causes the loader to reject the **entire** process, so the fallback would not be "blurry" but "fails to start". If the first is missing, it continues without DPI awareness and **says so** in the log -- `Habumi.exe --config` shows this without booting the VM.

The layout lives in one function (`fin_disponi`), which receives the DPI and scales every constant: creation, `WM_SIZE`, and `WM_DPICHANGED` all call it. The **font** scales along with the controls, or the controls grow and the text does not -- the symptom would be huge buttons with tiny labels.

**`WM_DPICHANGED` is implemented, and it is untested -- not even in simulation.** It is not due to lacking a second monitor: `WM_DPICHANGED` carries the suggested rectangle as a **pointer** in `lParam`, and the message is not marshaled. A `SendMessage` from an external process -- the only way to "simulate" it from outside, as a verification script would -- would cause the shell to dereference an address valid only in the *sender's* address space: garbage reads, or a crash. Doing it for real would cost one of two things: test code written **inside** the product just for the occasion, or `VirtualAllocEx` + `WriteProcessMemory` to place the `RECT` inside the shell's address space from outside -- writing into a live process's memory purely to test it. Neither price was paid for a four-line handler. What remains true: the handler exists (`fin_wndproc`, `WM_DPICHANGED` branch, in `app/shell/window.c`), applies the suggested rectangle with `SetWindowPos`, and calls `fin_disponi` on the resulting client area -- the same already-verified path as `WM_SIZE`. The symptom, if anything fails, will be immediately visible on the first monitor with a different scale factor -- blurry or wrongly sized window -- not silent.

**A second stated limitation:** the scale factor for `scala_guest` is read via `GetDpiForSystem`, i.e., from the primary display, because the guest resolution is decided before the Android window exists. On multi-monitor setups with differing scales, that value may not match the display where the window ends up.

## Key Mapping

Keyboard translated into touches inside the guest: `WASD` becomes a dragged virtual
joystick, and every other mapped key touches a fixed point on screen. The
mouse is not involved (see "Rejected" in the spec). Used from the shell: the
"keys" button opens a menu with profiles found in `runtime/keymaps/*.txt`, plus "turn off"
and the two learn-mode entries (disabled until a profile has been chosen at least once).
The system-wide hotkey `Ctrl+Alt+T` (`RegisterHotKey`) toggles the last chosen profile
even without focus on the shell window, which it never holds. In learn mode you press
the key (or click center then edge, for the joystick) and click the point on the Android screen:
the line is written or replaced automatically, without manual saving.

### The Measured Number, and What It Covers

The spec (section 14) declared added latency "unmeasured". The original plan
asked to instrument QEMU with two `QueryPerformanceCounter` calls (one in
`winq_mappa_intercetta`, one when draining the queue). I did not do that, by
user decision: after translation, a synthetic touch's path is
bit-for-bit identical to a real finger -- same `winq-queue`, same `qemu_input_*`
injection -- so the only cost key mapping ADDS is the
translation itself (`mappa_tasto`), not the rest of the path that is paid
either way, mapping on or off.

Measured therefore in the pure module, without a VM: a throwaway program (compiled with
the same flags as the tests, `clang -std=c11 -Wall -Werror`, and deleted right
after, not committed) builds a FULL map -- 32 touches plus the joystick,
the worst case for linear search in `mappa_tasto` -- and calls
`mappa_tasto` on the last key parsed (the one requiring the longest scan:
4 missed checks on the joystick, then 31 missed and 1 hit across the 32
touches), alternating press and release, 5,000,000 times per run:

```
94-99 ns per chiamata (quattro corse, media ~96 ns)
```

(94-99 ns per call across four runs, ~96 ns average.)

**What it covers:** only the lookup and action emission inside
`mappa_tasto`, on the largest possible map. **What it does NOT cover, and why
that does not matter:** the rest of the path -- enqueueing in `winq-queue`,
draining on the main loop, `qemu_input_*` -- is not timed because it is
identical to a real finger: it is not a cost added by this feature,
and timing it would measure QEMU, not key mapping. Below a
millisecond by a huge margin: negligible compared to a
frame (16.7 ms at 60 Hz).

### Tests Already Done on the Live Product (from That Verification Report)

Map `joystick WASD 200 750 100` + `tocco Q 250 700`, keys injected with the
real scancode (see "Pitfalls" below) and read with `getevent -lt` in the
guest:

| key | where it lands | what it produces |
|---|---|---|
| `W` (mapped) | `event1` (multitouch) | `BTN_TOUCH` DOWN, `X=0x1999 Y=0x5fff` (center), then `Y=0x5332` (center minus radius, the `UPDATE`), then UP |
| `W` | `event0` (keyboard) | **absent**: the mapped key no longer arrives as a key |
| `Z` (unmapped) | `event0` (keyboard) | `KEY_Z` DOWN then UP, as before |

The numbers match the design, not deduced from code: touch axis
0..32767, center 200/1000 * 32767 = 6553 = `0x1999` and 750/1000 * 32767 = 24575
= `0x5fff`; after the `UPDATE`, 650/1000 * 32767 = 21298 = `0x5332`.

**Watch out when repeating this math: it holds only without black bars.** The map's permilles
are permilles of the **client area**, not the guest, and the math above
treats them as if they were the same thing. It matched because at that
moment the client area and guest surface shared the same aspect ratio,
so the mapping between the two was one-to-one. With different aspect ratios -- rotated guest,
window dragged to a shape that does not match the guest's --
`winq_win_to_guest` inserts black bars and expected values change: the
point must first be mapped from client-area permilles to client pixels, then from
client pixels to guest coordinates, and only then multiplied by 32767.
Repeating the check using the shortcut above on a letterboxed window
will mismatch and look like a key-mapping bug.

### Stated Limitations (spec section 14)

- **Keyboard only.** No mouse aiming, no gamepad.
- **One map applies to one orientation.** Rotating moves the points, which is
  right because the game UI moves too: there are not two
  maps per profile.
- **`Ctrl+Alt+T` is taken globally from all of Windows**, not just the guest.
- **One joystick per profile.** Dual-stick games are not covered.
- **No auto-tap or macros.** One key = one finger, for as long as it is
  held.
- **The profile is chosen manually.**
- **Latency added by translation was unmeasured** -- see above: now
  it is, covering only `mappa_tasto`.

### Pitfalls, and Why

**Diagonals must be normalized.** Without it (factor 707/1000, roughly
1/sqrt(2), in code), `W`+`D` would yield 1.41x the radius and the finger would leave the
stick area: the four cardinal directions would work while diagonals failed, and
it would look like a game bug rather than a mapping bug.

**Windows auto-repeat must be discarded.** Without discarding it (bit 30
of `LPARAM`) inside `mappa_tasto`, a held touch would become a burst
of `BEGIN` events instead of one `BEGIN` followed by `UPDATE`s. And discarding it is not enough
by itself: a discarded repeat returns zero actions, and a caller looking
only at that count would assume "not my key" and pass it to the guest --
holding `W` would type `wwwww` inside the game. That is the hole found
during plan self-review, closed with `mappa_tasto_e_mio`: the caller queries it
separately to know whether the key belongs to the map, regardless of
how many actions the last call emitted.

**Every way of disabling the map must release fingers.** Loss of focus
(`WM_KILLFOCUS`), profile switch, `mappa spegni` -- and entering learn
mode, which is a fourth disable point rather than a learn-mode detail.
The last of those was a real bug, found in review rather than the original
brief: `winq_mappa_gestisci_impara` turned off the map without calling
`mappa_rilascia_tutto` like the other three points. Tested live: mapped key
held down, `mappa impara` command sent one second later, the `UP`
in the guest arrives at that instant (T+1.05 s) rather than at T+4 when the key is
actually released -- proof that without the fix would have stayed ambiguous if
the two moments had not been separated in time.

**Pipe commands are posted, not sent.** `winq-loop.c` reads them on the
main-loop thread; the map lives on the window thread. Same
rule already governing `WINQ_MSG_DIMENSIONA`: `PostMessageA` with
`WINQ_MSG_MAPPA_CARICA`/`_SPEGNI`/`_IMPARA`, never `SendMessage`, which
would block the caller until the window thread services the
message. The path string is allocated by the sender (`g_strdup`) and
freed by the receiver, on every branch -- including canceling a half-finished
learn mode.

**`winq_key` converts the SCANCODE, not the virtual-key.** It reads bits 16-23 of
`LPARAM`. Anyone injecting synthetic keys to test (via `PostMessage`, not a
real keyboard) must supply the real scancode -- `W=0x11`, `Z=0x2C` -- or the
key is silently discarded and the product looks broken when the test is what's wrong.

### Two Project Gaps Found Doing This Work (Unrelated to Key Mapping)

**`qemu/scripts/build-qemu.sh` stops at `ninja` and does not deploy the binary**
to `runtime/bin/habumi-qemu.exe`. Whoever builds and then tests ends up testing the
OLD binary -- which cost a wrong diagnosis during that verification (`comando
non riconosciuto sul tubo`, with the real cause being an 04/08 `habumi-qemu.exe`
still in use). Deployment must be done by hand; the backup of the previous
binary is `runtime/bin/habumi-qemu.exe.prima-mappa`.

**This QEMU build does not truly have `-Werror` enabled.** The tree comes from a
tarball without `.git` (QEMU enables `-Werror` by default only for trees with
`.git`) and `build-qemu.sh` does not pass `--enable-werror`. "Compiles without warnings"
therefore guarantees nothing by itself: touched files must be checked separately
with a real `-Werror` using the exact same flags as the real build (as
done in those verifications, in a throwaway folder removed afterward).

## The Variant Selector

Two coexisting Android installations, each with its own `/data`:
**vanilla** (without GAPPS) and **GAPPS**. It is not an installer that converts
one installation into the other: they are two installations kept ready side by side, and
you pick which one to boot. The cost is disk space (see below); the benefit is
that switching from one variant to the other destroys nothing.

**How it is used.** A **variante** button (`ID_VARIANTE`, the ninth on the
window) next to "keys" and "rotate". Clicking opens a menu that classifies the
other variant (the inactive one) ONCE, checking only the disk, never
the network:

```
vanilla (attiva)
GAPPS -- pronta
```

or, if the other variant's image is not present yet or has a different hash
from the recorded one:

```
vanilla (attiva)
GAPPS -- da scaricare, 1,17 GB
```

Choosing a variant that is **already ready** stops the VM, writes `variante=` to
`runtime/bin/config.txt`, and restarts. Choosing a variant **to
download** asks for confirmation naming the byte count, downloads with progress in the
log panel (one line every 5 percentage points, not per chunk:
that would be ~18000 lines for 1.17 GB), extracts with `tar.exe`, verifies the
sha256, and **only if everything succeeded** switches variant and restarts. While a
download is in progress, the menu shrinks to a single entry, "cancel download" ("annulla lo
scaricamento"). All network work (manifest, download, extraction,
deleting the archive, writing `runtime/variants.txt`) runs on its own
thread, never the window thread; the ACTUAL switch -- stopping the VM,
writing config, restarting -- stays on the window thread,
because `vm.c` has no lock on its own state and must always be
called from there.

### The Variant -> File Table

| `variante` | system image | data |
|---|---|---|
| `vanilla` | `guest/images/android/system.img` | `guest/images/android/data.img` |
| `gapps` | `guest/images/android/system-gapps.img` | `guest/images/android/data-gapps.img` |

`vendor.img` and the initramfs are **the same** for both: the
project's customizations (GodziDroid name, boot animation, clipboard,
`asound.conf`, node permissions) all ride in the initramfs and apply to
both -- confirmed by the live test (below): the product name
is GodziDroid in both variants. No file is ever moved or
overwritten to switch variants: only which row of the table is
active changes.

### The Live Test (07-)

**Download and switch, logged:**
`lineage-20.0-20260403-GAPPS-waydroid_arm64_only-system.zip`, 1,171,824,911
bytes, sha256 `7706b04e815802ac8918c71f1c364b647626f68ba281edf0164db4b5a4166d82`.
Downloaded in ~38 s, extracted in ~8 s. The extracted image is
2,597,105,664 bytes. The archive is deleted after successful extraction.

**The full round trip, three logged switches:** vanilla (`system.img` +
`data.img`) -> GAPPS (`system-gapps.img` + `data-gapps.img`) -> vanilla
again (`system.img` + `data.img`).

**Evidence, not assumptions:**

| check | outcome |
|---|---|
| Google packages in the guest | 4 on GAPPS (including `com.android.vending` and `com.google.android.gms`), 0 on vanilla |
| zygote | started ONCE in both, i.e., healthy boot in both variants |
| product name | GodziDroid in BOTH: customizations ride in the initramfs and apply to both |
| both `/data` images | **both preserved** -- the user found their apps intact both switching to GAPPS and returning to vanilla |

The last row is the whole reason this work exists: without it, the selector
would be a factory reset disguised as a menu.

**The empty `/data` shipped with the product:** `runtime/empty-data.zip`,
4,190,749 bytes, contains an empty 4 GiB ext4 filesystem. It is extracted when a
variant is selected and its `/data` does not exist yet. That closes a previously
recorded gap: before this, `data.img` was created by hand in WSL, impossible to
ask of someone installing the app.

**Disk usage:** roughly 12.3 GB to keep both variants ready (1.62 GB
for vanilla, 2.60 GB for GAPPS, 4.00 GB for each `/data`).
The **peak** during GAPPS download is 7.8 GB, because the downloaded archive
coexists with the extracted image until it is deleted.

### The Failure Worth Telling

On the first real attempt, switching to GAPPS **failed at the very last
step**, with the archive already downloaded and verified:

```
variante: estrazione di ...system.zip fallita: estratto
  HabumiDatiTmp\system.img ma non riesco a spostarlo su
  guest/images/android/system-gapps.img (5)
```

Error 5 = access denied (`ERROR_ACCESS_DENIED` on `MoveFileExA`). The
diagnosis was made with measurements, not guesses: the destination was not
read-only; this product's classification thread had run
only once, at 5.5 s after launch, whereas the failure happened at 9471 s,
far too late to be it; measuring the file lock at intervals after
a launch showed it locked at 3 s (while something hashes it) and
free at 15 s and 45 s -- in steady state nothing holds it. Retrying the
same switch BY HAND a few minutes later, without re-downloading (the archive was still
on disk), succeeded.

**Why:** something held the destination for an INSTANT, almost
certainly an antivirus waking up on 2.6 GB freshly written -- not
directly verified, but consistent with every measurement made. A sharing conflict
on Windows is **transient by nature**: it is exactly the kind of
error where retrying makes sense. **The real bug was not the lock;
it was that the code did not survive it**: it threw away a
1.17 GB operation on the first refusal instead of waiting a moment and retrying. Fixed
by retrying with exponential backoff -- 200, 400, 800, 1600, 3200 ms -- and only for
the two transient errors (access denied and sharing violation, 5 and 32):
any other error fails immediately without waiting. The same helper
serves both moving the system image and moving the 4 GiB `/data`,
one place instead of two copies of the retry loop.

### Stated Limitations (spec, section 10)

- **Two variants, not N.** The table is closed: adding a third requires
  touching the code, intentionally until a real third one exists.
- **About 12.3 GB of disk** to keep both variants ready, with a
  **peak** of 7.8 GB during GAPPS download.
- **Single-stream download:** no parallel connections, no
  mirror selection.
- **`tar.exe` is a Windows 11 dependency**, stated and not worked around.
- **The build is pinned and does not self-update.** The menu offers the newest
  manifest entry only at selection time; from then on,
  `runtime/variants.txt` pins that build, and a newer upstream build
  changes nothing until someone selects again.
- **No variant uninstall** from the menu: delete the file manually.
- **Download time is not measured**, and cannot be measured in a
  useful way: it depends on the network and the mirror.

### Pitfalls

**`/data` must be recreated on every IMAGE change, not every variant change.** That is the
constraint that shaped everything (spec section 2, and "Switching to the VANILLA
Image" above): a `/data` written by a different image puts the
system in a crash loop with no message naming `/data`. Here the two `/data` files
are deliberately kept separate, one per variant, so **the selector never hits
this edge in normal use**: the pitfall remains for anyone replacing an
image file manually outside the selector.

**SourceForge URLs redirect to another host.** They end in
`/download` and redirect to a mirror: a downloader that does not follow
redirects saves an HTML page and calls it an image. The downloader always sets
`WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS`, explicitly rather than relying
on the default.

**The file is renamed only after verification.** `<name>.parziale` becomes the
final name only after its sha256 matches; on mismatch it is
deleted. A half-written file must never be able to look like a good image.

### Two Methodological Gaps (Affecting the Whole Project, Not Just This Feature)

**`app/scripts/test-shell.sh` compiles one suite at a time, and each suite
declares its own modules: everything can be green while the PRODUCT fails to
link.** That happened during this work: all suites green and
`build-shell.sh` stopped on `undefined symbol: var_da_testo`, because the
build script had not been updated to link the new module
`variants.c`. Anyone adding a module must ALSO run `build-shell.sh`, not just
`test-shell.sh`.

**This checkout has `core.autocrlf` enabled: a `grep` on a working-tree file
can show CR bytes that do NOT exist in the commit.** ASCII
and line-ending checks must be run on the BLOB, not the file on disk:
```
git show HEAD:percorso | tr -dc '\r' | wc -c
```

**And a third, more important than both: all 83 manifest-parser tests were green
while the parser did not work on the REAL manifest.**
The tests used hand-written compact JSON (`"datetime":1775188491`,
no space); the real manifest downloaded from GitHub has a space after the
colon (`"datetime": 1775188491`), and the parser stopped right on
that space. **A test built on the format we imagine does not test the
format that arrives.** Fixed by skipping whitespace after every key,
with a test written by copying the authentic manifest snippet verbatim.

## References

- `qemu/HOST-WINDOW.md` -- the `-display winq` backend, the window where Android draws
- `app/shell/shell.h` -- shared types and signatures across the shell modules
- `.superpowers/sdd/gu-task-8-report.md` -- the report for this task, with the literal numbers from that verification

- `.superpowers/sdd/sv-task-1-report.md` .. `sv-task-6-report.md`, `sv-riprova-report.md`, `sv-task-7-report.md` -- the variant selector reports, with step-by-step tests

## Moving the Audio HAL Out of the Image: vendor.img Is Clean Again

`vendor.img` was **the last image in the project that was not pristine**, and nobody had
noticed: it contained the audio HAL with the 4096-frame ring buffer, installed to eliminate
stutter under load. From today that file rides in the initramfs like everything else, and
the image can be downloaded from upstream instead of redistributed.

**How it was discovered**: preparing the release, comparing `vendor.img` against its pre-HAL
backup: MD5 `5f3b55bc...` vs. `b8af3acc...`. No test could have found it, because
no test looks inside the images.

### The Measurement That Dismantled the Assumption

`guest/scripts/installa-hal-4096.sh` states at the top: "Two bytes, verified with `cmp -l`:
the `imm16` field of two `MOVZ` instructions changes from `0x1000` to `0x4000`." Based on that, the
plan was to **re-apply the patch at boot** without redistributing anything.

Extracting `lib64/hw/audio.primary.waydroid.so` from both images, however:

```
vendor.img.riserva-prehal   19.880 byte
vendor.img                  19.664 byte
cmp -l                      14.296 byte diversi
```

It is not two bytes, and even the size changed: the `.so` was **rebuilt**. That
same script said so lower down -- "now the `.so` is rebuilt from" -- while the
comment at the top still described the first attempt. **The measurement beat the
comment**, and the approved hypothesis was discarded before writing a single line of code.

### How It Works Now

The 19 KB file lives in `guest/overlay-vendor/` and is **tracked in git**. Init copies it
to `/vo/upper/lib64/hw/`, in the same directory and using the same mechanism as
`hwcomposer.drm.so`.

The initramfs **builder** STOPS if the file is missing. That is not pedantry: without it, the
guest boots, plays audio, and uses the stock ring buffer -- no message, and what you hear is
the exact stutter that work was meant to eliminate. **Init**, by contrast, continues and logs it
to kmsg, because a guest with bad audio is better than one that fails to boot.

### The Proof, and Why It Discriminates

`dumpsys media.audio_flinger` prints `HAL frame count`:

| | |
|---|---|
| pristine `vendor.img`, no overlay | **1024** |
| same vendor + the 19 KB file from initramfs | **4096** |

"You can hear audio" would prove nothing: you hear it with the stock HAL too. This
number changes only if the replacement genuinely took effect. Also verified that the file exists
in the guest (`/vendor/lib64/hw/audio.primary.waydroid.so`, 19,664 bytes) and that the MD5 of
`vendor.img` returned to the backup's MD5.

### Stated Limitations

- **The `.so` is tied to the vendor build** it was derived from. If the upstream image
  updates, it must be re-derived: overlaying a HAL built for another build silently breaks
  audio.
- **We redistribute 19 KB** of a Waydroid-derived binary. That is a choice: an AOSP audio
  HAL is Apache-2.0, which permits redistributing a modified binary with
  attribution -- unlike GAPPS, which are proprietary, which is why those are
  downloaded instead.
- **The `.so` cannot be rebuilt from sources in this repository**: it was extracted
  from the image and committed as-is; redoing it from scratch means repeating that
  manual extraction.
- **SELinux**: extends by one file the debt already declared for `hwcomposer.drm.so`.

### A Gap Found Along the Way, Unrelated to This Work

**`hwcomposer.drm.so` (206 KB) is NOT tracked in git**: it lives in `guest/images/`, which is
ignored in its entirety. The initramfs therefore depends on a binary that exists only on the dev
machine, and **nobody else can rebuild it**. It must be resolved before release, together
with the twin question: what other required artifacts live outside the repository.

> **Answered by the census** (see the release section below). The binary
> remains outside git, but **it is not unrecoverable**: `guest/scripts/build-drm-hwcomposer.sh`
> rebuilds it, and the same holds for the kernel, clipboard APK, QEMU, shell, and initramfs.
> It costs an AOSP environment and a kernel toolchain -- a cost, not a dead end.
> In the release package the question does not even arise: the prebuilt initramfs ships
> with the composer inside.

## The Release: An Archive a Stranger Can Install

`Habumi-0.1.0.zip`, **221,425,727 bytes, 231 files**. Extract it anywhere you like,
run `runtime\bin\Habumi.exe`, and on first launch the product **automatically downloads** the
Android images it is missing. Nothing to install, no Windows registry entries,
no administrator privileges; uninstall by deleting a folder.

### Why 0.1.0 and Not 1.0.0

The product works and is tested, but **has never been installed by anyone except its
author**, runs on a single machine, and carries stated limitations: no code signing,
no automatic updates, MSYS2 DLL license audit still to finish. A 0.x invites
bug reports; a 1.0 promises stability nobody has been able to disprove yet.
The version lives in **one place only**, at the top of `package-release.sh`, with this reason
written beside it.

### What Ships and What Downloads

| ships | why |
|---|---|
| `kernel-guest-arm64`, `initramfs.img` | ours and do not exist upstream |
| `habumi-qemu.exe` + **trimmed** DLLs and `share/` | ours (QEMU + `winq`), and its dependencies |
| `Habumi.exe`, `adb.exe`, and the two DLLs | the shell and the tools |
| `empty-data.zip`, `config.txt`, `mappe/default.txt` | starter data |
| `README.txt` (in CRLF), `LICENSES/` | QEMU's GPL is not optional |

**Does NOT ship**: `system.img` (728 MB zip) and `vendor.img` (77 MB). Both are pristine
-- vendor became clean again the same day -- so **the project does not
redistribute any guest image**, which was the first constraint of any release
plan. The kernel does ship despite being the largest item after QEMU: downloading it
would make first launch depend on a server of ours, and 44 MB is not worth that.

Trimming removed **303 MB**, all UEFI firmware for architectures this
product does not emulate. The list of what goes in is a tracked file,
`app/release/contenuto.txt`: the script reads that file and **decides nothing on its own**, so
the package is reproducible and its composition can be reviewed in a diff. The reason for each
cut sits beside the entry inside that list.

### Packaging

```bash
MSYSTEM=CLANGARM64 /c/msys64/usr/bin/bash.exe -lc "bash <radice>/app/scripts/package-release.sh"
```

The script **builds** the shell and initramfs instead of gathering whatever it finds (a
randomly collected `Habumi.exe` might be yesterday's, with a bug already fixed
in source), **STOPS** naming the file whenever the list asks for something missing, and
at the end **re-reads the file count from the produced archive**, not from the staging tree:
printing the number we intended to get would be lying in the very line someone
reads to trust that the package is complete.

The initramfs is built in **WSL**, which on this machine is genuinely aarch64, whereas
MSYS2's POSIX subsystem reports `x86_64` even under CLANGARM64.

### First Launch, and the Two Holes It Exposed

The test that matters is not "it launches": it is **extract into a new folder, with zero
images, and run from scratch**. Doing that uncovered two bugs invisible in the dev
tree -- because those files had always existed there.

**Nothing downloaded `system.img`.** The product knew how to download vendor
(`vendor_prepara`) and create `/data` (`dati_crea_se_manca`), but not the active variant's
image: anyone extracting the package hit `vm_verifica_file`, which told them to
rebuild it with `build-guest-kernel.sh` and `build-all.ps1` -- instructions meaningless to
someone who just unzipped an archive, and requiring a dev environment. Now
`variante_prepara_attiva` **calls the same thread** the menu uses for the other variant,
instead of duplicating the path, and the wait pumps messages (`guscio_pompa_attesa`,
shared with vendor) because 728 MB takes minutes and a window that stops pumping reports
"Not Responding".

**`guest/logs/` did not exist in the package**, which killed two things:

- the log's `fopen` failed, and the product ran **with no log** -- the very file
  you ask someone reporting a problem for;
- `-serial file:guest/logs/serial.log` failed to open, **QEMU exited immediately**, three
  times in a row, and launch failed outright.

An empty directory is not a file, so it could not live in `contenuto.txt`.
`reg_crea_cartelle` creates it in `registro_apri`, walking the path segment by segment because
`CreateDirectoryA` does not create parent directories.

**And the verdict was false.** After the three retries the shell said "the kernel hung
every time", sending you to chase the nondeterministic vCPU bring-up race under
WHPX. The kernel had never started. Now `vm_usciti_subito` distinguishes the two failures:

```
3 tentativi falliti: QEMU e' uscito subito OGNI volta, quindi il kernel non e'
mai partito. La ragione e' nelle righe [qemu] qui sopra -- non e' il guasto non
deterministico dell'accensione, e riprovare non aiuta.
```

### What Is Proven by Measurement

| | |
|---|---|
| from-scratch download of vendor **and** system | 235 MB + 1.62 GB fetched, verified, and extracted by the product |
| `/data` created automatically | 4 GB from `empty-data.zip` |
| boot to launcher with zero images in the package | `sys.boot_completed=1`, `QuickstepLauncher` on top |
| the 19 KB audio HAL hooks in from the package too | `HAL frame count: 4096` |
| clipboard, dma_heap, EGL, key map | `com.godziller.habumi.clipboard`, `/dev/dma_heap/system`, `mesa`, `default.txt` |
| the script is reproducible | two consecutive runs, identical file list |
| the new verdict | real condition reproduced (`guest/logs` as a file), log in hand |
| **touch, rotation, audio, and clipboard from the package** | tested **by hand** on the unpacked package: working. That is the only test capable of judging the trimmed DLLs, because no script exercises them |

### Vendor's MD5 Does Not Match This Machine's, and That Is Normal

Noticed while deleting the test folder: the `vendor.img` that the product **downloads** is not
byte-for-byte identical to the dev tree's copy.

| | bytes | md5 |
|---|---|---|
| downloaded by the product | 235,524,096 | `289b95d7...` |
| dev tree | 252,301,312 | `b8af3acc...` |

**It is the same build**, verified by reading `build.prop` inside both images with `debugfs`
(`ro.vendor.build.date.utc=1775198504`, same fingerprint, same `ro.vendor.build.id`).
The ext4 container differs -- 240 MiB vs. 224.6 MiB -- not the contents. The product's
check on the build date was therefore doing its exact job, and the 19 KB audio
HAL is overlaid onto the build it was built for.

**But the md5 `b8af3acc...` written in `PROMPT-SESSIONE-NUOVA.md` applies only to this
machine's copy.** Anyone checking a fresh install gets another hash and concludes something
is wrong. The check that holds across any install is the **build date**,
not the image MD5.

### Stated Limitations

- **Tested on one machine only.** The package was unpacked elsewhere on the same
  computer, not on another machine: a system DLL present here and missing elsewhere would
  not be caught. That is the heaviest limitation of this release.
- **Audible sound, touch, and rotation from the window** go through the trimmed DLLs and are
  judged by ear and by hand: no script tests them. Done on the unpacked
  package, everything works -- yet it remains a limitation, because no
  future regression run will repeat that check on its own.
- **Windows 11 ARM64**: `tar.exe` is a Windows 11 dependency, already stated.
- **First launch needs about 800 MB of network** and about 8 GB of free disk.
- **No code signing**: SmartScreen will warn.
- **No automatic updates.**
- **Images are pinned to build 20260403.**

## The Hypervisor Check

QEMU runs with `-accel whpx`. If the Windows feature **"Windows Hypervisor
Platform"** is not enabled on the machine, QEMU exits immediately, three times in a row, and launch fails.
Until today an installer saw a QEMU error and had to **guess** that the fix was
a Windows feature: not a single line named it.

`app/shell/hyperv.c` asks Windows before starting.

### Why `WHvGetCapability` and Not QEMU

Launching `habumi-qemu.exe` with an empty machine and reading the error would prove **exactly**
what will happen next, and that is a real virtue. It costs one process per launch, though, and above all
**infers from a string** what we can ask a documented function here: QEMU's error text
changes between versions; the capability code does not.

`Get-WindowsOptionalFeature` was also rejected: **it requires elevated privileges**, and a product that
promises not to ask for administrator rights cannot use it even just to check.

The DLL is loaded **at runtime**, not linked: where the feature is not installed,
`WinHvPlatform.dll` may not exist, and a static link would prevent the program from
starting at all -- in the exact case this module exists to explain.

### Three Outcomes, Not Two

| outcome | what it does |
|---|---|
| `HYPERV_SI` | proceeds silently |
| `HYPERV_NO` | **stops**, shows the message, downloads nothing |
| `HYPERV_NON_SO` | logs a line and **proceeds** |

"Could not ask" is not "not present". If an unknown Windows version,
or an antivirus, blocked the call, stopping would be worse than trying -- the machine might
work fine, and the message would tell the user to turn on a feature that is already on.
`hyperv_deve_fermare` is a separate function specifically so it can be tested: it is the only part
verifiable without a hypervisor-less machine, and it is what decides whether a computer
boots or not.

### Where the Check Lives, and Why There

**After `registro_apri()`**, so the reason lands in the log even if the user immediately closes
the message box.

**Before everything else** -- before vendor, before the active variant, before `vm_apri` --
which goes beyond what the spec asked for. The spec said "before `vm_apri`", but on first
launch **805 MB of download** sit between the two: checking afterward would mean making someone
download nearly a gigabyte only to tell them their computer cannot run the emulator.

The message **does not offer to turn the feature on**: that modifies system
settings, and whoever got this far just clicked "Run anyway" on SmartScreen.
Asking them for elevation right afterward is the fastest way to make them quit.

### How It Is Tested, and What Remains Untested

`GUSCIO_HYPERV_FINTO=no` or `=nonso` forces the outcome. **It is in the product on purpose**, not behind
an `#ifdef`: it is needed on the shipped binary itself, because that is where you want to see what
the user sees. It responds only to those two exact values and does nothing beyond returning an outcome.

Measured, all three cases:

| | QEMU | log |
|---|---|---|
| `=no` | **does not start** | `hypervisor ASSENTE: serve la funzionalita' HypervisorPlatform...` |
| `=nonso` | starts | `non sono riuscito a chiederlo a Windows...` |
| normal | starts | no line |

**STATED LIMITATION: the real path has never been executed.** On this machine
the hypervisor is present; the table above is a simulation of the outcome, not a test on a computer
that lacks it. `WHvGetCapability` could also report yes where QEMU fails anyway:
that case falls back to the retry verdict, which distinguishes "QEMU exited immediately" from "the kernel
hung" -- a different, coarser safety net, yet it exists.

### A Pitfall Found While Testing, Worth Remembering Beyond This Module

The first check **did not work and looked like a code bug**: the variable set with
`$env:` before `Start-Process` never reached the process. That is not the shell's fault -- PowerShell 5.1's
`Start-Process` does not reliably propagate the environment, nor does `start` inside a `.cmd`,
which uses ShellExecute. Use `ProcessStartInfo` with `UseShellExecute = $false` and
`EnvironmentVariables`.

And the real bug was another one still: the block ended up inside `modo_config()`, the `--config`
branch, because `dpi_esito()` appears **twice** in `main.c` and a "first occurrence"
replacement hit the wrong one. The code was right and sitting in the wrong place: had I
inferred instead of measuring, I would have hunted for the bug inside `hyperv.c`.

## : License, English, and a Name (Habumi)

A single day, four subprojects, and the product moves from "works on my machine"
to "someone could fork it".

### A -- License and Governance

**Without a `LICENSE` file, published source is not open source**: all rights
remain reserved and nobody can legally create a branch, whatever language the comments are in. That was
the real blocker, and it cost one file.

GPLv2 across the board, holder `Godziller`, **no CLA** -- which makes the license
irrevocable, intentionally. Plus `README.md`, `CONTRIBUTING.md`, `NOTICE.md`, `TRADEMARK.md`, and
the license header across 49 source files (not 51: `winq-coord.c` and its test are untouched).

**Also written down what the license CANNOT provide**, because it is counterintuitive: nobody can
close-source this product, because the core is QEMU and it is GPL. The scenario you would want to defend
against is already impossible, and dual-licensing has no market. What remains: donations, trademark, and
signed builds.

**The company-name cleanup**, which the spec deferred and the user's decision brought
back here: 13 occurrences across 8 files plus two folder paths. The Android package
becomes `com.godziller.habumi.clipboard` and the APK `HabumiClipboard.apk`.

Two measurements made the operation feasible in one shot, and they were measured rather than
assumed: the initramfs installs the APK **by filename**, and the shell never names the
package at runtime because the bridge runs over a TCP port.

### D -- Installation Friction

The real wall was not language: it was **virtualization**. `-accel whpx` was hardcoded without
checking, and anyone without "Windows Hypervisor Platform" enabled saw a QEMU error
and had to guess the fix was a Windows feature.

`app/shell/hyperv.c` asks `WHvGetCapability` -- not QEMU, which would cost a process
on every launch and infer from a string. **Three outcomes, not two**: "could not
ask" is not "absent", and only `HYPERV_NO` stops.

The check runs **before downloading**, not just before `vm_apri`: on first launch
805 MB sit between the two, and saying so afterward would make someone download nearly a gigabyte only
to learn their computer cannot boot.

Plus `Start.cmd` at the root (a `.lnk` is excluded: it embeds the absolute path of the machine
that creates it) and correcting **1.9 GB -> 805 MB** in the package text, a number
2.4x too high.

### B1 -- Structure

`phase0/1/2/3` become **`research/ guest/ qemu/ app/`**, and with them the user-facing names:
`LEGGIMI.txt`->`README.txt`, `LICENZE/`->`LICENSES/`, `Avvia.cmd`->`Start.cmd`,
`runtime/mappe/`->`runtime/keymaps/`, `configurazione.txt`->`config.txt`,
`varianti.txt`->`variants.txt`, `data-vuoto.zip`->`empty-data.zip`. Finally
`AndroidRuntime.exe`->**`Habumi.exe`**.

**1,803 references**, fixed in waves ordered by descending danger: first the 112
in code (where a wrong path prevents launching), then scripts and lists, finally
docs. No compiler can catch a wrong path inside a string:
that is why the final test is a full run from the package, not "it compiles".

### B2 -- Language

**479 strings** in English: 304 in the shell, 175 in `winq`. Plus the 174 lines of `config.txt`
with its 13 keys, and the `tocco`->`touch` token in the profile format.

The log prefix shifts from `[guscio]` to **`[shell]`**, alongside `[qemu]` and `[guest]`.

Code comments and project documents stay in Italian for now -- subproject C -- and
`README.md` states that to newcomers.

### The Three Things That Day Taught Us, Worth Remembering Beyond It

**A literal search does not find strings assembled by the log.** Four leftovers
were found only by **reading the window** after launch: `dpi_esito()` and
`variante_manca_testo()` compose their text elsewhere and reach the log as `%s`.
No grep/sieve could see them.

**A forgotten file leaves no leftovers in the sources you inspect: it leaves them in the binary.**
`winq-input.c` was not on the plan's list, and it surfaced only by searching for Italian inside
`habumi-qemu.exe` after the first rebuild.

**A protocol token must be changed on both sides or on neither.** `tocco` was not just the
profile format: it was also the word the shell sends on the pipe and that `winq` compares against.
Changing only one side would have broken learn mode **with no error**.


## The OMX Lines: Noise That Is Not a Fault

Looking at the log of a fresh install, one line in five said
the exact same thing:

```
hwservicemanager: Since android.hardware.media.omx@1.0::IOmxStore is not registered,
                  trying to start it as a lazy HAL
init: Could not find service hosting interface
      android.hardware.media.omx@1.0::IOmxStore
```

**431 times in seven minutes.** Twenty percent of everything the guest has to say.

### Who Does It, and Why It Never Stops

The chain, measured rather than inferred:

1. `mediaserver` (pid 365) calls `getService()` on `android.hardware.media.omx@1.0::IOmxStore`.
2. `hwservicemanager` does not have it registered and asks `init` to start it as a *lazy HAL*,
   by writing `ctl.interface_start`.
3. `init` searches for whoever hosts that interface, finds nothing, and writes that to serial.
4. `HidlServiceManagement`, inside `mediaserver`, waits **one second** and retries. Forever.

The loop is designed that way: `getService()` in HIDL is blocking and retries until the service
appears. Nobody stops it because nobody declares that the service will never exist.

### Why the HAL Is Not There, and Why It Is Fine

It is not missing by our mistake. In Waydroid `arm64_only`'s `vendor.img`, **no binary exists**
in `/vendor/bin/hw/` offering OMX, and **no `.rc`** starts it: the image is *Codec2-only*,
which on Android 13 is the upstream-recommended path. OMX is the older interface.

The three measurements that say it is harmless:

| item | value |
|---|---|
| `mediaserver` CPU in this wait | 0.0% |
| `hwservicemanager` CPU | 0.0% |
| Active media services | all six, including `media.swcodec` |
| `debug.stagefright.ccodec` | empty, i.e., Codec2 active by default |

Codecs work. An app decoding a video goes through Codec2 and notices nothing.

### Why We Filter Instead of Fixing

Two root-level paths exist, and both are worse than the problem:

- **Adding the OMX HAL** to vendor: means building and installing a system service
  nobody needs, just so something looking out of habit finds it.
- **Stopping `mediaserver` from looking for it**: means patching a guest system
  service ourselves, for a phenomenon with **no** functional
  consequence. The cure would be more invasive than the disease.

What IS a real problem is the **log**: a tool where one line in five
means nothing is not a tool. Six months from now someone will search in there for a real
fault and find it buried.

### The Filter, and Why It Counts Instead of Hiding

`vm_riga_omx()` in `app/shell/vm.c` recognizes the line by the **exact service name** --
not the word `omx`, so a different message mentioning OMX continues to appear.
Matched lines do not enter the log, but:

- the **first** prints a full explanation, so a reader knows the phenomenon exists;
- every **hundred** after that prints `OMX HAL lookups suppressed so far: N`.

It is not a `grep -v`: it is a declared count. Anyone reading the log knows how many lines were
removed and why.

**The detail that could have broken everything, and did not:** suppressed lines still
count toward `righe++`. That count is what the boot watchdog uses (`VM_RIGHE_SANE`)
to tell whether the guest is talking or hung. If the filter had removed them from the
count as well, a completely healthy guest repeating OMX would have been declared stuck.

### The Proof, on the Clean Install

Copied the new binary into `Habumi-installazione-da-zero` and rebooted:

```
righe [guest] nel registro : 1553
di cui IOmxStore           : 0
[shell] the guest keeps looking for the OMX media HAL, which this vendor image
        does not ship (it is Codec2-only). Harmless: codecs work through Codec2.
        These lines are suppressed from here on and counted.
[shell] OMX HAL lookups suppressed so far: 101
[shell] OMX HAL lookups suppressed so far: 201
[shell] the kernel started (1385 serial lines)
[shell] Android is ready
```

Boot was recognized and `sys.boot_completed` is 1: the watchdog lost nothing.
