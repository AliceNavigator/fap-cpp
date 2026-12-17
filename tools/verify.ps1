param(
    [string]$Exe = '',
    [string]$Reference = '',
    [string]$Data = '',
    [string]$Work = '',
    [switch]$SkipOutputs
)

$ErrorActionPreference = 'Stop'

$Here = Split-Path -Parent $MyInvocation.MyCommand.Path
$Pack = Split-Path -Parent $Here
if (-not $Exe) { $Exe = Join-Path $Pack 'bin\fap.exe' }
if (-not $Reference) {
    throw 'missing -Reference: pass the path of another fap.exe to compare against'
}
if (-not $Data) {
    throw 'missing -Data: pass a directory with audio files to compare on'
}
if (-not $Work) { $Work = Join-Path $Pack 'build\verify' }
foreach ($p in @($Exe, $Reference)) {
    if (-not (Test-Path -LiteralPath $p)) { throw "missing exe: $p" }
}
if (-not (Test-Path -LiteralPath $Work)) { New-Item -ItemType Directory -Force -Path $Work | Out-Null }

$Exe = (Resolve-Path -LiteralPath $Exe).Path
$Reference = (Resolve-Path -LiteralPath $Reference).Path
$script:Failures = 0

function Invoke-Fap {
    param([string]$ExePath, [string[]]$FapArgs, [int]$TimeoutMs = 900000)
    $quoted = @()
    foreach ($a in $FapArgs) { $quoted += '"' + ($a -replace '"', '\"') + '"' }
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $ExePath
    $psi.Arguments = ($quoted -join ' ')
    $psi.UseShellExecute = $false
    $psi.CreateNoWindow = $true
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.WorkingDirectory = $Work
    $p = New-Object System.Diagnostics.Process
    $p.StartInfo = $psi
    [void]$p.Start()
    $outTask = $p.StandardOutput.ReadToEndAsync()
    $errTask = $p.StandardError.ReadToEndAsync()
    if (-not $p.WaitForExit($TimeoutMs)) { try { $p.Kill() } catch { }; throw "timeout: $($FapArgs -join ' ')" }
    return [pscustomobject]@{ ExitCode = $p.ExitCode; StdOut = $outTask.Result; StdErr = $errTask.Result }
}

function Format-FapLog {
    param([string]$Text)
    $out = New-Object System.Collections.Generic.List[string]
    foreach ($line in ($Text -split "\r?\n")) {
        $l = [regex]::Replace($line, '^\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}\.\d{3} \| ', '')
        if ($l.Trim().Length -eq 0) { continue }
        if ($l -match '\d+%\|' -or $l -match '^\s*\d+/\d+') { continue }
        $out.Add($l)
    }
    return $out.ToArray()
}

function Get-NoteHistogram {
    param([string[]]$Lines)
    $hist = @{}
    foreach ($l in $Lines) {
        if ($l -match '([A-G]\u266F?-?\d+):\s*(\d+)\s*$') {
            $k = $Matches[1]; $v = [long]$Matches[2]
            if ($hist.ContainsKey($k)) { $hist[$k] += $v } else { $hist[$k] = $v }
        }
    }
    return $hist
}

