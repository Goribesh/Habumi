# Builds everything needed to run the emulator from scratch and leaves a
# self-contained directory in runtime/.
#
# Idempotent: re-running on an already-built tree skips redundant work and
# does not re-apply patches.
#
# What it does NOT do: it does not install or modify MSYS2. If toolchain pieces
# are missing, it stops and prints the pacman command to run so privileged
# changes stay visible to the user.

param(
    [string]$Root    = (Resolve-Path (Join-Path $PSScriptRoot '..\..')),
    [string]$MsysDir = 'C:\msys64',
    [switch]$Rebuild
)

$ErrorActionPreference = 'Stop'

$fork       = Join-Path $Root 'research\winq-virgl'
$patches    = Join-Path $Root 'research\patches'
$runtime    = Join-Path $Root 'runtime'
$bridge     = Join-Path $fork 'builddir\src\libvirglrenderer-1.dll'
$forkUrl    = 'https://github.com/cmspam/winq-emu-virglrenderer.git'
$forkBranch = 'alpha10'

$bash = Join-Path $MsysDir 'usr\bin\bash.exe'
$clangBin = Join-Path $MsysDir 'clangarm64\bin'

function Step($msg) { Write-Host "`n=== $msg" -ForegroundColor Cyan }
function Die($msg)  { Write-Host "STOP: $msg" -ForegroundColor Red; exit 1 }

# --- 1. toolchain ------------------------------------------------------------

Step 'Checking toolchain'

if (-not (Test-Path $bash)) {
    Die @"
MSYS2 missing at $MsysDir. Install it with:

    winget install MSYS2.MSYS2
"@
}

$required = @{
    'clang.exe'                 = 'mingw-w64-clang-aarch64-clang'
    'meson'                     = 'mingw-w64-clang-aarch64-meson'
    'ninja.exe'                 = 'mingw-w64-clang-aarch64-ninja'
    'pkgconf.exe'               = 'mingw-w64-clang-aarch64-pkgconf'
    'objdump.exe'               = 'mingw-w64-clang-aarch64-binutils'
    'libepoxy-0.dll'            = 'mingw-w64-clang-aarch64-libepoxy'
    'vulkan-1.dll'              = 'mingw-w64-clang-aarch64-vulkan-loader'
    'libEGL.dll'                = 'mingw-w64-clang-aarch64-angleproject'
    'qemu-system-aarch64.exe'   = 'mingw-w64-clang-aarch64-qemu'
}

$missing = @()
foreach ($file in $required.Keys) {
    # meson is a script without an extension: match with and without .exe
    $hit = @(Get-ChildItem -Path $clangBin -Filter "$file*" -ErrorAction SilentlyContinue)
    if (-not $hit) { $missing += $required[$file] }
}
if ($missing.Count -gt 0) {
    $pkgs = ($missing | Sort-Object -Unique) -join ' '
    Die @"
Missing MSYS2 packages. In the CLANGARM64 shell run:

    pacman -S --needed $pkgs
"@
}

$env:MSYSTEM = 'CLANGARM64'
$env:CHERE_INVOKING = '1'
$clangVer = (& $bash -lc "clang --version | head -1")
$clangTgt = (& $bash -lc "clang --version | sed -n 's/^Target: //p'")
"clang : $clangVer"
"target: $clangTgt"
if ($clangTgt -notmatch 'aarch64') {
    Die "clang does not target aarch64: the build would be emulated."
}

# --- 2. bridge sources -------------------------------------------------------

Step 'Graphics bridge sources'

if (-not (Test-Path (Join-Path $fork 'meson.build'))) {
    "cloning $forkUrl branch $forkBranch"
    git clone --branch $forkBranch --depth 1 $forkUrl $fork
    if ($LASTEXITCODE -ne 0) { Die "clone failed" }
} else {
    "already present: $fork"
}

