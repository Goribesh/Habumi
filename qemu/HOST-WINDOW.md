# host-window: the `-display winq` backend

A QEMU display backend written for this project that presents Android guest
frames in a native Windows ARM64 Win32 window and translates touch, keyboard,
and mouse input into events Android accepts.

Sources live in `qemu/ui-winq/` and are integrated into the QEMU tree by
`qemu/scripts/apply-winq-patches.sh`.

## Why it exists

Android already booted, reached the launcher, and rendered on the Adreno X1-85
through the virglrenderer bridge. However, QEMU's window used the SDL backend,
and **SDL does not deliver touch events to the guest**. Measured with `getevent`
inside the guest:

| Event | Count | Outcome |
|---|---|---|
| `EV_ABS ABS_X` / `ABS_Y` | 864 / 952 | reach the kernel |
| `EV_KEY BTN_LEFT` | 84 | arrives |
| `EV_KEY BTN_TOUCH` | **0** | never sent |

Android classifies a device with absolute axes by the presence of `BTN_TOUCH`,
and any matching input mapper requires that event to know a finger is down.
Observed result: clicks registered, cursor frozen.

**The bug was not in QEMU.** `hw/input/virtio-input-hid.c:34` already maps
`[INPUT_BUTTON_TOUCH] = BTN_TOUCH`, and `virtio_multitouch_init` (lines
506-509) declares `ABS_MT_SLOT`, `ABS_MT_TRACKING_ID`, and
`ABS_MT_POSITION_X/Y`. **SDL simply never called that path.** The missing piece
was on our side, and this backend is that piece.

## What works, and with what evidence

| Capability | Evidence |
|---|---|
| Android boots to the launcher in our window | `sys.boot_completed=1`, `QuickstepLauncher` focused, launcher captured |
| Presentation without SDL | `frame 1 (2D surface)` → `frame 10, 100 (scanout)`: both paths in the right order |
| Bridge texture usable without copies | `glIsTexture=1`, FBO `COMPLETE`, `glGetError=0x0` — measured after draining the error queue |
| **Touch** | **37 `BTN_TOUCH` down and 37 up**, balanced, with a real finger on Surface Pro 11 |
| **Keyboard** | Correct letters and arrow keys, verified on a physical keyboard |
| Coordinate mapping | 27 test cases, including the draw/touch invariant |
| `-display sdl` still works | Re-verified on the committed binary: retains `D3D12 … ES 3.1` |

## How to build

QEMU must be built from source: a display backend lives inside QEMU and cannot
be added to the pacman package binary.

```bash
# 1. QEMU 11.0.3 from source in MSYS2 CLANGARM64. See qemu/QEMU-BUILD.md
#    for the pitfalls: --disable-tests does not exist, three path options are
#    required, and tar extraction fails without the exclusions.
bash qemu/scripts/build-qemu.sh

# 2. Apply our sources/patches and rebuild. Requires git, so run in Git Bash.
bash qemu/scripts/apply-winq-patches.sh

# 3. Assemble the binary into runtime/. Declares which binary it packages.
#    --bridge and --out are required: build-all.ps1 normally passes them.
python guest/scripts/assemble_runtime.py --bridge <bridge-dir> --out runtime
```

If you only changed one of our files and the patch set is already applied:

```bash
cp qemu/ui-winq/winq*.c qemu/ui-winq/winq*.h "$HOME/qemu-11.0.3/ui/"
MSYSTEM=CLANGARM64 /c/msys64/usr/bin/bash.exe -lc \
  "ninja -C $HOME/qemu-11.0.3/build qemu-system-aarch64.exe -j 10"
```

Incremental `ninja` on a single file takes a few seconds; from scratch, 112 s
with `-j 10`.

## How to test

```bash
powershell -NoProfile -ExecutionPolicy Bypass -File "guest\scripts\start-android.ps1"
```

Defaults are `-Eseguibile auto` (our binary if present) and `-Display auto`
(which selects `winq`). The script prints what it chose. For an A/B comparison:

```bash
powershell -NoProfile -ExecutionPolicy Bypass -File "guest\scripts\start-android.ps1" `
  -Eseguibile runtime/bin/qemu-system-aarch64.exe -Display sdl
