# BloodBar M1 restore-safety end-to-end check.
# Pure ASCII on purpose: Windows PowerShell 5.1 misreads non-BOM UTF-8 scripts.
# Covers: graceful stop, main killed (guard restores), process tree killed
# (detached guard restores), guard killed + manual --restore, --restore while
# running, --try leaves the taskbar alone.
[CmdletBinding()]
param(
    [string]$Exe = ''
)

$ErrorActionPreference = 'Stop'
if (-not $Exe) { $Exe = Join-Path $PSScriptRoot '..\bloodbar.exe' }
$exe = (Resolve-Path $Exe).Path
$root = Split-Path -Parent $exe
$homeDir = Join-Path $root '.e2e-home'
if (Test-Path $homeDir) { Remove-Item -Recurse -Force $homeDir }
New-Item -ItemType Directory -Path $homeDir | Out-Null
$env:BLOODBAR_HOME = $homeDir
$script:failures = @()
$script:checks = 0

function Probe {
    $h = @{}
    $out = & $script:exe --probe 2>$null
    foreach ($line in $out) {
        $i = $line.IndexOf('=')
        if ($i -gt 0) { $h[$line.Substring(0, $i)] = $line.Substring($i + 1) }
    }
    return $h
}

function Check {
    param([string]$Name, [bool]$Cond, [string]$Detail = '')
    $script:checks++
    if ($Cond) {
        Write-Output ("  PASS " + $Name)
    } else {
        Write-Output ("  FAIL " + $Name + $(if ($Detail) { " (" + $Detail + ")" } else { '' }))
        $script:failures += $Name
    }
}

function WaitState {
    param([scriptblock]$Cond, [int]$TimeoutSec = 15)
    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $deadline) {
        if (& $Cond) { return $true }
        Start-Sleep -Milliseconds 150
    }
    return $false
}

function Start-Bar {
    param([string]$Name)
    $outLog = Join-Path $script:homeDir ($Name + '.out.log')
    $errLog = Join-Path $script:homeDir ($Name + '.err.log')
    return Start-Process -FilePath $script:exe -PassThru -WindowStyle Hidden -RedirectStandardOutput $outLog -RedirectStandardError $errLog
}

function Wait-Running {
    param($Proc)
    return (WaitState {
            $p = Probe
            return ($p['taskbar_visible'] -eq '0' -and $p['state_file'] -eq '1' -and $p['instance_window'] -eq '1')
        } 15)
}

function Wait-Restored {
    return (WaitState {
            $p = Probe
            return ($p['taskbar_visible'] -eq '1' -and $p['state_file'] -eq '0' -and $p['instance_window'] -eq '0')
        } 15)
}

function Get-Guards {
    $list = @(Get-CimInstance Win32_Process -Filter "Name='bloodbar.exe'" -ErrorAction SilentlyContinue |
        Where-Object { $_.CommandLine -like '*--guard*' })
    return ,$list
}

function Assert-Clean {
    # Best-effort cleanup so a failing run never leaves the taskbar hidden.
    $p = Probe
    if ($p['state_file'] -eq '1' -or $p['taskbar_visible'] -eq '0') {
        & $script:exe --restore | Out-Null
        Start-Sleep -Milliseconds 500
    }
    foreach ($g in (Get-Guards)) { Stop-Process -Id $g.ProcessId -Force -ErrorAction SilentlyContinue }
}

