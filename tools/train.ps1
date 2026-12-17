param(
    [string]$Root = '',
    [string]$Data = '',
    [switch]$SkipGcc,
    [switch]$SkipClangPgo
)

$ErrorActionPreference = 'Continue'

if (-not $Root) { $Root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path) }
if (-not $Data) { $Data = Join-Path $Root 'train_data' }
$Pgo = Join-Path $Root 'pgo'
$Build = Join-Path $Root 'build'
$InstrGcc = Join-Path $Build 'fap-instr-gcc.exe'
$InstrClang = Join-Path $Build 'fap-instr-clang.exe'
# Workload outputs stay inside the package (build\train); the tree is created on
# demand and is safe to delete at any time.  FAP_SCRATCH relocates it if needed.
$Scratch = Join-Path $Build 'train'
if ($env:FAP_SCRATCH) { $Scratch = $env:FAP_SCRATCH }
$OutL = Join-Path $Scratch 'loudness'
$OutS = Join-Path $Scratch 'slice'
$ProfRaw = Join-Path $Build 'profraw'
$LlvmProfdata = 'C:\msys64\ucrt64\bin\llvm-profdata.exe'
if ($env:LLVM_PROFDATA) { $LlvmProfdata = $env:LLVM_PROFDATA }

function Invoke-Build([string]$LogPath, [string]$What) {
    $saved = $ErrorActionPreference
    $ErrorActionPreference = 'SilentlyContinue'
    & (Join-Path $Root 'build.bat') $Root *> $LogPath
    $code = $LASTEXITCODE
    $ErrorActionPreference = $saved
    if ($code -ne 0) { throw $What }
}

function Invoke-Fap([string]$Exe, [string[]]$FapArgs) {
    $quoted = @()
    foreach ($a in $FapArgs) { $quoted += '"' + ($a -replace '"', '\"') + '"' }
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $Exe
    $psi.Arguments = ($quoted -join ' ')
    $psi.UseShellExecute = $false
    $psi.CreateNoWindow = $true
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.WorkingDirectory = $Root
    $p = New-Object System.Diagnostics.Process
    $p.StartInfo = $psi
    [void]$p.Start()
    $null = $p.StandardOutput.ReadToEndAsync()
    $null = $p.StandardError.ReadToEndAsync()
    $p.WaitForExit()
    if ($p.ExitCode -ne 0) { throw "fap failed ($($p.ExitCode)): $($FapArgs -join ' ')" }
}

if (-not (Test-Path -LiteralPath $Data)) {
    throw "missing $Data (pass -Data <audio-dir> to point at a training corpus)"
}
New-Item -ItemType Directory -Force -Path $Pgo | Out-Null
foreach ($set in @('set-a', 'set-b', 'set-c')) {
    if (-not (Test-Path -LiteralPath (Join-Path $Data $set))) {
        throw "missing $Data\$set (see README.md, section 'Profile-guided optimisation')"
    }
}
New-Item -ItemType Directory -Force -Path $OutL, $OutS, $ProfRaw | Out-Null

$jobs = @(
    @{ args = @('frequency', '--no-visualize', (Join-Path $Data 'set-a')); n = 1 },
    @{ args = @('frequency', '--no-visualize', (Join-Path $Data 'set-b')); n = 1 },
    @{ args = @('frequency', '--no-visualize', (Join-Path $Data 'set-c')); n = 1 },
    @{ args = @('loudness-norm', (Join-Path $Data 'set-a'), $OutL, '--overwrite', '--num-workers', '12'); n = 2 },
    @{ args = @('slice-audio-v2', (Join-Path $Data 'set-c'), $OutS, '--overwrite', '--num-workers', '12'); n = 20 },
    @{ args = @('length', '--no-visualize', (Join-Path $Data 'set-b')); n = 120 }
)

# The clang profile only feeds slicer.cpp, the single unit clang compiles here,
# so it is trained on the slice workload alone.  One worker is deliberate: the
# instrumented runtime can deadlock when several worker threads finish at once.
$clangJobs = @(
    @{ args = @('slice-audio-v2', (Join-Path $Data 'set-c'), $OutS, '--overwrite', '--num-workers', '1'); n = 20 }
)

# GCC stage: instrument every unit, run the workload, refresh pgo\*.gcda.
if (-not $SkipGcc) {
    Write-Host 'building GCC-instrumented binary (all units)'
    $env:FAP_PGO = 'generate'
    $env:FAP_CLANG_PGO = 'off'
    $env:FAP_NO_CLANG = '1'
    $env:FAP_ALL_CLANG = $null
    $env:FAP_OUT = $InstrGcc
    # Redirect every stream to a log: a native command's stderr becomes an error
    # record, which aborts this script as soon as the compiler emits a warning.
    Invoke-Build (Join-Path $Build 'build-instr-gcc.log') 'GCC instrumented build failed'

    Write-Host 'running workloads'
    foreach ($j in $jobs) { for ($i = 0; $i -lt $j.n; $i++) { Invoke-Fap $InstrGcc $j.args } }

    $gcda = @(Get-ChildItem -LiteralPath (Join-Path $Build 'obj') -Filter '*.gcda' -File)
    if ($gcda.Count -eq 0) { throw 'no .gcda produced' }
    Remove-Item -Path (Join-Path $Pgo '*.gcda') -Force -ErrorAction SilentlyContinue
    foreach ($g in $gcda) { Copy-Item -LiteralPath $g.FullName -Destination (Join-Path $Pgo $g.Name) -Force }
    Write-Host ("GCC profile updated: {0} files" -f $gcda.Count)
} else {
    Write-Host 'GCC stage: skipped, keeping the existing .gcda'
}

if ($SkipClangPgo) {
    Write-Host 'clang profile: skipped (-SkipClangPgo), keeping the existing clang.profdata'
    exit 0
}

Write-Host 'building clang-instrumented binary (all units)'
Remove-Item -Path (Join-Path $ProfRaw '*.profraw') -Force -ErrorAction SilentlyContinue
$env:FAP_PGO = 'off'
$env:FAP_CLANG_PGO = 'generate'
$env:FAP_NO_CLANG = $null
$env:FAP_ALL_CLANG = '1'
$env:LLVM_PROFILE_FILE = Join-Path $ProfRaw 'fap-%p.profraw'
$env:FAP_OUT = $InstrClang
Invoke-Build (Join-Path $Build 'build-instr-clang.log') 'clang instrumented build failed'

# The instrumented runtime occasionally wedges when a run finishes; a dropped
# run only costs a little profile weight, so retry a few times and move on.
$failed = 0
foreach ($j in $clangJobs) {
    for ($i = 0; $i -lt $j.n; $i++) {
        $ok = $false
        for ($try = 0; $try -lt 3 -and -not $ok; $try++) {
            try { Invoke-Fap $InstrClang $j.args; $ok = $true }
            catch { Start-Sleep -Milliseconds 300 }
        }
        if (-not $ok) { $failed++ }
    }
}
if ($failed -gt 0) { Write-Host ("clang workload: {0} run(s) skipped after retries" -f $failed) }

$raw = @(Get-ChildItem -LiteralPath $ProfRaw -Filter '*.profraw' -File)
if ($raw.Count -eq 0) { throw 'no .profraw produced' }
if (-not (Test-Path -LiteralPath $LlvmProfdata)) { throw "llvm-profdata not found: $LlvmProfdata" }
& $LlvmProfdata merge -o (Join-Path $Pgo 'clang.profdata') $raw.FullName
if ($LASTEXITCODE -ne 0) { throw 'llvm-profdata merge failed' }
Write-Host ("clang profile updated: {0} raw files" -f $raw.Count)