function Get-OutputManifest {
    param([string]$Dir)
    $n = $Dir.TrimEnd('\').Length + 1
    $items = @()
    foreach ($f in (Get-ChildItem -LiteralPath $Dir -Recurse -File | Sort-Object FullName)) {
        $items += ("{0}|{1}" -f $f.FullName.Substring($n), (Get-FileHash -LiteralPath $f.FullName -Algorithm SHA256).Hash)
    }
    return $items
}

function Add-Check([string]$Name, [bool]$Ok, [string]$Detail) {
    if (-not $Ok) { $script:Failures++ }
    if ($Ok) { Write-Host ("[PASS] {0}: {1}" -f $Name, $Detail) -ForegroundColor Green }
    else { Write-Host ("[FAIL] {0}: {1}" -f $Name, $Detail) -ForegroundColor Red }
}

Write-Host ''
Write-Host ("candidate : {0}" -f $Exe)
Write-Host ("reference : {0}" -f $Reference)
Write-Host ''

$sw = [System.Diagnostics.Stopwatch]::StartNew()

foreach ($subset in @('set-a', 'set-b')) {
    $dir = Join-Path $Data $subset
    $b = Invoke-Fap $Reference @('frequency', '--no-visualize', $dir)
    $c = Invoke-Fap $Exe @('frequency', '--no-visualize', $dir)
    $hb = Get-NoteHistogram (Format-FapLog $b.StdErr)
    $hc = Get-NoteHistogram (Format-FapLog $c.StdErr)
    $keys = @($hb.Keys) + @($hc.Keys) | Sort-Object -Unique
    $diff = 0; $abs = 0L; $frames = 0L; $detail = @()
    foreach ($k in $keys) {
        $av = 0L; if ($hb.ContainsKey($k)) { $av = [long]$hb[$k] }
        $bv = 0L; if ($hc.ContainsKey($k)) { $bv = [long]$hc[$k] }
        $frames += $av
        if ($av -ne $bv) { $diff++; $abs += [math]::Abs($av - $bv); if ($detail.Count -lt 8) { $detail += ("{0}:{1}->{2}" -f $k, $av, $bv) } }
    }
    $ok = ($diff -eq 0) -and ($b.ExitCode -eq 0) -and ($c.ExitCode -eq 0)
    $d = ("{0} notes, {1} differing, delta {2}/{3} frames" -f $keys.Count, $diff, $abs, $frames)
    if ($diff -gt 0) { $d += " | " + ($detail -join ' ') }
    Add-Check ("frequency " + $subset) $ok $d
}

$b = Invoke-Fap $Reference @('length', '--no-visualize', (Join-Path $Data 'set-b'))
$c = Invoke-Fap $Exe @('length', '--no-visualize', (Join-Path $Data 'set-b'))
$lb = Format-FapLog $b.StdErr
$lc = Format-FapLog $c.StdErr
Add-Check 'length set-b' ((($lb -join "`n") -eq ($lc -join "`n")) -and ($b.ExitCode -eq 0) -and ($c.ExitCode -eq 0)) ("{0} log lines" -f $lb.Count)

if (-not $SkipOutputs) {
    foreach ($spec in @(
            @{ name = 'loudness-norm set-c'; cmd = 'loudness-norm'; subset = 'set-c' },
            @{ name = 'slice-audio-v2 set-c'; cmd = 'slice-audio-v2'; subset = 'set-c' })) {
        $baseOut = Join-Path $Work ($spec.cmd + '-base')
        $candOut = Join-Path $Work ($spec.cmd + '-cand')
        foreach ($d in @($baseOut, $candOut)) {
            if (Test-Path -LiteralPath $d) { Remove-Item -LiteralPath $d -Recurse -Force }
            New-Item -ItemType Directory -Force -Path $d | Out-Null
        }
        $inDir = Join-Path $Data $spec.subset
        $b = Invoke-Fap $Reference @($spec.cmd, $inDir, $baseOut, '--overwrite', '--num-workers', '12')
        $c = Invoke-Fap $Exe @($spec.cmd, $inDir, $candOut, '--overwrite', '--num-workers', '12')
        $mb = Get-OutputManifest $baseOut
        $mc = Get-OutputManifest $candOut
        $n = @(Compare-Object $mb $mc).Count
        Add-Check $spec.name (($n -eq 0) -and ($b.ExitCode -eq 0) -and ($c.ExitCode -eq 0)) ("{0} files, {1} differences" -f $mb.Count, $n)
    }
}

$baseName = [System.IO.Path]::GetFileName($Reference)
$candName = [System.IO.Path]::GetFileName($Exe)
$helpOk = $true
foreach ($cmd in @(@(), @('frequency'), @('length'), @('loudness-norm'), @('slice-audio-v2'))) {
    $b = Invoke-Fap $Reference (@() + $cmd + @('--help'))
    $c = Invoke-Fap $Exe (@() + $cmd + @('--help'))
    if (($b.StdOut.Replace($baseName, '<EXE>') -ne $c.StdOut.Replace($candName, '<EXE>')) -or ($b.ExitCode -ne $c.ExitCode)) { $helpOk = $false }
}
Add-Check 'help' $helpOk 'all commands'

$sw.Stop()
Write-Host ''
if ($script:Failures -gt 0) { Write-Host ("RESULT: FAIL ({0})" -f $script:Failures) -ForegroundColor Red; exit 1 }
Write-Host ("RESULT: PASS  {0:N1}s" -f $sw.Elapsed.TotalSeconds) -ForegroundColor Green
exit 0