try {
    Assert-Clean
    $p = Probe
    Check 'baseline taskbar visible' ($p['taskbar_visible'] -eq '1' -and $p['state_file'] -eq '0') ("visible=" + $p['taskbar_visible'])

    Write-Output 'Scenario 0: offscreen render (M2)'
    $renderDir = Join-Path $homeDir 'render'
    New-Item -ItemType Directory -Path $renderDir | Out-Null
    $ra = Join-Path $renderDir 'a.png'
    $rb = Join-Path $renderDir 'b.png'
    $rr = Join-Path $renderDir 'rim.png'
    $renderA = & $exe --render bar $ra 2>&1
    Check '--render bar exit 0' ($LASTEXITCODE -eq 0 -and (Test-Path $ra)) ("code=" + $LASTEXITCODE)
    $renderB = & $exe --render bar $rb 2>&1
    Check '--render deterministic' ((Test-Path $rb) -and ((Get-FileHash $ra).Hash -eq (Get-FileHash $rb).Hash))
    Check '--render reports composite layers' (($renderA -join "`n") -match 'layers=5') ("out=" + ($renderA -join ' | '))
    $renderRim = & $exe --render bar $rr --layers rim 2>&1
    $rimLayers = Join-Path $renderDir 'rim.layers'
    $rimFiles = @(Get-ChildItem -Path $rimLayers -Filter *.png -ErrorAction SilentlyContinue | ForEach-Object { $_.Name })
    Check '--layers rim exports only rim' (($renderRim -join "`n") -match 'layers=1' -and $rimFiles.Count -eq 1 -and $rimFiles[0] -eq 'rim.png') ("layers=" + $rimFiles.Count + " names=" + ($rimFiles -join ','))

    Write-Output 'Scenario 1: graceful --stop'
    $proc = Start-Bar 'graceful'
    Check 'instance running' (Wait-Running $proc)
    $p = Probe
    Check 'strip mapped while running' ($p['strip'] -ne 'none' -and $p['strip'] -ne $null) ("strip=" + $p['strip'])
    Check 'bar window visible' ($p['bar_window'] -eq '1' -and $p['bar_visible'] -eq '1') ("bar=" + $p['bar_window'] + " visible=" + $p['bar_visible'])
    Check 'input window created' ($p['input_window'] -eq '1') ("input=" + $p['input_window'])
    $sceneLog = @(Get-ChildItem -Path $homeDir -Filter 'bloodbar.log' -ErrorAction SilentlyContinue | ForEach-Object { Get-Content $_.FullName -ErrorAction SilentlyContinue })
    $sceneLogText = ($sceneLog -join "`n")
    Check 'scene started logged' ($sceneLogText -match 'scene started scenes=\d+ edge=(top|bottom)')
    Check 'apps hook refreshed' ($sceneLogText -match 'apps refreshed count=\d+ icons=\d+')
    $stripParts = ($p['strip'] -split ' ')
    Check 'workarea kept for strip' ($p['workarea'] -ne $null) ("workarea=" + $p['workarea'])
    $stopOut = & $exe --stop 2>&1
    $stopCode = $LASTEXITCODE
    Check '--stop exit 0' ($stopCode -eq 0) ("code=" + $stopCode)
    Check '--stop restored' (Wait-Restored)
    Check 'no guard left' (WaitState { (Get-Guards).Count -eq 0 } 10)

    Write-Output 'Scenario 2: main process killed (guard restores)'
    $proc = Start-Bar 'kill-main'
    Check 'instance running' (Wait-Running $proc)
    Stop-Process -Id $proc.Id -Force
    Check 'guard restored taskbar' (Wait-Restored)
    Check 'no guard left' (WaitState { (Get-Guards).Count -eq 0 } 10)

    Write-Output 'Scenario 3: process tree killed (detached guard restores)'
    $proc = Start-Bar 'kill-tree'
    Check 'instance running' (Wait-Running $proc)
    & taskkill /T /F /PID $proc.Id 2>&1 | Out-Null
    Check 'detached guard restored taskbar' (Wait-Restored)
    Check 'no guard left' (WaitState { (Get-Guards).Count -eq 0 } 10)

    Write-Output 'Scenario 4: guard killed, then main; manual --restore'
    $proc = Start-Bar 'guard-lost'
    Check 'instance running' (Wait-Running $proc)
    Check 'guard process appeared' (WaitState { (Get-Guards).Count -ge 1 } 5)
    $guards = Get-Guards
    Check 'guard process found' ($guards.Count -ge 1) ("count=" + $guards.Count)
    foreach ($g in $guards) { Stop-Process -Id $g.ProcessId -Force -ErrorAction SilentlyContinue }
    Check 'guard gone' (WaitState { (Get-Guards).Count -eq 0 } 5)
    Stop-Process -Id $proc.Id -Force
    Start-Sleep -Seconds 3
    $p = Probe
    Check 'taskbar stayed hidden without guard' ($p['taskbar_visible'] -eq '0' -and $p['state_file'] -eq '1') ("visible=" + $p['taskbar_visible'] + " state=" + $p['state_file'])
    $rOut = & $exe --restore 2>&1
    $rCode = $LASTEXITCODE
    Check '--restore exit 0' ($rCode -eq 0) ("code=" + $rCode)
    Check '--restore restored' (Wait-Restored)
    $rOut2 = & $exe --restore 2>&1
    $rCode2 = $LASTEXITCODE
    Check '--restore idempotent exit 0' ($rCode2 -eq 0) ("code=" + $rCode2)
    $p = Probe
    Check 'second --restore changed nothing' ($p['taskbar_visible'] -eq '1' -and $p['state_file'] -eq '0')

    Write-Output 'Scenario 5: --restore while running'
    $proc = Start-Bar 'restore-running'
    Check 'instance running' (Wait-Running $proc)
    $rrOut = & $exe --restore 2>&1
    $rrCode = $LASTEXITCODE
    Check '--restore exit 0' ($rrCode -eq 0) ("code=" + $rrCode)
    Check 'running instance stopped and restored' (Wait-Restored)
    Check 'no guard left' (WaitState { (Get-Guards).Count -eq 0 } 10)

    Write-Output 'Scenario 6: --try leaves taskbar alone'
    $pBefore = Probe
    $tryOut = & $exe --try 2>&1
    $tryCode = $LASTEXITCODE
    $pAfter = Probe
    Check '--try exit 0' ($tryCode -eq 0) ("code=" + $tryCode)
    Check 'taskbar untouched' ($pAfter['taskbar_visible'] -eq $pBefore['taskbar_visible'] -and $pAfter['state_file'] -eq '0')
    Check 'no instance left' ($pAfter['instance_window'] -eq '0')

    Write-Output 'Scenario 7: auto-hide starts hidden (M3)'
    $cfg = Join-Path $homeDir 'config.conf'
    Set-Content -Path $cfg -Value @('align=center', 'position=follow', 'auto_hide=true', 'all_monitors=true', 'lang=zh-CN') -Encoding Ascii
    $proc = Start-Bar 'autohide'
    Check 'instance running' (Wait-Running $proc)
    Start-Sleep -Milliseconds 600
    $p = Probe
    $ahLog = (Get-Content (Join-Path $homeDir 'bloodbar.log') -ErrorAction SilentlyContinue) -join "`n"
    Check 'auto-hide config applied' ($ahLog -match 'auto_hide=1')
    Check 'bar starts hidden' ($p['bar_window'] -eq '1' -and $p['bar_visible'] -eq '0') ("bar=" + $p['bar_window'] + " visible=" + $p['bar_visible'])
    Check 'strip still mapped' ($p['strip'] -ne 'none') ("strip=" + $p['strip'])
    & $exe --stop 2>&1 | Out-Null
    Check 'auto-hide stop restored' (Wait-Restored)
} finally {
    Remove-Item -Path (Join-Path $homeDir 'config.conf') -Force -ErrorAction SilentlyContinue
    Assert-Clean
}

Write-Output ('checks=' + $script:checks + ' failed=' + $script:failures.Count)
if ($script:failures.Count -gt 0) {
    Write-Output ('FAILED: ' + ($script:failures -join ', '))
    exit 1
}
Write-Output 'ALL PASS'
exit 0
