# SPDX-License-Identifier: GPL-2.0-only
# Campionatore host GPU/CPU: legge i contatori senza controllare la VM.
[CmdletBinding()]
param(
    [ValidateRange(5, 3600)][int]$DurationSeconds = 60,
    [ValidateRange(1, 60)][int]$IntervalSeconds = 30,
    [ValidatePattern('^[A-Za-z0-9_-]+$')][string]$Label = 'idle',
    [string]$OutputDirectory = ''
)
$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
if (!$OutputDirectory) { $OutputDirectory = Join-Path $repoRoot 'guest/logs/host-overhead' }
$null = New-Item -ItemType Directory -Force -Path $OutputDirectory
$runName = '{0}-{1}' -f ([DateTime]::UtcNow.ToString('yyyyMMddTHHmmssfffZ')), $Label
$runPath = Join-Path $OutputDirectory $runName
$null = New-Item -ItemType Directory -Path $runPath
$clock = [Diagnostics.Stopwatch]::StartNew()
$logicalProcessors = [int](Get-CimInstance Win32_ComputerSystem).NumberOfLogicalProcessors
if (!('HabumiDiagnostics.BatteryReader' -as [type])) {
    Add-Type -Path (Join-Path $PSScriptRoot 'BatteryTelemetry.cs')
}

function Read-Snapshot {
    $gpu = @(Get-CimInstance Win32_PerfRawData_GPUPerformanceCounters_GPUEngine |
        Select-Object Name, RunningTime, Timestamp_Sys100NS)
    if (!$gpu.Count) { throw 'No Windows GPU engine counters are available.' }
    $allProcesses = @(Get-Process -ErrorAction SilentlyContinue)
    $processNames = @($allProcesses | Select-Object Id, @{ Name = 'Name'; Expression = { $_.ProcessName } })
    $processes = @($allProcesses | Where-Object {
        $_.ProcessName -in 'qemu-nostro', 'Habumi', 'dwm' -or $_.Id -eq $PID
    } | ForEach-Object {
        try {
            $cpu = $_.TotalProcessorTime.TotalSeconds
            $start = $_.StartTime.ToUniversalTime().ToString('o')
            [pscustomobject]@{ Id = $_.Id; Name = $_.ProcessName; CpuSeconds = $cpu; StartUtc = $start }
        } catch { }
    })
    $batteryError = $null
    try {
        $battery = @([HabumiDiagnostics.BatteryReader]::Read())
    } catch { $battery = @(); $batteryError = $_.Exception.Message }
    [pscustomobject]@{
        ElapsedSeconds = $clock.Elapsed.TotalSeconds
        Utc = [DateTime]::UtcNow.ToString('o')
        Gpu = $gpu; Processes = $processes; ProcessNames = $processNames
        Battery = $battery; BatteryError = $batteryError
    }
}

