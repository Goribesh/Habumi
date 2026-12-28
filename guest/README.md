# Phase 1 — build and run layout

Everything needed to build and run the stack is invoked with a single command:

```powershell
powershell -ExecutionPolicy Bypass -File guest\scripts\build-all.ps1
```

It is idempotent. If part of the toolchain is missing, it stops and prints the
`pacman` command to run instead of installing silently, because those commands
require elevation and should be visible.

## What it produces

```
runtime/                        self-contained, regenerable, git-ignored (~470 MB)
├── bin/
│   ├── qemu-system-aarch64.exe native ARM64 QEMU 11.0.3, whpx + venus
│   ├── libvirglrenderer-1.dll  our bridge: Venus + Win32 shim
│   └── *.dll                   runtime dependencies from clangarm64/bin
├── share/qemu/                 firmware (edk2-aarch64-code.fd), keymaps, ROMs
└── vulkan/                     dzn ICD: host Vulkan driver fallback
```

**Why our own directory instead of the MSYS2 installation.** QEMU imports
`libvirglrenderer-1.dll` by name, and Windows searches the executable directory
before `PATH`: there is no environment variable to swap the bridge. During early
probes we copied the DLL into `C:\msys64\clangarm64\bin` (managed by pacman),
where the next `pacman -Syu` would overwrite it and every other QEMU user would
see our bridge. `assemble_runtime.py` instead copies QEMU and its dependency
closure into `runtime/`, leaving MSYS2 untouched.

Two subtle details that closure must handle (discovered the hard way):

- **`libEGL.dll` and `libGLESv2.dll` do not appear in any import table.**
  `libepoxy` loads them at runtime with `LoadLibrary`, so `objdump -p` does not
  see them. Without them, QEMU segfaults as soon as `-display egl-headless`
  creates a context. On this platform they come from **ANGLE**, which translates
  GLES to D3D11 — that is why host GL is accelerated on Adreno without needing
  the Mesa d3d12 build in `research/mesa`.
- **The available-DLL index must be built in lowercase.** Import table names do
  not have guaranteed casing (`MFPlat.DLL`, `KERNEL32.dll`): a case-sensitive
  lookup makes a real dependency look like a system DLL and skips copying it.

## External dependencies

| Item | Location | Why not in repo |
|---|---|---|
| Toolchain and QEMU | MSYS2 CLANGARM64 | system packages, ~1 GB |
| Bridge sources | `research/winq-virgl/` (clone of `winq-emu-virglrenderer` branch `alpha10`) | third-party; our changes live in `research/patches/` and are tracked |
| Host Vulkan ICD | `research/mesa/dzn/` | downloaded by `research/scripts/get-mesa.ps1` |
| Guest images | `guest/images/` | large and re-downloadable |

The patches in `research/patches/` are **not optional**:

- `0001` — `impl_tss_dtor_invoke()` is declared K&R-style and clang 22 promotes
  `-Wstrict-prototypes` to an error under virglrenderer meson's
  `-Werror=pedantic`. Without it, compilation fails.
- `0002` — `create_eventfd` on Windows could never succeed, and QEMU hits that
  path automatically. Without it, every Venus context fails.

## Driving a guest

`guest/scripts/guest_console.py` runs QEMU and drives its serial console by
reading output rather than sending commands on fixed timers. Scenarios are
directive files; paths are relative to the repository root.

```powershell
python guest\scripts\guest_console.py guest\scripts\probe-venus.scenario `
    --qemu runtime\bin\qemu-system-aarch64.exe --log guest\logs\venus.log
```

Each step reports elapsed time, and a step that misses its timeout prints the
last lines received. That shows *where* things stalled without waiting for the
sum of all timeouts: Alpine boot measured 23.7 s versus the 65 s previously
waited blindly.

Included scenarios:

| File | Question answered |
|---|---|
| `probe-venus.scenario` | Does the Venus chain reach dzn? |
| `probe-venus-debug.scenario` | Which ICD does the guest loader find and how does it reply? |
| `probe-gl-chain.scenario` | Is the OpenGL chain accelerated? |
| `probe-dri-inventory.scenario` | Which DRI drivers does the guest have? |
| `probe-virgl-why.scenario` | Why is the virgl driver missing? |

## Parameters that are not arbitrary

- **`hostmem` no higher than 256M.** `blob=on` requires `hostmem`, but with
  `hostmem=512M` guest firmware finds no block device (`map: No mapping found`):
  the BAR does not fit in the `virt` machine's PCI MMIO window and blocks
  mapping other devices. Measured on this machine; at 256M the guest boots.
- **`VK_DRIVER_FILES` must not be set**, counterintuitively.
  `HKLM\SOFTWARE\Khronos\Vulkan\Drivers` is empty, making it look like the
  loader needs an explicit ICD. In reality drivers on this machine register
  **per device**: by default the loader exposes three devices, including the
  Adreno with the **native Qualcomm** driver (Vulkan 1.3.295, 147 extensions)
  and two dzn devices (1.2.350). Forcing a dzn manifest — ours or the system's
  — makes `vkCreateInstance` fail with `-1` on the host, verified outside QEMU.

  `runtime/vulkan/` remains in the runtime as an explicit fallback, not the
  default.

- **`WINQ_DEVICE_EXCLUDE=Direct3D12` is required on this machine.** Of the three
  host devices, both dzn devices hang indefinitely in `vkDeviceWaitIdle` when the
  guest destroys the device, and any guest enumerating all devices (such as
  `vulkaninfo`) hangs forever. The native Qualcomm driver completes the full
  lifecycle. The bridge also accepts `WINQ_DEVICE_KEEP=<text>` for positive
  selection.

- **`WINQ_DIAG=1` enables bridge diagnostics**, written to
  `%LOCALAPPDATA%\winq-emu\virglrenderer.log`: Venus command names, ring
  batches, device teardown phases, and host devices exposed to the guest. This
  is the only way to see where something stalls inside the renderer — keep it
  off otherwise because it logs one line per command.
- **Never combine `-nographic` with `-display`.** `-nographic` forces the
  display to `none` and overrides earlier options, causing `virtio-gpu-gl-pci`
  to fail with *the display backend does not have OpenGL support enabled*. To
  get both serial console and GL, use `-serial stdio` (or `-serial tcp:` like
  `guest_console.py`).