$forkCommit = (git -C $fork rev-parse --short HEAD)
$forkRef    = (git -C $fork branch --show-current)
"branch $forkRef commit $forkCommit"

# --- 3. patches --------------------------------------------------------------

Step 'Third-party source patches'

# Required: without the first patch clang 22 fails to compile; without the
# second patch every THREAD_SYNC path (passed automatically by QEMU) fails.
foreach ($p in (Get-ChildItem $patches -Filter '*.patch' | Sort-Object Name)) {
    # --reverse --check succeeds only if already applied (idempotent check).
    git -C $fork apply --reverse --check $p.FullName 2>$null
    if ($LASTEXITCODE -eq 0) {
        "  $($p.Name): already applied"
        continue
    }
    git -C $fork apply --check $p.FullName 2>$null
    if ($LASTEXITCODE -ne 0) {
        Die "$($p.Name) neither applies nor appears applied. Unexpected tree state."
    }
    git -C $fork apply $p.FullName
    if ($LASTEXITCODE -ne 0) { Die "failed to apply $($p.Name)" }
    "  $($p.Name): applied"
}

# --- 4. bridge build ---------------------------------------------------------

Step 'Building bridge'

$buildDir = Join-Path $fork 'builddir'
if ($Rebuild -and (Test-Path $buildDir)) {
    "removing $buildDir (-Rebuild)"
    Remove-Item -Recurse -Force $buildDir
}

$uFork = (& $bash -lc "cygpath -u '$fork'").Trim()
if (-not (Test-Path (Join-Path $buildDir 'build.ninja'))) {
    & $bash -lc "cd '$uFork' && meson setup builddir -Dvenus=true -Dvideo=true -Dtests=false -Dbuildtype=release"
    if ($LASTEXITCODE -ne 0) { Die "meson setup failed" }
}
& $bash -lc "cd '$uFork' && ninja -C builddir"
if ($LASTEXITCODE -ne 0) { Die "build failed" }

if (-not (Test-Path $bridge)) { Die "build did not produce $bridge" }

. (Join-Path $Root 'research\scripts\env-check.ps1')
$arch = Get-BinaryArch $bridge
"bridge: $bridge [$arch]"
if ($arch -ne 'ARM64') { Die "bridge is not ARM64 ($arch)" }

# --- 5. self-contained runtime -----------------------------------------------

Step 'Assembling runtime'

python (Join-Path $PSScriptRoot 'assemble_runtime.py') `
    --msys $MsysDir --bridge $bridge --out $runtime
if ($LASTEXITCODE -ne 0) { Die "runtime assembly failed" }

# --- 6. verification ---------------------------------------------------------

Step 'Verifying runtime'

$qemu = Join-Path $runtime 'bin\qemu-system-aarch64.exe'
$ver = (& $qemu --version | Select-Object -First 1)
"qemu  : $ver"

$accel = (& $qemu -accel help) -join ' '
if ($accel -notmatch 'whpx') { Die "this qemu lacks the whpx accelerator" }
"accel : whpx present"

$venus = (& $qemu -device virtio-gpu-gl-pci,help 2>&1) -join "`n"
if ($venus -notmatch 'venus=') { Die "virtio-gpu-gl-pci does not expose venus=" }
"venus : option present"

Write-Host "`nREADY." -ForegroundColor Green
@"
Self-contained runtime in: $runtime
  bin\qemu-system-aarch64.exe   native ARM64 qemu, whpx, venus
  bin\libvirglrenderer-1.dll    our bridge, Venus and Win32 shim
  share\qemu\                   firmware and data

Quick test (requires an ARM64 guest image):
  runtime\bin\qemu-system-aarch64.exe -M virt -accel whpx -cpu host -m 3072 -smp 4 ``
    -bios runtime\share\qemu\edk2-aarch64-code.fd ``
    -device virtio-gpu-gl-pci,venus=on,blob=on,hostmem=256M ``
    -display egl-headless -cdrom <image.iso> -serial stdio
"@
