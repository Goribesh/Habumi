# Launches Android directly in a window without the shell wrapper.
# SUPERSEDED BY runtime/bin/Habumi.exe (see app/SHELL.md).
# Kept for isolating shell bugs from QEMU bugs and exercising the shell-less
# fallback path (winq falls back to qmp_quit when the close event is absent).
# Warning: closing the window here is a HARD shutdown on cache=writeback data.
#
# ASCII only: PowerShell 5.1 reads BOM-less .ps1 files as ANSI, so accented
# characters break the parser.

param(
    [string]$Log = "guest\logs\serial.log",
    # Pointing device exposed to the guest:
    #   auto       -> multitouch for winq, mouse for sdl (required; mismatch
    #                 causes QEMU to drop events silently in ui/input.c:101-122)
    #   mouse      -> virtio-mouse-pci (relative coords; SDL captures cursor)
    #   multitouch -> virtio-multitouch-pci (ABS_MT_* + BTN_TOUCH; required by winq)
    #   tablet     -> virtio-tablet-pci (measured non-working: lacks BTN_TOUCH)
    [ValidateSet("auto", "mouse", "multitouch", "tablet")]
    [string]$Puntatore = "auto",
    [switch]$Monitor,
    [int]$MonitorPort = 55555,
    # "auto" prefers runtime/bin/habumi-qemu.exe, else qemu-system-aarch64.exe.
    # Actual winq support is probed from the binary via "-display help".
    [string]$Eseguibile = "auto",
    # "auto" chooses winq when supported by the binary, otherwise sdl.
    [ValidateSet("auto", "sdl", "winq")]
    [string]$Display = "auto"
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
Set-Location $root

# Stop any stale adb server holding the forwarded port. Neutralize
# $ErrorActionPreference because PowerShell 5.1 turns native stderr (printed
# when no server is running) into a terminating error.
$adb = "$env:LOCALAPPDATA\Android\Sdk\platform-tools\adb.exe"
if (Test-Path $adb) {
    $vecchia = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    & $adb kill-server 2>&1 | Out-Null
    $ErrorActionPreference = $vecchia
}

Get-Process qemu-system-aarch64 -ErrorAction SilentlyContinue | ForEach-Object {
    Stop-Process -Id $_.Id -Force
}
Start-Sleep -Seconds 3

$monitorArg = "none"
if ($Monitor) {
    $occupata = (Get-NetTCPConnection -LocalPort $MonitorPort -ErrorAction SilentlyContinue) -ne $null
    if ($occupata) {
        Write-Output "port $MonitorPort in use: monitor disabled"
    } else {
        $monitorArg = "telnet:127.0.0.1:$MonitorPort,server=on,wait=off"
        Write-Output "QEMU monitor on telnet 127.0.0.1 $MonitorPort"
    }
}

if ($Eseguibile -eq "auto") {
    $Eseguibile = if (Test-Path "runtime/bin/habumi-qemu.exe") {
        "runtime/bin/habumi-qemu.exe"
    } else {
        "runtime/bin/qemu-system-aarch64.exe"
    }
}

# Query the binary itself via "-display help" instead of matching filenames
# (assemble_runtime.py keeps the stock qemu-system-aarch64.exe name).
$haWinq = $false
if (Test-Path $Eseguibile) {
    $vecchia = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    $backend = & $Eseguibile -display help 2>&1 | Out-String
    $ErrorActionPreference = $vecchia
    $haWinq = $backend -match '(?m)^\s*winq\s*$'
} else {
    Write-Output "STOP: $Eseguibile does not exist."
    exit 1
}

if ($Display -eq "auto") {
    $Display = if ($haWinq) { "winq" } else { "sdl" }
}
if (($Display -eq "winq") -and (-not $haWinq)) {
    Write-Output "STOP: $Eseguibile does not support -display winq."
    Write-Output "      Supported backends:"
    ($backend -split "`n" | Where-Object { $_ -match '^\S' } | ForEach-Object { "        $_" })
    Write-Output "      Build QEMU with qemu/ui-winq:"
    Write-Output "        bash qemu/scripts/build-qemu.sh"
    Write-Output "        bash qemu/scripts/apply-winq-patches.sh"
    Write-Output "        python guest/scripts/assemble_runtime.py --bridge <bridge> --out runtime"
    Write-Output "      Or pass -Display sdl."
    exit 1
}
Write-Output "executable: $Eseguibile"
Write-Output "display: $Display"

$puntatoreArg = if ($Puntatore -ne "auto") {
    $Puntatore
} elseif ($Display -eq "winq") {
    "multitouch"
} else {
    "mouse"
}
Write-Output "pointer: $puntatoreArg (display $Display)"

$img = "guest/images/android"
# gl=on is required by virtio-gpu-gl-pci regardless of backend
# (hw/display/virtio-gpu-gl.c:127 checks the global display_opengl flag).
$displayArg = if ($Display -eq "winq") { "winq,gl=on" } else { "sdl,gl=on" }

# Single argument string so quoting for -append "..." reaches QEMU intact.
$argomenti = @(
    '-M virt -accel whpx -cpu host -m 6144 -smp 6',
    "-kernel guest/images/kernel-guest-arm64",
    "-initrd $img/initramfs.img",
    '-append "console=ttyAMA0 printk.devkmsg=on androidboot.hardware=waydroid androidboot.selinux=permissive audit=0"',
    "-drive file=$img/system.img,format=raw,if=virtio,readonly=on",
    "-drive file=$img/vendor.img,format=raw,if=virtio,readonly=on",
    "-drive file=$img/data.img,format=raw,if=virtio,cache=writeback,aio=threads",
    "-device virtio-gpu-gl-pci,venus=on,blob=on,hostmem=256M",
    "-device virtio-keyboard-pci",
    # Single pointing device: Android merges two virtio pointing devices lacking
    # distinct IDs, causing cursor motion with clicks landing at screen center.
    "-device virtio-$puntatoreArg-pci",
    # Host port 15555 (not 5555): adb scans 5554-5585 in pairs looking for
    # emulators, creating a bogus offline "emulator-5554" entry and marking
    # 127.0.0.1:5555 offline too. Guest port stays 5555.
    "-netdev user,id=n0,hostfwd=tcp:127.0.0.1:15555-:5555",
    "-device virtio-net-pci,netdev=n0",
    "-display $displayArg",
    "-serial file:$Log",
    "-monitor $monitorArg"
) -join ' '

$env:WINQ_DEVICE_EXCLUDE = "Direct3D12"
$env:WINQ_DIAG = "1"
$errFile = Join-Path $root "guest\logs\qemu-stderr.log"

function Avvia {
    if (Test-Path $Log) { Remove-Item $Log -Force -ErrorAction SilentlyContinue }
    $proc = Start-Process -FilePath $Eseguibile `
                          -ArgumentList $argomenti -PassThru `
                          -RedirectStandardError $errFile
    return $proc
}

$tentativi = 3
for ($t = 1; $t -le $tentativi; $t++) {
    $p = Avvia
    Write-Output "attempt ${t}: QEMU pid $($p.Id)"

    # 16 s distinguishes a healthy boot (>300 serial lines) from a hung WHPX
    # secondary-vCPU startup (<50 lines).
    Start-Sleep -Seconds 16
    $righe = 0
    if (Test-Path $Log) {
        $righe = (Get-Content $Log -ErrorAction SilentlyContinue | Measure-Object -Line).Lines
    }

    if ($p.HasExited) {
        Write-Output "  QEMU exited. Error:"
        if (Test-Path $errFile) { Get-Content $errFile | Select-Object -First 6 }
        continue
    }
    if ($righe -lt 200) {
        Write-Output "  boot stalled ($righe serial lines): terminating and retrying"
        Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue
        Start-Sleep -Seconds 3
        continue
    }

    Write-Output "  healthy boot: $righe serial lines"
    for ($i = 1; $i -le 12; $i++) {
        Start-Sleep -Seconds 10
        if ($p.HasExited) { Write-Output "QEMU exited during boot."; exit 1 }
        $fatto = Select-String -Path $Log -Pattern 'sys.boot_completed=1' -SimpleMatch -ErrorAction SilentlyContinue
        if ($fatto) {
            Write-Output ""
            Write-Output "BOOT COMPLETE. Window is interactive."
            Write-Output "  mouse and keyboard: directly inside the window"
            Write-Output "  inspect guest: adb connect 127.0.0.1:15555"
            Write-Output ""
            Write-Output "Leave this terminal open to keep track of QEMU easily."
            exit 0
        }
    }
    Write-Output "started but no sys.boot_completed within two minutes. Last lines:"
    Get-Content $Log -Tail 5 -ErrorAction SilentlyContinue
    exit 0
}
Write-Output "Three attempts failed: kernel stalled each time."
