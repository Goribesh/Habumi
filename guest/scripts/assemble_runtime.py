"""Assembles a self-contained runtime directory with QEMU and its dependencies.

Why this is needed: QEMU imports `libvirglrenderer-1.dll` by name and Windows
searches the executable directory before PATH, so there is no environment
variable to swap the bridge. Copying into `C:\\msys64\\clangarm64\\bin` would
mutate a pacman-managed install and be wiped on `pacman -Syu`.

This script copies QEMU and the transitive closure of its MSYS2 DLLs into a
separate directory, then drops our `libvirglrenderer-1.dll` on top. MSYS2 stays
untouched. Only DLLs found in `clangarm64/bin` are copied; system DLLs
(`KERNEL32`, `d3d11`, `api-ms-win-crt-*`) are never redistributed.
"""
from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
from collections import deque
from pathlib import Path

DLL_NAME = re.compile(r"DLL Name:\s*(\S+)")

# Loaded at runtime via LoadLibrary, so invisible to objdump: no PE import
# table names them, yet QEMU segfaults as soon as `-display egl-headless`
# creates a context without them.
#
# libepoxy resolves EGL and GLES by name at runtime. On this platform ANGLE
# (mingw-w64-clang-aarch64-angleproject) provides them, translating GLES to
# D3D11 on Adreno without requiring Mesa d3d12.
RUNTIME_LOADED = [
    "libEGL.dll",
    "libGLESv2.dll",
]


def imports_of(objdump: Path, pe: Path) -> list[str]:
    out = subprocess.run([str(objdump), "-p", str(pe)],
                         capture_output=True, text=True, errors="replace")
    if out.returncode != 0:
        raise SystemExit(f"objdump failed on {pe}:\n{out.stderr[-800:]}")
    return DLL_NAME.findall(out.stdout)


def collect(objdump: Path, roots: list[Path], search: Path) -> list[Path]:
    """Transitive closure of dependencies present in `search`."""
    # Import table names do not guarantee casing (`MFPlat.DLL`, `KERNEL32.dll`):
    # index in lowercase or a real dependency looks like a system DLL.
    available = {p.name.lower(): p for p in search.glob("*.dll")}

    found: dict[str, Path] = {}
    queue: deque[Path] = deque(roots)
    seen: set[str] = set()

    while queue:
        pe = queue.popleft()
        for name in imports_of(objdump, pe):
            key = name.lower()
            if key in seen:
                continue
            seen.add(key)
            dep = available.get(key)
            if dep is None:
                continue          # System DLL: do not redistribute
            found[key] = dep
            queue.append(dep)

    return sorted(found.values())


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--msys", type=Path, default=Path(r"C:\msys64"))
    ap.add_argument("--bridge", type=Path, required=True,
                    help="libvirglrenderer-1.dll built by this project")
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--target", default="qemu-system-aarch64.exe")
    ap.add_argument("--also", nargs="*", default=["qemu-img.exe"],
                    help="additional executables to include if present")
    ap.add_argument(
        "--qemu-build", type=Path, default=None,
        help="ninja build dir of source-built QEMU with qemu/ui-winq, e.g. "
             r"C:\msys64\home\<user>\qemu-11.0.3\build. If --target exists "
             "there, it is used instead of pacman's qemu-system-aarch64.exe "
             "(only ours supports -display winq). Default: "
             r"<msys>\home\%USERNAME%\qemu-11.0.3\build.")
    ap.add_argument("--vulkan-icd", type=Path, default=None,
                    help="directory with a Vulkan ICD (.json manifest + DLL)")
    args = ap.parse_args()

    bin_dir = args.msys / "clangarm64" / "bin"
    objdump = bin_dir / "objdump.exe"
    for p in (bin_dir, objdump):
        if not p.exists():
            raise SystemExit(f"not found: {p}")

    # Prefer source-built QEMU (with -display winq) over pacman's binary, and
    # log explicitly which one is packaged so a missing winq backend is never
    # discovered silently later.
    qemu_build = args.qemu_build
    if qemu_build is None:
        utente = os.environ.get("USERNAME", "")
        qemu_build = args.msys / "home" / utente / "qemu-11.0.3" / "build"

    nostro = qemu_build / args.target
    pacman = bin_dir / args.target
    if nostro.exists():
        exes = [nostro]
        print(f"qemu binary: SOURCE-BUILT ({nostro})")
    elif pacman.exists():
        exes = [pacman]
        print(f"qemu binary: PACMAN ({pacman}) -- "
              f"source-built binary not found in {qemu_build}. "
              f"This runtime will NOT have -display winq.")
    else:
        raise SystemExit(
            f"no {args.target} found in {qemu_build} or {bin_dir} "
            f"(is mingw-w64-clang-aarch64-qemu installed?)")

    for name in args.also:
        cand = bin_dir / name
        if cand.exists():
            exes.append(cand)

    if not args.bridge.exists():
        raise SystemExit(f"bridge not found: {args.bridge}\n"
                         f"Run research/scripts/build-virgl.ps1 first")

    # Include runtime-loaded DLLs as search roots so their own deps are copied.
    extra_roots = []
    for name in RUNTIME_LOADED:
        cand = bin_dir / name
        if cand.exists():
            extra_roots.append(cand)
        else:
            print(f"WARNING: {name} missing in {bin_dir}. "
                  f"Install mingw-w64-clang-aarch64-angleproject.")

    deps = collect(objdump, exes + extra_roots, bin_dir)
    deps = sorted(set(deps) | set(extra_roots))

    out_bin = args.out / "bin"
    out_bin.mkdir(parents=True, exist_ok=True)
    for src in exes + deps:
        shutil.copy2(src, out_bin / src.name)

    # Copy our bridge AFTER the closure so it overrides MSYS2's stock DLL.
    shutil.copy2(args.bridge, out_bin / "libvirglrenderer-1.dll")

    # QEMU data files (firmware, keymaps, option ROMs).
    share_src = args.msys / "clangarm64" / "share" / "qemu"
    share_dst = args.out / "share" / "qemu"
    if share_src.is_dir():
        if share_dst.exists():
            shutil.rmtree(share_dst)
        shutil.copytree(share_src, share_dst)

    # Optional explicit Vulkan ICD fallback (manifest .json + DLL).
    icd_note = "none"
    if args.vulkan_icd and args.vulkan_icd.is_dir():
        icd_dst = args.out / "vulkan"
        if icd_dst.exists():
            shutil.rmtree(icd_dst)
        shutil.copytree(args.vulkan_icd, icd_dst)
        manifests = sorted(icd_dst.glob("*.json"))
        icd_note = ", ".join(m.name for m in manifests) if manifests else \
                   "WARNING: no .json manifest in directory"

    total = sum(f.stat().st_size for f in args.out.rglob("*") if f.is_file())
    print(f"executables : {len(exes)}")
    print(f"dependencies: {len(deps)} DLLs from clangarm64/bin")
    print(f"bridge      : {args.bridge}")
    print(f"qemu data   : {'copied' if share_src.is_dir() else 'MISSING'}")
    print(f"Vulkan ICD  : {icd_note}")
    print(f"total       : {total / 1e6:.1f} MB in {args.out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
