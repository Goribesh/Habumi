# SPDX-License-Identifier: GPL-2.0-only
# Read-only, bounded host diagnostics for support bundles.
function Get-HabumiHostDiagnostics([string]$Root){
    $unavailable='unavailable'
    $system=[ordered]@{WindowsBuild=$unavailable;Architecture=$unavailable;CpuModel=$unavailable;DisplayDrivers=@()}
    try{
        $windows=Get-ItemProperty -Path 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion' -ErrorAction Stop
        $build=[string]$windows.CurrentBuildNumber
        if(-not $build){$build=[string]$windows.CurrentBuild}
        if($build){$system.WindowsBuild=$build}
    }catch{}
    try{
        $processor=Get-ItemProperty -Path 'HKLM:\HARDWARE\DESCRIPTION\System\CentralProcessor\0' -ErrorAction Stop
        if($processor.ProcessorNameString){$system.CpuModel=[string]$processor.ProcessorNameString}
    }catch{}
    try{
        $os=Get-CimInstance -ClassName Win32_OperatingSystem -ErrorAction Stop
        if($system.WindowsBuild -eq $unavailable -and $null -ne $os.BuildNumber){$system.WindowsBuild=[string]$os.BuildNumber}
        $cs=Get-CimInstance -ClassName Win32_ComputerSystem -ErrorAction Stop
        if($cs.SystemType){$system.Architecture=[string]$cs.SystemType}
        $cpu=Get-CimInstance -ClassName Win32_Processor -ErrorAction Stop | Select-Object -First 1
        if($system.CpuModel -eq $unavailable -and $cpu.Name){$system.CpuModel=[string]$cpu.Name}
    }catch{}
    foreach($key in @('WindowsBuild','Architecture','CpuModel')){
        if($system[$key] -is [string] -and $system[$key].Length -gt 256){$system[$key]=$system[$key].Substring(0,256)}
    }
    try{
        $drivers=@(Get-ItemProperty -Path 'HKLM:\SYSTEM\CurrentControlSet\Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}\*' -ErrorAction Stop |
            Where-Object {$_.DriverDesc} | Select-Object -First 16 | ForEach-Object {
                $name=[string]$_.DriverDesc;$version=[string]$_.DriverVersion
                if($name.Length -gt 256){$name=$name.Substring(0,256)}
                if($version.Length -gt 256){$version=$version.Substring(0,256)}
                [pscustomobject]@{Name=$name;Version=$(if($version){$version}else{$unavailable})}
            })
        if($drivers.Count -gt 0){$system.DisplayDrivers=$drivers}
    }catch{}

    $configured=[ordered]@{};$unknown=New-Object System.Collections.Generic.List[string]
    $known=@('vcpu','memory','width','height','retries','adb_port','clipboard_port','gl','audio','gl_flush_wait','guest_scale','variant','hz','battery_hz','density')
    $config=Join-Path $Root 'runtime/bin/config.txt'
    $configStatus=$unavailable
    try{
        if(Test-Path -LiteralPath $config -PathType Leaf){
            $info=New-Object IO.FileInfo($config)
            if($info.Length -le 65536){
              $configStatus='read'
              foreach($line in [IO.File]::ReadAllLines($config)){
                if($line.Length -gt 4096){$line=$line.Substring(0,4096)}
                if($line -match '^\s*([^#;=\s]+)\s*=\s*(.*?)\s*$'){
                    $name=$matches[1].ToLowerInvariant();$value=$matches[2]
                    if($known -contains $name){if($value.Length -gt 256){$value=$value.Substring(0,256)};$configured[$name]=$value}
                    elseif(-not $unknown.Contains($name) -and $unknown.Count -lt 64){if($name.Length -gt 64){$name=$name.Substring(0,64)};if(-not $unknown.Contains($name)){$unknown.Add($name)}}
                }
              }
            }else{$configStatus='too-large'}
        }
    }catch{}
    foreach($name in $known){if(-not $configured.Contains($name)){$configured[$name]=$unavailable}}
    $unknown.Sort([StringComparer]::Ordinal)

    # Read observed runtime values from guest/logs/shell.log (bounded head+tail).
    # Never infer Applied values from config.txt.
    $applied=[ordered]@{
        Variant=$unavailable;Gl=$unavailable;GlRenderer=$unavailable;GlVersion=$unavailable
        Width=$unavailable;Height=$unavailable;RefreshHz=$unavailable
        Vcpu=$unavailable;Memory=$unavailable;AdbPort=$unavailable;ClipboardPort=$unavailable
    }
    $appliedSource=$unavailable
    $logPath=Join-Path $Root 'guest/logs/shell.log'
    function Clean-Applied([string]$Value){
        if(-not $Value){return $unavailable}
        $clean=$Value -replace '[\x00-\x1f\x7f-\x9f]',''
        $clean=$clean.Trim()
        if(-not $clean){return $unavailable}
        if($clean.Length -gt 256){$clean=$clean.Substring(0,256)}
        return $clean
    }
    try{
        if(Test-Path -LiteralPath $logPath -PathType Leaf){
            $chunkSize=262144
            $stream=[IO.File]::Open($logPath,[IO.FileMode]::Open,[IO.FileAccess]::Read,[IO.FileShare]::ReadWrite)
            try{
                $len=$stream.Length
                $headCount=[int][Math]::Min($len,$chunkSize)
                $headBytes=New-Object byte[] $headCount
                $readHead=$stream.Read($headBytes,0,$headCount)
                $text=[Text.Encoding]::UTF8.GetString($headBytes,0,$readHead)
                if($len -gt $chunkSize){
                    $tailStart=[Math]::Max([long]$headCount,$len-$chunkSize)
                    [void]$stream.Seek($tailStart,[IO.SeekOrigin]::Begin)
                    $tailCount=[int]($len-$tailStart)
                    $tailBytes=New-Object byte[] $tailCount
                    $readTail=$stream.Read($tailBytes,0,$tailCount)
                    $text+="`n"+[Text.Encoding]::UTF8.GetString($tailBytes,0,$readTail)
                }
                $appliedSource='guest/logs/shell.log'
                foreach($line in ($text -split "`r?`n")){
                    if($line -match '\[shell\] variant ([^\s:]+):'){
                        $applied.Variant=Clean-Applied $matches[1]
                    }
                    if($line -match '\[shell\] Habumi:\s*(\d+)\s*vCPU,\s*(\d+)\s*MB,\s*(\d+)x(\d+),\s*gl=([^\s]+)'){
                        $applied.Vcpu=Clean-Applied $matches[1]
                        $applied.Memory=Clean-Applied $matches[2]
                        $applied.Width=Clean-Applied $matches[3]
                        $applied.Height=Clean-Applied $matches[4]
                        $applied.Gl=Clean-Applied $matches[5]
                    }
                    if($line -match 'desktop context ready -- .*?GL_RENDERER=(.+?)\s+GL_VERSION=(.+)$'){
                        $applied.GlRenderer=Clean-Applied $matches[1]
                        $applied.GlVersion=Clean-Applied $matches[2]
                    }
                    if($line -match 'announced the panel refresh rate to the guest,\s*(\d+)\s*Hz\s*\((\d+)x(\d+)\)'){
                        $applied.RefreshHz=Clean-Applied $matches[1]
                        $applied.Width=Clean-Applied $matches[2]
                        $applied.Height=Clean-Applied $matches[3]
                    }
                    if($line -match 'winq: guest resolution ->\s*(\d+)x(\d+)\s+at\s+(\d+)\s*Hz'){
                        $applied.Width=Clean-Applied $matches[1]
                        $applied.Height=Clean-Applied $matches[2]
                        $applied.RefreshHz=Clean-Applied $matches[3]
                    }
                }
            }finally{$stream.Dispose()}
        }
    }catch{}

    return [pscustomobject]@{
        Schema='habumi.host-diagnostics.v1'
        System=[pscustomobject]$system
        Configured=[pscustomobject]$configured
        UnknownConfigKeys=@($unknown.ToArray())
        ConfigStatus=$configStatus
        AppliedSource=$appliedSource
        Applied=[pscustomobject]$applied
    }
}
