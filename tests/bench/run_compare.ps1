param(
    [int]$Runs = 3,
    [string]$CzExe = "",
    [switch]$SkipLinux
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not $CzExe) { $CzExe = Join-Path $root 'build\cz.exe' }
if (-not (Test-Path $CzExe)) { throw "Compiler not found: $CzExe" }

$benchDir = Join-Path $PSScriptRoot 'vs_vlang'
$tmp = Join-Path $env:TEMP 'cz_bench_out'
if (Test-Path $tmp) { Remove-Item -Recurse -Force $tmp }
New-Item -ItemType Directory -Path $tmp | Out-Null

function Get-MedianMs([double[]]$samples) {
    $s = $samples | Sort-Object
    $mid = [int]($s.Count / 2)
    return [math]::Round($s[$mid], 2)
}

function Measure-Exe([string]$exe, [int]$n) {
    # 1 warmup run avoids cold OS/AV scan noise on freshly emitted binaries.
    & $exe
    if ($LASTEXITCODE -ne 0) { throw "Benchmark warmup failed ($exe) rc=$LASTEXITCODE" }
    $times = @()
    for ($i = 0; $i -lt $n; $i++) {
        $sw = [System.Diagnostics.Stopwatch]::StartNew()
        & $exe
        $rc = $LASTEXITCODE
        $sw.Stop()
        if ($rc -ne 0) { throw "Benchmark failed ($exe) rc=$rc" }
        $times += $sw.Elapsed.TotalMilliseconds
    }
    return Get-MedianMs $times
}

$workloads = @(
    '01_fib_loops',
    '02_matrix_mul_f64',
    '03_json_parse',
    '04_sha256_hash',
    '05_byte_scan'
)

$vCmd = Get-Command v -ErrorAction SilentlyContinue
$nodeCmd = Get-Command node -ErrorAction SilentlyContinue

Write-Host "=== Cz-lang Benchmark Harness (runs=$Runs, Vlang=$(if($vCmd){$vCmd.Source}else{'not installed'})) ==="
$results = @()

foreach ($w in $workloads) {
    $src = Join-Path $benchDir "$w.cz"
    $row = [ordered]@{ Workload = $w }

    foreach ($opt in 0, 1) {
        $out = Join-Path $tmp "${w}_opt${opt}.exe"
        $csw = [System.Diagnostics.Stopwatch]::StartNew()
        & $CzExe build $src --target=win-x64 "--opt=$opt" -o $out
        $crc = $LASTEXITCODE
        $csw.Stop()
        if ($crc -ne 0) { throw "Compile failed: $w opt=$opt" }
        $sz = (Get-Item $out).Length
        $rt = Measure-Exe $out $Runs
        $row["cz_opt${opt}_comp_ms"] = [math]::Round($csw.Elapsed.TotalMilliseconds, 1)
        $row["cz_opt${opt}_size_B"]  = $sz
        $row["cz_opt${opt}_run_ms"]  = $rt
    }

    if ($vCmd) {
        $vSrc = Join-Path $benchDir "$w.v"
        $vOut = Join-Path $tmp "${w}_v.exe"
        $csw = [System.Diagnostics.Stopwatch]::StartNew()
        & $vCmd.Source -prod $vSrc -o $vOut
        $vrc = $LASTEXITCODE
        $csw.Stop()
        if ($vrc -eq 0) {
            $row['v_prod_comp_ms'] = [math]::Round($csw.Elapsed.TotalMilliseconds, 1)
            $row['v_prod_size_B']  = (Get-Item $vOut).Length
            $row['v_prod_run_ms']  = Measure-Exe $vOut $Runs
        }
    }
    $results += [pscustomobject]$row
}

$results | Format-Table -AutoSize

# WASM32 benchmark via Node.js
$wasmSrc = Join-Path $benchDir '06_wasm_compute.cz'
$wasmOut = Join-Path $tmp '06_wasm_compute.wasm'
$csw = [System.Diagnostics.Stopwatch]::StartNew()
& $CzExe build $wasmSrc --target=wasm32 --opt=1 -o $wasmOut
$wrc = $LASTEXITCODE
$csw.Stop()
if ($wrc -ne 0) { throw "WASM compile failed" }
$wSize = (Get-Item $wasmOut).Length
$wComp = [math]::Round($csw.Elapsed.TotalMilliseconds, 1)
if ($nodeCmd) {
    $jsPath = Join-Path $tmp 'run_wasm.mjs'
    $wUrl = $wasmOut -replace '\\', '/'
    Set-Content -Path $jsPath -Encoding UTF8 -Value @"
import fs from 'node:fs';
const bytes = fs.readFileSync('$wUrl');
const { instance } = await WebAssembly.instantiate(bytes, {});
const fn = instance.exports.main || instance.exports._start;
const times = [];
for (let i = 0; i < $Runs; i++) {
  const t0 = performance.now();
  const r = fn();
  const t1 = performance.now();
  if (r !== 0) { console.error('WASM rc=' + r); process.exit(1); }
  times.push(t1 - t0);
}
times.sort((a, b) => a - b);
console.log(times[Math.floor(times.length / 2)].toFixed(2));
"@
    $wRun = (& $nodeCmd.Source $jsPath).Trim()
    if ($LASTEXITCODE -ne 0) { throw "WASM run failed" }
    Write-Host "WASM32 06_wasm_compute: comp=${wComp}ms size=${wSize}B run=${wRun}ms (Node.js)"
} else {
    Write-Host "WASM32 06_wasm_compute: comp=${wComp}ms size=${wSize}B (node not installed)"
}

# Optional Linux-x64 cross-compile + WSL run
if (-not $SkipLinux -and (Get-Command wsl -ErrorAction SilentlyContinue)) {
    Write-Host "=== Linux-x64 (--opt=1) via WSL ==="
    $wTmp = (& wsl wslpath -u ($tmp -replace '\\', '/')).Trim()
    foreach ($w in $workloads) {
        $src = Join-Path $benchDir "$w.cz"
        $lOut = Join-Path $tmp "${w}_linux"
        & $CzExe build $src --target=linux-x64 --opt=1 -o $lOut
        if ($LASTEXITCODE -ne 0) { throw "Linux compile failed: $w" }
        $lSz = (Get-Item $lOut).Length
        $lRun = (& wsl python3 -c "import subprocess,time,statistics; p='$wTmp/${w}_linux'; ts=[]; [ts.append((lambda t0,r,t1:(r.returncode==0 or exit(1), (t1-t0)*1000)[1])(time.perf_counter(), subprocess.run([p]), time.perf_counter())) for _ in range($Runs)]; print(f'{statistics.median(ts):.2f}')").Trim()
        Write-Host ("  {0,-20} size={1,7}B  run={2,7}ms" -f $w, $lSz, $lRun)
    }
}

Remove-Item -Recurse -Force $tmp