```

### Verify touch

```bash
adb connect 127.0.0.1:5555
adb -s 127.0.0.1:5555 shell 'nohup timeout 60 getevent -t > /data/local/tmp/ev.txt 2>&1 &'
# Touch the window: press, drag, RELEASE. WAIT for getevent to exit, then read:
adb -s 127.0.0.1:5555 shell 'grep -c " 0001 014a 00000001" /data/local/tmp/ev.txt'
adb -s 127.0.0.1:5555 shell 'grep -c " 0001 014a 00000000" /data/local/tmp/ev.txt'
```

**Both** counts must be greater than zero. Counting only `BTN_TOUCH` lines is
not enough: `console_handle_touch_event` is asymmetric, so without our
compensation you would only see `1`s — looking like a pass until a drag never
terminates.

Without fingers, `qemu/scripts/inietta-tocco.ps1` injects **synthetic**
touches and labels itself accordingly.

## Pitfalls and their symptoms

Every item below was measured on this machine. The symptom is listed first
because that is what you see before knowing the cause.

**`getevent` buffers output.** Reading the file while it runs undercounts. Read
it **after** it exits. Symptom: a full recording reported as "zero events".

**Stale logs mislead.** `guest/logs/serial.log` and `qemu-stderr.log` remain
after the VM exits. Symptom: a two-hour-old `boot_completed` mistaken for the
current run. Delete them before each test or check their mtime.

**The pointing device must match the backend.** `virtio-mouse` declares
`MASK_BTN` without `MASK_MTT`; `virtio-multitouch` does the reverse for `REL`.
QEMU **does not warn** when an event has no handler: `qemu_input_find_handler`
(`ui/input.c:101-122`) silently drops it. Symptom with the wrong device: the
guest receives `BTN_TOUCH` with **no positions** — Android knows a finger is
down but not where. Measured: 398 events delivered to `virtio-mouse-device`,
zero to the missing multitouch device. The launcher handles this with
`-Puntatore auto`.

**The keymap table is `atset1`, not `win32`.** In keycodemapdb, "win32" means
**virtual-key codes** (VK), not scan codes. Symptom: pressing `M` delivers `2`,
because `0x32` is both the scan code for `M` and `VK_2`.

**Extended keys use the `0xe000` prefix, not bit `0x80`.** In `atset1`,
extended keys are `[0xe048] = UP`, `[0xe053] = DELETE`, and the table has
**zero entries** between `0x80` and `0xff`. Symptom with `0x80`: arrow keys
vanish silently.

**Precision touchpads generate phantom touches.** `PT_TOUCHPAD` and `PT_MOUSE`
flow through the same `WM_POINTER*` messages as fingers with
`POINTER_FLAG_INCONTACT` set. Symptom: Android moving on its own and erratic
scrolling as the phantom fights the real finger. The `PT_TOUCH`/`PT_PEN` filter
in `winq-window.c` excludes them — mouse-as-touch therefore uses a **separate**
path (`WM_LBUTTON*`), not `EnableMouseInPointer`.

**A measurement from a non-DPI-aware process is not a measurement.** Because
`winq` declares `PER_MONITOR_AWARE_V2`, the window receives physical pixels,
while a non-aware external process sees virtualized space: measured here,
`GetSystemMetrics` reports `1440x960` to a non-aware process and `2880x1920` to
a per-monitor-v2 process simultaneously. A non-aware capture script therefore
produces a misleading "black window". `inietta-tocco.ps1` and
`verifica-dpi.ps1` declare awareness **before** reading geometry.

**`AdjustWindowRect` lies inside a per-monitor-aware process.** It computes
border thickness from the system DPI captured at **process startup**, which is
stale in a per-monitor-v2 process. Replaced with `AdjustWindowRectExForDpi` and
`GetDpiForWindow`. Symptom if reverted: after rotation, client size mismatches
and black bars or clipping appear — visible only after rotating, not at boot.

**Pump messages first.** The order in `.dpy_refresh` is `winq_pump_messages` →
`graphic_hw_update` → `winq_present_frame`, so input enters the virtio queue
before the guest draws. Measured cost: a flag raised now shows up on the next
tick (~30 ms on resize).

**`WM_PAINT` must be validated.** Without `BeginPaint`/`EndPaint`, the message
stays queued and `PeekMessage` fetches it forever, spinning the pump.

## Open/resolved issues

**The guest gets OpenGL ES 3.1: resolved.** Until July 30 it stayed at ES 2.0
because virglrenderer requests **desktop** GL contexts and ANGLE only provides
GLES, so every request failed with `EGL_BAD_MATCH`. The fix is a host **WGL**
context (`OPENGL32.dll` → OpenGLOn12 → D3D12), exposing `4.6 (Core Profile)` on
this machine. It is now the default; `WINQ_GL=angle` selects the old path
(34 ms median vs 5 ms, and 318 vs 535 glmark2 score).

## Windows modal loop froze the VM — resolved

**Current state: the window lives on its own thread, so no modal loop can stall
QEMU's main loop.**

| Test | Before | After |
|---|---|---|
| Baseline, no gesture | 250 samples, zero gaps | 149 samples, zero gaps > 300 ms, worst 246 ms |
| Border held | **one 23,848 ms gap** | 367 samples, two gaps (356 and 314 ms), worst **356 ms** |
| Moving the window | one 11,029 ms gap | **user-observed**: no longer stalls (no numeric stream) |

**Verification limits.** During the border test, the hold was **brief**, not a
full 60 seconds: the row shows no freeze-like stall, not a full-minute drag.
The two residual gaps sit near the idle worst case, suggesting sampling noise,
though they are close to the threshold. The strongest evidence is direct
observation: dragging the entire window no longer freezes the guest.

**The code lives in two files.** `winq-window.c` owns the window and its
thread; its `wndproc` calls **nothing** in QEMU — it translates each message
into a record and enqueues it (`winq-queue.h`). `winq-loop.c` runs everything
on QEMU's main loop and is the only place those records become QEMU calls.

**THE RULE NOT TO BREAK: from the main loop to the window, POST, never SEND.**
`SetWindowPos` delivers `WM_SIZE` **synchronously** to the owning thread:
calling it from the main loop while that thread is in a modal loop deadlocks
waiting for it — recreating the freeze on the **rotation** path. Hence
`WINQ_MSG_DIMENSIONA`. Queries (`GetClientRect`, `GetDpiForWindow`, `GetDC`) do
not pass through the owner's queue and do not block.

**Measured BEFORE writing the code** (`qemu/probe/sonda-thread.c`):
`SwapBuffers` called from the thread owning the GL context does **not** wait
for the window-owning thread while it is inside a modal loop — worst 11.6 ms
across 1,772 samples taken with that thread stalled.

---

### Original measurement (kept because it explains why the fix matters)

An `adb shell` stream printed GUEST time every 200 ms. Whenever QEMU's main loop
stalled, nothing serviced virtio and the stream paused; gaps between timestamps
measure how long the guest went **unserved**.

| Gesture | Result |
|---|---|
| None (baseline, 50 s) | 250 samples, **zero gaps**, all < 300 ms |
| Dragging and holding the **border** | **one 23,848 ms gap** across 276 samples |
| **Moving** the window by the title bar | **one 11,029 ms gap** across 418 samples |
| System menu | **unattributed**: two sub-second gaps, same band as six idle gaps |

**Root cause:** `winq_tick` ran on QEMU's **main loop**. When the user grabbed
a border or title bar, Windows entered a modal loop inside `DefWindowProc` **on
the same thread**, stalling the main loop and holding the BQL.

**Three remedies evaluated:**
- **`WM_ENTERSIZEMOVE` + `SetTimer`:** redraws during the modal loop, but does
  **not** run QEMU's main loop, leaving virtio unserved.
- **Reimplementing move/resize manually** (`WM_NCLBUTTONDOWN`, `SetCapture`,
  `SetWindowPos`): avoids the modal loop, but loses Aero Snap, double-click
  maximize, and keyboard resizing.
- **Dedicated window thread:** addresses the root cause. **Chosen**, while the
  GL context stays on QEMU's main loop and the window thread only pumps and
  translates messages.

**Hypothesis to watch (unverified):** losing real time in tens-of-seconds
blocks can trip Android's Watchdog on `system_server` (60 s deadline). If
`system_server` still dies after this fix, this cause is ruled out. Note that
Watchdog kills log `WATCHDOG KILLING SYSTEM PROCESS` ("blocked in handler on"),
whereas the three recorded deaths logged `FATAL EXCEPTION IN SYSTEM PROCESS`
from an uncaught binder `RuntimeException`. Whether the full `crash` buffer was
read in those three cases is unrecorded, so it remains open.

**Resize lag and input bursts (fixed by the dedicated 5 ms tick).** QEMU calls
`.dpy_refresh` every `GUI_REFRESH_INTERVAL_DEFAULT` = 30 ms, batching queued
`WM_POINTERUPDATE` events together. Measured with `getevent` between
consecutive `SYN_REPORT`s on a real finger before the fix:

```
+35.3  +38.4  +28.4  +22.4  +27.8 ms     refresh cycle
+0.1   +0.0   +0.0   +0.0   +0.0  ms     zero-gap bursts
```

Android computes fling velocity from inter-sample intervals: zero-gap samples
produce indeterminate velocity and no inertia.

Fix: a dedicated **5 ms** timer (`WINQ_PERIODO_MS`, range 1–30) armed with
`timer_new_ms(QEMU_CLOCK_REALTIME, ...)` on the **main loop** — matching
`gui_update` in `gui_setup_refresh` (`ui/console.c:108-124`). With a 40-step
synthetic drag: one initial `+0.1`, then regular spacing, **40 steps → 40
`SYN_REPORT`s**, 39 positions, zero merges or drops.

**Remaining unmeasured gap:** real-finger cadence. The synthetic injector emits
at ~30 ms on its own, so a long continuous finger drag logged via `getevent` is
still needed to confirm cadence drops toward the 120 Hz digitizer's 8.3 ms.

**First frame after resize / latch that turned off permanently.** ANGLE's
swap-chain convergence retry limit was scoped to the *process* rather than per
*resize*: three mismatched sizes over the process lifetime disabled it forever.
`WM_SIZE` now resets it via `winq_present_nuova_dimensione()`.

**Intermittent guest kernel hang at boot** due to a secondary-vCPU startup race
under WHPX (serial frozen at `[0.000000]` with QEMU alive). Independent of this
backend. `start-android.ps1` detects it by counting serial lines at 16 s and
retries up to three times.

## Declared v1 limits

- **No desktop mouse semantics:** no right-click or wheel here (requires a
  second pointing device; Android merges two virtio devices lacking distinct
  identifiers). The mouse acts as a single finger.
- No screen rotation or multi-display in v1.
- No audio in v1.
- No shell wrapper in v1 (QEMU executable directly).
- **`WM_DPICHANGED` is implemented but untested, even in simulation.**
  `WM_DPICHANGED` passes the suggested `RECT` as a pointer in `lParam`, which
  Windows does not marshal across processes. Simulating it externally would
  require test hooks in production code or `VirtualAllocEx` +
  `WriteProcessMemory` into a live QEMU process with `cache=writeback`. The
  handler in `winq_wndproc` applies the suggested rectangle via `SetWindowPos`
  and flows through the verified `WM_SIZE` path. Any issue will show up
  immediately when moving across monitors with different DPI scaling.

## Files

| File | Responsibility | Thread |
|---|---|---|
| `winq-window.c` | window thread, window, `wndproc`, translates messages to records. **Calls nothing in QEMU** | window |
| `winq-loop.c` | `DisplayChangeListener`, queue draining, heartbeat, paced presentation, shell pipe, refresh announcement, resolution | main |
| `winq-queue.c` | lock-free/synchronized queue between both threads (zero QEMU includes; testable standalone) | both |
| `winq-present.c` | GL context (`DisplayGLCtxOps`), scanout texture and 2D presentation | main |
| `winq-wgl.c` | desktop OpenGL host context | main |
| `winq-input.c` | touch and keyboard translation, `BTN_TOUCH` compensation | main |
| `winq-coord.c` | pure window→guest coordinate mapping (testable standalone) | main |
| `winq.h` | shared state and the boundary functions between window and loop threads | |

`winq-coord.c` includes neither QEMU nor Windows headers and must stay pure so
it remains testable in isolation.

## References

- `qemu/QEMU-BUILD.md` — building QEMU from source and its pitfalls