$metadata = [ordered]@{
    Label = $Label; RequestedSeconds = $DurationSeconds; IntervalSeconds = $IntervalSeconds
    LogicalProcessors = $logicalProcessors; SamplerPid = $PID
    VideoControllers = @(Get-CimInstance Win32_VideoController | Select-Object Name, DriverVersion)
    Brightness = @(); BatteryProvider = 'Read-only Win32 battery IOCTLs; units verified using BATTERY_INFORMATION.Capabilities.'
    CpuMeaning = 'Host process CPU seconds / wall seconds; one busy core = 100 percent. Guest execution charged elsewhere by Hyper-V is not included.'
    GpuMeaning = 'Delta of Windows GPU engine RunningTime / Timestamp_Sys100NS. Engines are reported separately; do not add them into a whole-GPU percentage.'
    EnergyMeaning = 'DischargeWatts is whole-machine power, not GPU-only power. Null means AC, relative units, non-discharge or an invalid/unknown rate.'
}
try { $metadata.Brightness = @(Get-CimInstance -Namespace root/wmi -ClassName WmiMonitorBrightness | Select-Object InstanceName, CurrentBrightness) } catch { }
$configPath = Join-Path $repoRoot 'runtime/bin/config.txt'
if (Test-Path -LiteralPath $configPath) {
    Copy-Item -LiteralPath $configPath -Destination (Join-Path $runPath 'config.txt')
    $metadata.ConfigSha256 = (Get-FileHash -LiteralPath $configPath -Algorithm SHA256).Hash
}
$metadata.ProcessCommands = @(Get-CimInstance Win32_Process -Filter "Name='qemu-nostro.exe' OR Name='Habumi.exe'" | Select-Object Name, ProcessId, CreationDate, ExecutablePath, CommandLine)
$metadata.SourceRoot = $repoRoot
$metadata.ConfigCopyMeaning = 'Config from the sampler source tree. Check live executable paths/arguments when using another checkout or multiple installations.'
Copy-Item -LiteralPath $PSCommandPath -Destination (Join-Path $runPath 'sampler.ps1')
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'BatteryTelemetry.cs') -Destination (Join-Path $runPath 'BatteryTelemetry.cs')
$snapshots = [Collections.Generic.List[object]]::new()
$gpuRows = [Collections.Generic.List[object]]::new()
$cpuRows = [Collections.Generic.List[object]]::new()
$previous = Read-Snapshot
$snapshots.Add($previous)
$previous.Utc | Set-Content -LiteralPath (Join-Path $runPath 'sampling-start.txt') -Encoding ascii
$endAt = $previous.ElapsedSeconds + $DurationSeconds
Write-Host "Sampling $Label for $DurationSeconds seconds. Keep the workload, window, brightness and power source unchanged."
while ($previous.ElapsedSeconds -lt $endAt) {
    $waitSeconds = [Math]::Min($IntervalSeconds, $endAt - $previous.ElapsedSeconds)
    Start-Sleep -Milliseconds ([Math]::Max(1, [int]($waitSeconds * 1000)))
    $current = Read-Snapshot
    $snapshots.Add($current)
    $oldGpu = @{}
    foreach ($entry in $previous.Gpu) { $oldGpu[$entry.Name] = $entry }
    $currentNames = @{}
    foreach ($entry in $current.Gpu) {
        $currentNames[$entry.Name] = $true
        if (!$oldGpu.ContainsKey($entry.Name)) { continue }
        $old = $oldGpu[$entry.Name]
        $ticks = [decimal]$entry.Timestamp_Sys100NS - [decimal]$old.Timestamp_Sys100NS
        $busy = [decimal]$entry.RunningTime - [decimal]$old.RunningTime
        if ($ticks -le 0 -or $busy -lt 0) { continue }
        if ($entry.Name -notmatch '^pid_(\d+)_(.+)$') { continue }
        $processId = [int]$Matches[1]
        $engine = $Matches[2]
        $proc = $current.ProcessNames | Where-Object Id -eq $processId | Select-Object -First 1
        $gpuRows.Add([pscustomobject]@{
            EndSeconds = $current.ElapsedSeconds; Pid = $processId
            Process = $(if ($proc) { $proc.Name } else { 'unknown' })
            Engine = $engine; WindowSeconds = [double]($ticks / 10000000)
            BusySeconds = [double]($busy / 10000000); UtilizationPercent = [double](100 * $busy / $ticks)
        })
    }
    $oldCpu = @{}
    foreach ($proc in $previous.Processes) { $oldCpu[$proc.Id] = $proc }
    $wall = $current.ElapsedSeconds - $previous.ElapsedSeconds
    foreach ($proc in $current.Processes) {
        if (!$oldCpu.ContainsKey($proc.Id)) { continue }
        $old = $oldCpu[$proc.Id]
        if ($old.StartUtc -ne $proc.StartUtc) { continue }
        $delta = $proc.CpuSeconds - $old.CpuSeconds
        if ($delta -lt 0) { continue }
        $cpuRows.Add([pscustomobject]@{
            EndSeconds = $current.ElapsedSeconds; Pid = $proc.Id; Process = $proc.Name
            WindowSeconds = $wall; CpuSeconds = $delta; CorePercent = 100 * $delta / $wall
            MachinePercent = 100 * $delta / $wall / $logicalProcessors
        })
    }
    $previous = $current
}

$gpuSummary = @($gpuRows | Group-Object Pid, Engine | ForEach-Object {
    $rows = $_.Group
    $window = ($rows | Measure-Object WindowSeconds -Sum).Sum
    $busy = ($rows | Measure-Object BusySeconds -Sum).Sum
    [pscustomobject]@{
        Pid = $rows[0].Pid; Process = $rows[0].Process; Engine = $rows[0].Engine
        CoverageSeconds = $window; BusySeconds = $busy; MeanPercent = 100 * $busy / $window
        PeakIntervalPercent = ($rows | Measure-Object UtilizationPercent -Maximum).Maximum
    }
} | Sort-Object MeanPercent -Descending)
$cpuSummary = @($cpuRows | Group-Object Pid | ForEach-Object {
    $rows = $_.Group
    $window = ($rows | Measure-Object WindowSeconds -Sum).Sum
    $cpu = ($rows | Measure-Object CpuSeconds -Sum).Sum
    [pscustomobject]@{
        Pid = $rows[0].Pid; Process = $rows[0].Process; CoverageSeconds = $window
        CpuSeconds = $cpu; CorePercent = 100 * $cpu / $window
        MachinePercent = 100 * $cpu / $window / $logicalProcessors
    }
} | Sort-Object CpuSeconds -Descending)
$metadata.ActualSeconds = $snapshots[$snapshots.Count - 1].ElapsedSeconds - $snapshots[0].ElapsedSeconds
$snapshots[$snapshots.Count - 1].Utc | Set-Content -LiteralPath (Join-Path $runPath 'sampling-end.txt') -Encoding ascii
$metadata.CounterCoverageNote = 'Only non-reset counters present at both ends of each interval are used. New/removed instances are retained in snapshots; coverage shorter than ActualSeconds is incomplete.'
$metadata | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $runPath 'metadata.json') -Encoding utf8
$snapshots.ToArray() | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $runPath 'snapshots.json') -Encoding utf8
$gpuRows.ToArray() | Export-Csv -LiteralPath (Join-Path $runPath 'gpu.csv') -NoTypeInformation
$cpuRows.ToArray() | Export-Csv -LiteralPath (Join-Path $runPath 'cpu.csv') -NoTypeInformation
$energyWindows = [Collections.Generic.List[object]]::new()
for ($i = 1; $i -lt $snapshots.Count; $i++) {
    $before = $snapshots[$i - 1]; $after = $snapshots[$i]
    # Solo una batteria identificata stabilmente: niente somme fra dispositivi.
    if ($before.Battery.Count -ne 1 -or $after.Battery.Count -ne 1) { continue }
    $b0 = $before.Battery[0]; $b1 = $after.Battery[0]
    if ($null -eq $b0.DischargeWatts -or $null -eq $b1.DischargeWatts -or
        $b0.Index -ne $b1.Index -or $b0.Tag -ne $b1.Tag -or
        $b0.FullChargedCapacity -ne $b1.FullChargedCapacity) { continue }
    $seconds = $after.ElapsedSeconds - $before.ElapsedSeconds
    $energyWindows.Add([pscustomobject]@{
        Seconds = $seconds; JoulesEstimate = $seconds * ($b0.DischargeWatts + $b1.DischargeWatts) / 2
    })
}
$energySummary = [ordered]@{ CoverageSeconds = 0; MeanDischargeWatts = $null; JoulesEstimate = $null
    Meaning = 'Trapezoidal estimate from battery rate telemetry for valid endpoint pairs; whole machine, not GPU-only. Unobserved power-source changes invalidate a run.' }
if ($energyWindows.Count) {
    $energySummary.CoverageSeconds = ($energyWindows | Measure-Object Seconds -Sum).Sum
    $energySummary.JoulesEstimate = ($energyWindows | Measure-Object JoulesEstimate -Sum).Sum
    $energySummary.MeanDischargeWatts = $energySummary.JoulesEstimate / $energySummary.CoverageSeconds
}
[ordered]@{ Gpu = $gpuSummary; Cpu = $cpuSummary; Energy = $energySummary } | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $runPath 'summary.json') -Encoding utf8
Write-Host "Results: $runPath"
$gpuSummary | Where-Object { $_.Process -in 'qemu-nostro', 'Habumi', 'dwm' -and
    ($_.MeanPercent -gt 0 -or $_.Engine -match '_eng_0_engtype_3D$') } |
    Format-Table Process, Engine, CoverageSeconds, MeanPercent -AutoSize
$cpuSummary | Where-Object { $_.Process -in 'qemu-nostro', 'Habumi', 'dwm' -or $_.Pid -eq $PID } | Format-Table Process, CorePercent, MachinePercent -AutoSize
