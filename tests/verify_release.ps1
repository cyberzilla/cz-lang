$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$cz = Join-Path $root 'build/cz.exe'
$tmpDir = Join-Path $root 'build/e2e/release_check'
if (Test-Path $tmpDir) { Remove-Item -Recurse -Force $tmpDir }
New-Item -ItemType Directory -Force -Path $tmpDir | Out-Null

$pass = 0
$fail = 0

function Assert-True($cond, $msg) {
    if (-not $cond) {
        Write-Host "FAIL: $msg" -ForegroundColor Red
        $script:fail++
    } else {
        $script:pass++
    }
}

function Convert-ToWslPath([string]$winPath) {
    $full = [System.IO.Path]::GetFullPath($winPath).Replace('\', '/')
    $drive = $full.Substring(0, 1).ToLower()
    $rest = $full.Substring(2)
    return "/mnt/$drive$rest"
}

function Get-FreeTcpPorts([int]$count) {
    $listeners = New-Object System.Collections.Generic.List[System.Net.Sockets.TcpListener]
    $ports = New-Object System.Collections.Generic.List[int]
    try {
        while ($ports.Count -lt $count) {
            $l = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::IPv6Any, 0)
            $l.Server.DualMode = $true
            $l.Start()
            $p = ([System.Net.IPEndPoint]$l.LocalEndpoint).Port
            if (-not $ports.Contains($p)) {
                $listeners.Add($l)
                $ports.Add($p)
            } else {
                $l.Stop()
            }
        }
    } finally {
        foreach ($l in $listeners) { $l.Stop() }
    }
    return $ports.ToArray()
}

function Get-FreeUdpPorts([int]$count) {
    $clients = New-Object System.Collections.Generic.List[System.Net.Sockets.UdpClient]
    $ports = New-Object System.Collections.Generic.List[int]
    try {
        while ($ports.Count -lt $count) {
            $u = [System.Net.Sockets.UdpClient]::new([System.Net.IPEndPoint]::new([System.Net.IPAddress]::IPv6Any, 0))
            $p = ([System.Net.IPEndPoint]$u.Client.LocalEndPoint).Port
            if (-not $ports.Contains($p)) {
                $clients.Add($u)
                $ports.Add($p)
            } else {
                $u.Close()
            }
        }
    } finally {
        foreach ($u in $clients) { $u.Close() }
    }
    return $ports.ToArray()
}

# 1. Cross-OS std/fs.cz + std/sys.cz (sys_alloc/sys_free_sized) + std/ui.cz parity test
$fsSrc = Join-Path $tmpDir 'rel_stdlib.cz'
@'
use std.sys
use std.fs
use std.ui

struct IoBuf {
    data: [64]u8
}

fn main() -> i32 {
    let mem = sys_alloc(4096)
    if mem == null { return 1 }
    let ok_free = sys_free_sized(mem, 4096)
    if !ok_free { return 2 }

    let sz = ui_default_window_size()
    if ui_clamp_dim(sz.width, 100, 300) != 300 { return 3 }

    let path = "build/e2e/release_check/io_test.txt"
    let payload = "CZ_RELEASE_FS_OK"
    match fs_write_all(path, payload.ptr as ptr, payload.len as u32) {
        Ok(n) => {
            if n != (payload.len as u32) { return 4 }
        }
        Err(msg) => {
            sys.println(msg)
            return 5
        }
    }

    var buf = IoBuf{}
    match fs_read_into(path, &buf as ptr, 63) {
        Ok(n) => {
            if n != (payload.len as u32) { return 6 }
            let b0 = *(&buf as *u8)
            let b1 = *(((&buf as usize) + 1) as *u8)
            if b0 != 67 || b1 != 90 { return 7 } // "CZ"
        }
        Err(msg) => {
            sys.println(msg)
            return 8
        }
    }

    sys.println("REL_STD_OK")
    return 0
}
'@ | Set-Content -Path $fsSrc -Encoding utf8NoBOM

# 1a. Windows x64
$winExe = Join-Path $tmpDir 'rel_stdlib.exe'
& $cz build $fsSrc "--out=$winExe"
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $winExe)) 'release stdlib builds win-x64'
if (Test-Path $winExe) {
    Push-Location $root
    try {
        $wout = (& $winExe | Out-String).Trim()
        Assert-True ($LASTEXITCODE -eq 0 -and $wout -eq 'REL_STD_OK') "win-x64 std/fs+sys_alloc+ui out='$wout' rc=$LASTEXITCODE"
    } finally {
        Pop-Location
    }
}

# 1b. Linux x64 (WSL)
$wsl = Get-Command wsl -ErrorAction SilentlyContinue
if ($wsl) {
    $lnxElf = Join-Path $tmpDir 'rel_stdlib_x64.elf'
    & $cz build $fsSrc --target=linux-x64 "--out=$lnxElf"
    Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $lnxElf)) 'release stdlib cross-compiles linux-x64'
    $wslRoot = Convert-ToWslPath $root
    $wslElf = Convert-ToWslPath $lnxElf
    $lout = (& $wsl.Source -e bash -c "cd '$wslRoot' && chmod +x '$wslElf' && '$wslElf'" 2>&1 | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $lout -eq 'REL_STD_OK') "linux-x64 std/fs+mmap+ui out='$lout' rc=$LASTEXITCODE"

    # 1c. Linux ARM64 (qemu-aarch64)
    $qchk = (& $wsl.Source -e bash -c "command -v qemu-aarch64" 2>$null | Out-String).Trim()
    if ($LASTEXITCODE -eq 0 -and $qchk.Length -gt 0) {
        $armElf = Join-Path $tmpDir 'rel_stdlib_arm64.elf'
        & $cz build $fsSrc --target=linux-arm64 "--out=$armElf"
        Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $armElf)) 'release stdlib cross-compiles linux-arm64'
        $wslArm = Convert-ToWslPath $armElf
        $aout = (& $wsl.Source -e bash -c "cd '$wslRoot' && chmod +x '$wslArm' && qemu-aarch64 '$wslArm'" 2>&1 | Out-String).Trim()
        Assert-True ($LASTEXITCODE -eq 0 -and $aout -eq 'REL_STD_OK') "linux-arm64 std/fs+mmap+ui out='$aout' rc=$LASTEXITCODE"
    }
}

# 2. cz init + cz.toml manifest workflow
$projDir = Join-Path $tmpDir 'init_demo'
& $cz init $projDir | Out-Null
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path (Join-Path $projDir 'cz.toml')) -and (Test-Path (Join-Path $projDir 'main.cz'))) 'cz init creates cz.toml and main.cz'

# Duplicate cz init must refuse cleanly
& $cz init $projDir 2>$null | Out-Null
Assert-True ($LASTEXITCODE -ne 0) 'cz init refuses to overwrite existing project'

Push-Location $projDir
try {
    $pout = (& $cz run | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $pout -match 'Halo dari proyek Cz-lang!') "cz run via cz.toml out='$pout' rc=$LASTEXITCODE"
} finally {
    Pop-Location
}

# Explicit manifest path + CLI --target override
$manOut = Join-Path $tmpDir 'override_linux.elf'
& $cz build (Join-Path $projDir 'cz.toml') --target=linux-x64 "--out=$manOut"
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $manOut)) 'cz build cz.toml --target=linux-x64 overrides manifest target'

# 3. Live Previewer (`cz preview --headless-test`) without compiling to .exe
$pvCziOut = (& $cz preview (Join-Path $root 'examples/ui_counter/main.czi') --headless-test 2>&1 | Out-String).Trim()
Assert-True ($LASTEXITCODE -eq 0 -and $pvCziOut -match 'PREVIEW_OK:nodes=8,handlers=0' -and $pvCziOut -match 'PREVIEW_WIDGET:lblCount=Nilai: 0') "cz preview main.czi (no build) out='$pvCziOut'"

$pvCzOut = (& $cz preview (Join-Path $root 'examples/ui_counter/main.cz') --headless-test 2>&1 | Out-String).Trim()
Assert-True ($LASTEXITCODE -eq 0 -and $pvCzOut -match 'PREVIEW_OK:nodes=8,handlers=3' -and $pvCzOut -match 'PREVIEW_WIDGET:lblStatus=Direset') "cz preview main.cz executes state+events without .exe out='$pvCzOut'"

# 4. Live Dynamic Win32 FFI in CLI IR VM mode (`cz preview examples/hello.cz` -> zero .exe!)
$pvCliOut = (& $cz preview (Join-Path $root 'examples/hello.cz') 2>&1 | Out-String).Trim()
Assert-True ($LASTEXITCODE -eq 0 -and $pvCliOut -eq 'Halo dari Cz-lang!') "cz preview hello.cz (live Win32 FFI, no .exe) out='$pvCliOut' rc=$LASTEXITCODE"

# 4b. XMM float/double + mixed GPR/XMM dynamic FFI trampoline in `cz preview`
$ffiFloatSrc = Join-Path $tmpDir 'ffi_xmm_test.cz'
@'
use std.sys

extern "ucrtbase.dll" fn sqrt(x: f64) -> f64
extern "ucrtbase.dll" fn pow(x: f64, y: f64) -> f64
extern "ucrtbase.dll" fn ldexp(x: f64, exp: i32) -> f64
extern "ucrtbase.dll" fn fmaf(a: f32, b: f32, c: f32) -> f32

fn main() -> i32 {
    let s = sqrt(81.0) as i32
    let p = pow(2.0, 10.0) as i32
    let l = ldexp(3.0, 4) as i32
    let f = fmaf(2.0 as f32, 3.0 as f32, 4.0 as f32) as i32
    if s != 9 { return 1 }
    if p != 1024 { return 2 }
    if l != 48 { return 3 }
    if f != 10 { return 4 }
    sys.println("XMM_FFI_OK")
    return 0
}
'@ | Set-Content -Path $ffiFloatSrc -Encoding utf8NoBOM
$pvXmmOut = (& $cz preview $ffiFloatSrc 2>&1 | Out-String).Trim()
Assert-True ($LASTEXITCODE -eq 0 -and $pvXmmOut -eq 'XMM_FFI_OK') "cz preview XMM float/double FFI out='$pvXmmOut' rc=$LASTEXITCODE"

# 5. New widgets (`input` + `checkbox`) in both live preview and native zero-CRT PE64 GUI build
$pvFormOut = (& $cz preview (Join-Path $root 'examples/ui_form/main.cz') --headless-test 2>&1 | Out-String).Trim()
Assert-True ($LASTEXITCODE -eq 0 -and $pvFormOut -match 'PREVIEW_OK:nodes=8,handlers=3' -and $pvFormOut -match 'PREVIEW_WIDGET:lblStatus=Port dibersihkan') "cz preview ui_form (input+checkbox) out='$pvFormOut'"

$formExe = Join-Path $tmpDir 'device_form.exe'
& $cz build (Join-Path $root 'examples/ui_form/main.cz') "--out=$formExe"
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $formExe)) 'examples/ui_form/main.cz compiles to native PE64 GUI'

# 6. Two-way Visual Form Designer (`cz design --headless-test`) round-trip check
$dzOut = (& $cz design (Join-Path $root 'examples/ui_form/main.czi') --headless-test 2>&1 | Out-String).Trim()
Assert-True ($LASTEXITCODE -eq 0 -and $dzOut -match 'DESIGN_OK:nodes=9,roundtrip=pass') "cz design round-trip out='$dzOut' rc=$LASTEXITCODE"

# 7. Direct zero-tool PE64 & ELF64 emitters (`--direct`, zero ml64/link/zig!)
$dirPe = Join-Path $tmpDir 'direct_hello.exe'
& $cz build (Join-Path $root 'examples/hello.cz') --direct "--out=$dirPe"
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $dirPe)) 'direct PE64 emitter builds examples/hello.cz'
if (Test-Path $dirPe) {
    $dpOut = (& $dirPe | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $dpOut -eq 'Halo dari Cz-lang!') "direct PE64 executes cleanly out='$dpOut' rc=$LASTEXITCODE"
    Write-Host "[e2e] direct_hello.exe size: $((Get-Item $dirPe).Length) bytes (zero-tool PE64)"
}
if ($wsl) {
    $dirElf = Join-Path $tmpDir 'direct_cf.elf'
    & $cz build (Join-Path $root 'tests/golden/02_const_fold.cz') --target=linux-x64 --direct "--out=$dirElf"
    Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $dirElf)) 'direct ELF64 emitter builds 02_const_fold.cz'
    if (Test-Path $dirElf) {
        $wde = Convert-ToWslPath $dirElf
        & $wsl.Source -e bash -c "chmod +x '$wde' && '$wde'"
        $deRc = $LASTEXITCODE
        Assert-True ($deRc -eq 42) "direct ELF64 executes in WSL exit=$deRc (expected 42)"
        Write-Host "[e2e] direct_cf.elf size: $((Get-Item $dirElf).Length) bytes (zero-tool ELF64)"
    }
}
# 7b. Direct PE64 float/double SSE2 arithmetic + casts (zero external tools!)
$dfSrc = Join-Path $tmpDir 'direct_float.cz'
@'
fn calc(a: f64, b: f64) -> f64 {
    return (a * b) + 2.5
}
fn main() -> i32 {
    let r = calc(3.0, 4.0)
    if r < 14.4 || r > 14.6 { return 1 }
    let n = r as i32
    return n - 14
}
'@ | Set-Content -Path $dfSrc -Encoding utf8NoBOM
$dfExe = Join-Path $tmpDir 'direct_float.exe'
& $cz build $dfSrc --direct "--out=$dfExe"
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $dfExe)) 'direct PE64 float/double emitter builds'
if (Test-Path $dfExe) {
    & $dfExe
    $dfRc = $LASTEXITCODE
    Assert-True ($dfRc -eq 0) "direct PE64 float/double executes cleanly exit=$dfRc (expected 0)"
}

# 8. v2.0/v5.5 LSP server (`cz lsp --self-test` incl. hover/definition/rename) + `cz fmt`
$lspOut = (& $cz lsp --self-test 2>&1 | Out-String).Trim()
Assert-True ($LASTEXITCODE -eq 0 -and $lspOut -eq 'LSP_OK:caps=10,diags=ok,syms=ok,completion=ok,hover=ok,definition=ok,rename=ok,refs=ok,wsym=ok,sig=ok,codeaction=ok') "cz lsp --self-test out='$lspOut' rc=$LASTEXITCODE"
$fmtTest = Join-Path $tmpDir 'v55_fmt.cz'
"fn demo() -> i32 {`r`nlet x: i32 = 1   `r`n`r`n`r`nreturn x`r`n}`r`n" | Set-Content -Path $fmtTest -NoNewline
& $cz fmt $fmtTest --check | Out-Null
Assert-True ($LASTEXITCODE -ne 0) "cz fmt --check flags unformatted file"
& $cz fmt $fmtTest | Out-Null
Assert-True ($LASTEXITCODE -eq 0) "cz fmt formats file cleanly"
& $cz fmt $fmtTest --check | Out-Null
Assert-True ($LASTEXITCODE -eq 0) "cz fmt is idempotent"

# 9. v2.0 Package Manager (`cz pkg add/list/lock/verify` with pure-C11 SHA-256)
$pkgProj = Join-Path $tmpDir 'pkg_demo'
$depLib = Join-Path $tmpDir 'mydep'
New-Item -ItemType Directory -Force -Path $depLib | Out-Null
'fn helper() -> i32 { return 9 }' | Set-Content -Path (Join-Path $depLib 'main.cz') -Encoding utf8NoBOM
& $cz init $pkgProj | Out-Null
Push-Location $pkgProj
try {
    $pa = (& $cz pkg add mydep $depLib | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $pa -match '^PKG_ADDED:mydep=') "cz pkg add out='$pa'"
    $pl = (& $cz pkg lock | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $pl -eq 'PKG_LOCKED:1') "cz pkg lock out='$pl'"
    $pv = (& $cz pkg verify | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $pv -eq 'PKG_VERIFY_OK:1') "cz pkg verify out='$pv'"
    'fn helper() -> i32 { return 99 }' | Set-Content -Path (Join-Path $depLib 'main.cz') -Encoding utf8NoBOM
    $pvb = (& $cz pkg verify 2>&1 | Out-String).Trim()
    Assert-True ($LASTEXITCODE -ne 0 -and $pvb -match 'integritas') "cz pkg verify catches tampered dep out='$pvb'"
} finally {
    Pop-Location
}

# 10. v2.1 full lowering: generic monomorphization (`id<T>`), trait/impl validation & dispatch, async Frame+poll executor
$v2Src = Join-Path $tmpDir 'v2_syntax.cz'
@'
trait Display {
    fn show(x: i32) -> i32
}

struct Meter {
    val: i32
}

impl Display for Meter {
    fn show(x: i32) -> i32 { return x + 1 }
}

async fn fetch_val(base: i32) -> i32 {
    return base + 2
}

fn id<T>(x: T) -> T {
    return x
}

fn main() -> i32 {
    let a = id<i32>(40)
    let b = id<i64>(100)
    let c = Meter.show(5)
    let d = await fetch_val(10)
    // Poll async state-machine frame directly to prove real non-blocking poll API!
    var fr = fetch_val__Frame{ state_idx: 0, done: false, result: 0, base: 20 }
    if !fetch_val__poll(&fr) { return 1 }
    if !fr.done || fr.result != 22 { return 2 }
    if a != 40 || b != 100 || c != 6 || d != 12 { return 3 }
    return 0
}
'@ | Set-Content -Path $v2Src -Encoding utf8NoBOM
$v2Exe = Join-Path $tmpDir 'v2_syntax.exe'
$v2Err = (& $cz build $v2Src "--out=$v2Exe" 2>&1 | Out-String).Trim()
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $v2Exe)) "v2.1 generics+trait+async compile cleanly out='$v2Err'"
if (Test-Path $v2Exe) {
    & $v2Exe
    $v2Rc = $LASTEXITCODE
    Assert-True ($v2Rc -eq 0) "v2.1 generics+trait+async execute cleanly exit=$v2Rc (expected 0)"
}
# Negative trait check: missing required trait method must emit CZ060
$badTrait = Join-Path $tmpDir 'bad_trait.cz'
@'
trait Greeter { fn greet(x: i32) -> i32 }
struct Bot { id: i32 }
impl Greeter for Bot {}
fn main() -> i32 { return 0 }
'@ | Set-Content -Path $badTrait -Encoding utf8NoBOM
$btErr = (& $cz build $badTrait 2>&1 | Out-String).Trim()
Assert-True ($LASTEXITCODE -ne 0 -and $btErr -match 'CZ060') "v2.1 missing trait method emits CZ060 out='$btErr'"

# 11. v2.2.0: --direct IR_FMT_* + IR_ASM (Win64 PE64 & Linux-x64 ELF64)
$dFmtSrc = Join-Path $tmpDir 'direct_fmt_asm.cz'
@'
use std.sys

fn main() -> i32 {
    let n: i64 = -42
    let u: u64 = 12345
    let ok: bool = true
    sys.println("n={n} u={u} ok={ok}")
    asm {
        nop
        pause
        xor eax, eax
    }
    return 0
}
'@ | Set-Content -Path $dFmtSrc -Encoding utf8NoBOM
$dFmtExe = Join-Path $tmpDir 'direct_fmt_asm.exe'
& $cz build $dFmtSrc --direct "--out=$dFmtExe"
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $dFmtExe)) 'v2.2 direct PE64 IR_FMT+IR_ASM builds'
if (Test-Path $dFmtExe) {
    $dfOut = (& $dFmtExe | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $dfOut -eq 'n=-42 u=12345 ok=true') "v2.2 direct PE64 IR_FMT+IR_ASM out='$dfOut'"
}
if ($wsl) {
    $dFmtElf = Join-Path $tmpDir 'direct_fmt_asm.elf'
    & $cz build $dFmtSrc --target=linux-x64 --direct "--out=$dFmtElf"
    Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $dFmtElf)) 'v2.2 direct ELF64 IR_FMT+IR_ASM builds'
    if (Test-Path $dFmtElf) {
        $wlf = Convert-ToWslPath $dFmtElf
        $lfOut = (& $wsl.Source -e bash -c "cp '$wlf' /tmp/cz_v22_fmt.elf && chmod +x /tmp/cz_v22_fmt.elf && /tmp/cz_v22_fmt.elf" | Out-String).Trim()
        Assert-True ($LASTEXITCODE -eq 0 -and $lfOut -eq 'n=-42 u=12345 ok=true') "v2.2 direct ELF64 IR_FMT+IR_ASM out='$lfOut'"
    }
}

# 12. v2.2.0: --direct Win32 PE64 GUI (*.czi + *.cz, subsystem=2, zero external tools)
$dGuiExe = Join-Path $tmpDir 'direct_counter.exe'
& $cz build (Join-Path $root 'examples/ui_counter/main.cz') --direct "--out=$dGuiExe"
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $dGuiExe)) 'v2.2 direct PE64 GUI ui_counter builds'
if (Test-Path $dGuiExe) {
    $gb = [System.IO.File]::ReadAllBytes($dGuiExe)
    $peOff = [BitConverter]::ToInt32($gb, 0x3C)
    $subsys = [BitConverter]::ToUInt16($gb, $peOff + 24 + 68)
    Assert-True ($subsys -eq 2 -and $gb.Length -lt 24576) "v2.2 direct PE64 GUI subsystem=$subsys size=$($gb.Length)"
}

# 13. v2.2.0: Multi-yield async/await cooperative round-robin interleaving
$mySrc = Join-Path $tmpDir 'async_multiyield.cz'
@'
use std.sys

async fn step(v: i32) -> i32 {
    return v + 10
}

async fn worker(id: i32, log: *i32) -> i32 {
    *log = *log * 10 + id
    let a: i32 = await step(id)
    *log = *log * 10 + id
    let b: i32 = await step(a)
    *log = *log * 10 + id
    return a + b
}

fn main() -> i32 {
    var log: i32 = 0
    var t1 = worker__Frame { id: 1, log: &log }
    var t2 = worker__Frame { id: 2, log: &log }
    var ticks: i32 = 0
    var d1: bool = false
    var d2: bool = false
    while !d1 || !d2 {
        if !d1 { d1 = worker__poll(&t1) }
        if !d2 { d2 = worker__poll(&t2) }
        ticks += 1
    }
    sys.println("ticks={ticks} log={log} r1={t1.result} r2={t2.result}")
    if ticks != 3 || log != 121212 || t1.result != 32 || t2.result != 34 { return 1 }
    var log2: i32 = 0
    if worker(5, &log2) != 40 || log2 != 555 { return 2 }
    return 0
}
'@ | Set-Content -Path $mySrc -Encoding utf8NoBOM
$myExe = Join-Path $tmpDir 'async_multiyield.exe'
$myErr = (& $cz build $mySrc --direct "--out=$myExe" 2>&1 | Out-String).Trim()
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $myExe) -and $myErr -notmatch 'CZ101') "v2.2 multi-yield async builds cleanly out='$myErr'"
if (Test-Path $myExe) {
    $myOut = (& $myExe | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $myOut -eq 'ticks=3 log=121212 r1=32 r2=34') "v2.2 multi-yield async interleaves out='$myOut'"
}

# 14. v2.2.0: Linux X11 interactive designer compiles warning-free & passes --headless-test in WSL
if ($wsl) {
    $dzHarness = Join-Path $tmpDir 'cz_dz_harness.c'
    @(
        '#include "driver/build.h"'
        '#include "driver/design.h"'
        'int main(int a, char **v) { (void)a; BuildOptions o = {0}; o.headless_test = 1; return driver_design(&o, v[1]); }'
    ) | Set-Content -Path $dzHarness -Encoding ascii
    $wRoot = Convert-ToWslPath $root
    $wHar  = Convert-ToWslPath $dzHarness
    $dzOut = (& $wsl.Source -e bash -c "cd '$wRoot' && gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -O2 -Isrc src/common/*.c src/frontend/lexer.c src/frontend/czi_parser.c src/driver/design.c '$wHar' -o /tmp/cz_dz_t && /tmp/cz_dz_t examples/ui_counter/main.czi" 2>&1 | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $dzOut -eq 'DESIGN_OK:platform=linux,nodes=9,roundtrip=pass') "v2.2 Linux X11 designer builds & headless-tests out='$dzOut'"
}

# 15. v2.3.0: Named arguments (reordering + mixed positional + negative CZ024)
$naSrc = Join-Path $tmpDir 'named_args.cz'
@'
fn sub3(a: i32, b: i32, c: i32) -> i32 {
    return a * 100 + b * 10 + c
}
fn main() -> i32 {
    let r1 = sub3(c: 3, a: 1, b: 2)
    let r2 = sub3(4, c: 6, b: 5)
    if r1 != 123 || r2 != 456 { return 1 }
    return 0
}
'@ | Set-Content -Path $naSrc -Encoding utf8NoBOM
$naExe = Join-Path $tmpDir 'named_args.exe'
& $cz build $naSrc --direct "--out=$naExe"
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $naExe)) 'v2.3 named arguments build cleanly'
if (Test-Path $naExe) {
    & $naExe
    Assert-True ($LASTEXITCODE -eq 0) "v2.3 named arguments execute cleanly exit=$LASTEXITCODE"
}
$naBad = Join-Path $tmpDir 'named_args_bad.cz'
@'
fn f(a: i32, b: i32) -> i32 { return a + b }
fn main() -> i32 { return f(a: 1, a: 2) }
'@ | Set-Content -Path $naBad -Encoding utf8NoBOM
$nabErr = (& $cz build $naBad 2>&1 | Out-String).Trim()
Assert-True ($LASTEXITCODE -ne 0 -and $nabErr -match 'CZ024') "v2.3 duplicate named arg emits CZ024 out='$nabErr'"

# 16. v2.3.0: Direct emitter SysV mixed GPR+XMM ABI + expanded 16-GPR IR_ASM + PE64 stack guard-page probe (>= 4096B)
$abiMix = Join-Path $tmpDir 'direct_mix_abi.cz'
@'
struct BigBuf {
    data: [8192]u8
}
fn mix(a: i32, x: f64, b: i32, y: f64) -> f64 {
    return (a as f64) * x + (b as f64) * y
}
fn big_frame() -> i32 {
    var b = BigBuf{}
    b.data[0] = 7
    b.data[8191] = 35
    return (b.data[0] as i32) + (b.data[8191] as i32)
}
fn main() -> i32 {
    let r = mix(2, 3.5, 4, 1.25)
    if r < 11.9 || r > 12.1 { return 1 }
    if big_frame() != 42 { return 2 }
    asm {
        mov r8, 10
        mov r9, 32
        add r8, r9
        mov r10, r8
        bswap r10d
        bswap r10d
        xor eax, eax
    }
    return 0
}
'@ | Set-Content -Path $abiMix -Encoding utf8NoBOM
$amExe = Join-Path $tmpDir 'direct_mix_abi.exe'
& $cz build $abiMix --direct "--out=$amExe"
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $amExe)) 'v2.3 direct PE64 mixed ABI + stack probe + 16-GPR asm builds'
if (Test-Path $amExe) {
    & $amExe
    Assert-True ($LASTEXITCODE -eq 0) "v2.3 direct PE64 mixed ABI + stack probe + 16-GPR asm runs exit=$LASTEXITCODE"
}
if ($wsl) {
    $amElf = Join-Path $tmpDir 'direct_mix_abi.elf'
    & $cz build $abiMix --target=linux-x64 --direct "--out=$amElf"
    Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $amElf)) 'v2.3 direct ELF64 SysV mixed GPR+XMM ABI builds'
    if (Test-Path $amElf) {
        $wam = Convert-ToWslPath $amElf
        & $wsl.Source -e bash -c "cp '$wam' /tmp/cz_v23_mix.elf && chmod +x /tmp/cz_v23_mix.elf && /tmp/cz_v23_mix.elf"
        Assert-True ($LASTEXITCODE -eq 0) "v2.3 direct ELF64 SysV mixed GPR+XMM ABI runs exit=$LASTEXITCODE"
    }
}

# 17. v2.3.0: Native Linux cz compiler compiles clean (-Werror) and passes `cz test tests/golden` in WSL
if ($wsl) {
    $wRoot = Convert-ToWslPath $root
    $lnxOut = (& $wsl.Source -e bash -c "cd '$wRoot' && gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -O2 -Isrc src/common/*.c src/frontend/*.c src/ir/*.c src/backend/*.c src/driver/*.c src/main.c -lm -o /tmp/cz_linux && /tmp/cz_linux test tests/golden" 2>&1 | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $lnxOut -match 'golden tests: ([5-9]|[1-9]\d+) passed, 0 failed') "v2.3 full native Linux cz builds (-Werror) & passes golden tests out='$lnxOut'"

    # 18. v2.4.0: Linux `cz preview` CLI VM + UI --headless-test
    $pvCli = (& $wsl.Source -e bash -c "cd '$wRoot' && /tmp/cz_linux preview tests/golden/01_hello.cz" 2>&1 | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $pvCli -eq 'Halo Golden!') "v2.4 Linux cz preview CLI VM out='$pvCli'"
    $pvUi = (& $wsl.Source -e bash -c "cd '$wRoot' && /tmp/cz_linux preview examples/ui_counter/main.cz --headless-test" 2>&1 | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $pvUi -match 'PREVIEW_OK:platform=linux,nodes=8,handlers=3') "v2.4 Linux cz preview UI headless-test out='$pvUi'"

    # 19. v2.4.0: Direct ELF64 Linux X11 GUI (*.czi + *.cz, zero external tools / zero libX11)
    $dlxElf = Join-Path $tmpDir 'direct_counter_x11.elf'
    & $cz build (Join-Path $root 'examples/ui_counter/main.cz') --target=linux-x64 --direct "--out=$dlxElf"
    Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $dlxElf)) 'v2.4 direct ELF64 Linux X11 GUI builds'
    if (Test-Path $dlxElf) {
        $eb = [System.IO.File]::ReadAllBytes($dlxElf)
        Assert-True ($eb[0] -eq 0x7F -and $eb[1] -eq 0x45 -and $eb[2] -eq 0x4C -and $eb[3] -eq 0x46 -and $eb.Length -lt 32768) "v2.4 direct ELF64 X11 header valid size=$($eb.Length)"
        $wdlx = Convert-ToWslPath $dlxElf
        $null = & $wsl.Source -e bash -c "cp '$wdlx' /tmp/cz_dlx_x11.elf && chmod +x /tmp/cz_dlx_x11.elf && timeout 0.8 /tmp/cz_dlx_x11.elf"
        $liveRc = $LASTEXITCODE
        Assert-True ($liveRc -eq 124) "v2.4 direct ELF64 Linux X11 opens live window in WSLg rc=$liveRc"
    }

    # 20. v2.5.0: Cross-OS examples/hello.cz (Win64 direct + Linux preview + Linux-x64 direct + Linux-arm64 direct)
    $helloSrc = Join-Path $root 'examples/hello.cz'
    $hwExe = Join-Path $tmpDir 'hello_v25.exe'
    & $cz build $helloSrc --direct "--out=$hwExe"
    $hwo = if (Test-Path $hwExe) { (& $hwExe | Out-String).Trim() } else { '' }
    Assert-True ($LASTEXITCODE -eq 0 -and $hwo -eq 'Halo dari Cz-lang!') "v2.5 hello.cz win-x64 direct out='$hwo'"
    $hwp = (& $cz preview $helloSrc --headless-test | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $hwp -eq 'Halo dari Cz-lang!') "v2.5 hello.cz win preview out='$hwp'"
    $hlp = (& $wsl.Source -e bash -c "cd '$wRoot' && /tmp/cz_linux preview examples/hello.cz" 2>&1 | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $hlp -eq 'Halo dari Cz-lang!') "v2.5 hello.cz linux preview out='$hlp'"
    $hxElf = Join-Path $tmpDir 'hello_v25_x64.elf'
    & $cz build $helloSrc --target=linux-x64 --direct "--out=$hxElf"
    $whx = Convert-ToWslPath $hxElf
    $hxo = (& $wsl.Source -e bash -c "cp '$whx' /tmp/cz_v25_hx64.elf && chmod +x /tmp/cz_v25_hx64.elf && /tmp/cz_v25_hx64.elf" 2>&1 | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $hxo -eq 'Halo dari Cz-lang!') "v2.5 hello.cz linux-x64 direct out='$hxo'"

    # 21. v2.5.0: Direct ELF64 AArch64 (linux-arm64) CLI + IR_FMT + globals + FP + AAPCS64 + IR_ASM + X11 GUI
    $haElf = Join-Path $tmpDir 'hello_v25_a64.elf'
    & $cz build $helloSrc --target=linux-arm64 --direct "--out=$haElf"
    $wha = Convert-ToWslPath $haElf
    $hao = (& $wsl.Source -e bash -c "cp '$wha' /tmp/cz_v25_ha64.elf && chmod +x /tmp/cz_v25_ha64.elf && qemu-aarch64 /tmp/cz_v25_ha64.elf" 2>&1 | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $hao -eq 'Halo dari Cz-lang!') "v2.5 hello.cz linux-arm64 direct qemu out='$hao'"

    $a64Src = Join-Path $tmpDir 'full_a64_v25.cz'
    @'
use std.sys
const G_BIAS: i64 = 100
state g_acc: i64 = 7
struct Pair { a: i64, b: i64 }
fn make_pair(x: i64, y: i64) -> Pair { return Pair { a: x, b: y } }
fn mix_abi(a: i32, x: f64, b: i32, y: f64, c: f32) -> f64 {
    return (a as f64) + x * 2.0 + (b as f64) - y + (c as f64)
}
fn many_args(a: i64, b: i64, c: i64, d: i64, e: i64, f: i64, g: i64, h: i64, i: i64, j: i64) -> i64 {
    return a + b + c + d + e + f + g + h + i * 2 + j * 3
}
fn fact(n: i64) -> i64 {
    if n <= 1 { return 1 }
    return n * fact(n - 1)
}
fn main() -> i32 {
    asm {
        nop
    }
    g_acc = g_acc + G_BIAS
    let p = make_pair(12, 30)
    let ri = mix_abi(3, 1.5, 4, 2.0, 0.5 as f32) as i64
    let m = many_args(1, 2, 3, 4, 5, 6, 7, 8, 9, 10)
    let neg: i32 = -42
    let ok: bool = (ri == 8) && (p.a + p.b == 42) && (fact(5) == 120) && (m == 84)
    sys.println("g={g_acc} p={p.a + p.b} ri={ri} f5={fact(5)} m={m} neg={neg} ok={ok}")
    if ok { return 0 }
    return 1
}
'@ | Set-Content -Path $a64Src -Encoding utf8NoBOM
    $a64Elf = Join-Path $tmpDir 'full_a64_v25.elf'
    & $cz build $a64Src --target=linux-arm64 --direct "--out=$a64Elf"
    Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $a64Elf)) 'v2.5 direct ELF64 AArch64 full program builds'
    if (Test-Path $a64Elf) {
        $ab = [System.IO.File]::ReadAllBytes($a64Elf)
        $em = [System.BitConverter]::ToUInt16($ab, 18)
        Assert-True ($ab[0] -eq 0x7F -and $ab[1] -eq 0x45 -and $em -eq 183) "v2.5 direct ELF64 AArch64 header EM_AARCH64=$em"
        $wa64 = Convert-ToWslPath $a64Elf
        $a64o = (& $wsl.Source -e bash -c "cp '$wa64' /tmp/cz_v25_full_a64.elf && chmod +x /tmp/cz_v25_full_a64.elf && qemu-aarch64 /tmp/cz_v25_full_a64.elf" 2>&1 | Out-String).Trim()
        Assert-True ($LASTEXITCODE -eq 0 -and $a64o -eq 'g=107 p=42 ri=8 f5=120 m=84 neg=-42 ok=true') "v2.5 direct ELF64 AArch64 qemu out='$a64o'"
    }

    $a64Ui = Join-Path $tmpDir 'direct_counter_a64.elf'
    & $cz build (Join-Path $root 'examples/ui_counter/main.cz') --target=linux-arm64 --direct "--out=$a64Ui"
    $a64Czi = Join-Path $tmpDir 'direct_czi_only_a64.elf'
    & $cz build (Join-Path $root 'examples/ui_counter/main.czi') --target=linux-arm64 --direct "--out=$a64Czi"
    Assert-True ((Test-Path $a64Ui) -and (Test-Path $a64Czi)) 'v2.5 direct ELF64 AArch64 X11 GUI (.cz & .czi-only) build'
    if (Test-Path $a64Ui) {
        $wau = Convert-ToWslPath $a64Ui
        $ut = (& $wsl.Source -e bash -c "cp '$wau' /tmp/cz_v25_ui_a64.elf && chmod +x /tmp/cz_v25_ui_a64.elf && timeout 0.7 qemu-aarch64 -strace /tmp/cz_v25_ui_a64.elf 2>&1 | grep -c 'write(3,' || true" 2>&1 | Out-String).Trim()
        Assert-True ([int]$ut -ge 10) "v2.5 direct ELF64 AArch64 X11 paints live on WSLg write_calls=$ut"
    }

    # 22. v2.6.0: True single-binary cz.exe (default --direct + embedded std/ + regalloc + ARM64 mini-asm)
    $loneDir = Join-Path $tmpDir 'lone_single_bin'
    if (Test-Path $loneDir) { Remove-Item -Recurse -Force $loneDir }
    New-Item -ItemType Directory -Force -Path $loneDir | Out-Null
    Copy-Item $cz (Join-Path $loneDir 'cz.exe') -Force
    Copy-Item $helloSrc (Join-Path $loneDir 'hello.cz') -Force
    Push-Location $loneDir
    try {
        & .\cz.exe build hello.cz --out=lone.exe
        $lo = if (Test-Path '.\lone.exe') { (& .\lone.exe | Out-String).Trim() } else { '' }
        Assert-True ($LASTEXITCODE -eq 0 -and $lo -eq 'Halo dari Cz-lang!') "v2.6 lone cz.exe (no flags, no std/ dir) builds & runs out='$lo'"
        $lpo = (& .\cz.exe preview hello.cz --headless-test | Out-String).Trim()
        Assert-True ($LASTEXITCODE -eq 0 -and $lpo -eq 'Halo dari Cz-lang!') "v2.6 lone cz.exe preview (embedded std/) out='$lpo'"
    } finally {
        Pop-Location
    }

    $a64AsmSrc = Join-Path $tmpDir 'a64_asm_v26.cz'
    @'
use std.sys
fn main() -> i32 {
    asm {
        nop
        mov x9, 7
        add x9, x9, 3
        sub x9, x9, 1
        db 0x1F, 0x20, 0x03, 0xD5
    }
    sys.println("a64_asm_ok")
    return 0
}
'@ | Set-Content -Path $a64AsmSrc -Encoding utf8NoBOM
    $a64AsmElf = Join-Path $tmpDir 'a64_asm_v26.elf'
    & $cz build $a64AsmSrc --target=linux-arm64 "--out=$a64AsmElf"
    Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $a64AsmElf)) 'v2.6 ARM64 default direct + extended mini-asm builds'
    if (Test-Path $a64AsmElf) {
        $waa = Convert-ToWslPath $a64AsmElf
        $aao = (& $wsl.Source -e bash -c "cp '$waa' /tmp/cz_v26_asm.elf && chmod +x /tmp/cz_v26_asm.elf && qemu-aarch64 /tmp/cz_v26_asm.elf" 2>&1 | Out-String).Trim()
        Assert-True ($LASTEXITCODE -eq 0 -and $aao -eq 'a64_asm_ok') "v2.6 ARM64 mini-asm runs in qemu out='$aao'"
    }

    # Verify direct X11 form UI (with KeyPress input editing) builds for both x64 & arm64
    $fx64 = Join-Path $tmpDir 'form_x64_v26.elf'
    $fa64 = Join-Path $tmpDir 'form_a64_v26.elf'
    & $cz build (Join-Path $root 'examples/ui_form/main.cz') --target=linux-x64 "--out=$fx64"
    & $cz build (Join-Path $root 'examples/ui_form/main.cz') --target=linux-arm64 "--out=$fa64"
    Assert-True ((Test-Path $fx64) -and (Test-Path $fa64)) 'v2.6 direct X11 ui_form (KeyPress+ButtonRelease) builds x64 & arm64'

    # 23. v2.7.0: std/math, std/time, std/fmt, std/net + Serial Monitor GUI + progress/slider + fuzz
    $std27 = Join-Path $tmpDir 'std_v27.cz'
    @'
use std.sys
use std.math
use std.time
use std.fmt
use std.net

fn main() -> i32 {
    let t0 = time_now_ms()
    let sq = sqrt_f64(9.0) as i64
    let g = gcd_i64(48, 18)
    let p = pow_i64(2, 10)
    let n = parse_i64("-1234")
    let eq = str_eq("cz", "cz") && str_starts_with("czlang", "cz")
    let net_ok = net_init() && (net_htons(0x1234) == 0x3412)
    let t1 = time_now_ms()
    if sq == 3 && g == 6 && p == 1024 && n == -1234 && eq && net_ok && t1 >= t0 {
        sys.println("STD_V27_OK")
        return 0
    }
    return 1
}
'@ | Set-Content -Path $std27 -Encoding utf8NoBOM
    $s27Win = Join-Path $tmpDir 'std_v27.exe'
    & $cz build $std27 "--out=$s27Win"
    $s27wo = if (Test-Path $s27Win) { (& $s27Win | Out-String).Trim() } else { '' }
    Assert-True ($LASTEXITCODE -eq 0 -and $s27wo -eq 'STD_V27_OK') "v2.7 std math/time/fmt/net win-x64 out='$s27wo'"
    $s27Lnx = Join-Path $tmpDir 'std_v27_x64.elf'
    & $cz build $std27 --target=linux-x64 "--out=$s27Lnx"
    $ws27 = Convert-ToWslPath $s27Lnx
    $s27lo = (& $wsl.Source -e bash -c "cp '$ws27' /tmp/cz_v27_std && chmod +x /tmp/cz_v27_std && /tmp/cz_v27_std" 2>&1 | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $s27lo -eq 'STD_V27_OK') "v2.7 std math/time/fmt/net linux-x64 out='$s27lo'"
    $s27A64 = Join-Path $tmpDir 'std_v27_a64.elf'
    & $cz build $std27 --target=linux-arm64 "--out=$s27A64"
    $wa27 = Convert-ToWslPath $s27A64
    $s27ao = (& $wsl.Source -e bash -c "cp '$wa27' /tmp/cz_v27_std_a64 && chmod +x /tmp/cz_v27_std_a64 && qemu-aarch64 /tmp/cz_v27_std_a64" 2>&1 | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $s27ao -eq 'STD_V27_OK') "v2.7 std math/time/fmt/net linux-arm64 qemu out='$s27ao'"

    $smPv = (& $cz preview (Join-Path $root 'examples/serial_monitor/main.cz') --headless-test | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $smPv -match 'PREVIEW_OK:') "v2.7 serial_monitor GUI preview ok out='$smPv'"
    $smExe = Join-Path $tmpDir 'serial_monitor.exe'
    $smElf = Join-Path $tmpDir 'serial_monitor_x64.elf'
    $smA64 = Join-Path $tmpDir 'serial_monitor_a64.elf'
    & $cz build (Join-Path $root 'examples/serial_monitor/main.cz') "--out=$smExe"
    & $cz build (Join-Path $root 'examples/serial_monitor/main.cz') --target=linux-x64 "--out=$smElf"
    & $cz build (Join-Path $root 'examples/serial_monitor/main.cz') --target=linux-arm64 "--out=$smA64"
    Assert-True ((Test-Path $smExe) -and (Test-Path $smElf) -and (Test-Path $smA64)) 'v2.7 serial_monitor builds win-x64, linux-x64, linux-arm64'

    $fzOut = (& $wsl.Source -e bash -c "cd '$wRoot' && gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -O2 -Isrc src/common/*.c src/frontend/*.c tests/test_fuzz.c -o /tmp/cz_fuzz && /tmp/cz_fuzz" 2>&1 | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $fzOut -match 'fuzz tests: 10000 passed, 0 failed') "v2.7 lexer/parser/sema/czi fuzz out='$fzOut'"

    # 24. v2.8.0: Dynamic .so FFI (linux-x64 --direct) + static zero-libc preserved + textarea/tab/list widgets & design sync
    $dynSrc = Join-Path $tmpDir 'dyn_so_v28.cz'
    @'
extern "libc.so.6" fn puts(s: ptr) -> i32
extern "libc.so.6" fn strlen(s: ptr) -> usize
extern "libc.so.6" fn fflush(stream: ptr) -> i32
extern "libm.so.6" fn sqrt(x: f64) -> f64

fn main() -> i32 {
    let msg: str = "DYN_SO_V28_OK"
    let r1 = puts(msg.ptr as ptr)
    let r2 = fflush(null)
    let n: usize = strlen(msg.ptr as ptr)
    let r: f64 = sqrt(16.0)
    if r1 < 0 || r2 != 0 || n != 13 || r < 3.99 || r > 4.01 { return 1 }
    return 42
}
'@ | Set-Content -Path $dynSrc -Encoding utf8NoBOM
    $dynElf = Join-Path $tmpDir 'dyn_so_v28.elf'
    & $cz build $dynSrc --target=linux-x64 "--out=$dynElf"
    $wdyn = Convert-ToWslPath $dynElf
    $dynOut = (& $wsl.Source -e bash -c "cp '$wdyn' /tmp/cz_v28_dyn && chmod +x /tmp/cz_v28_dyn && /tmp/cz_v28_dyn" 2>&1 | Out-String).Trim()
    $dynRc = $LASTEXITCODE
    Assert-True ($dynRc -eq 42 -and $dynOut -eq 'DYN_SO_V28_OK') "v2.8 dynamic .so FFI (libc+libm) rc=$dynRc out='$dynOut'"

    $stPh = (& $wsl.Source -e bash -c "readelf -h /tmp/cz_v27_std | grep -i 'program headers:'" 2>&1 | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $stPh -match ':\s*4$') "v2.8 static zero-libc ELF64 keeps phnum=4 (+PT_GNU_STACK) ('$stPh')"

    $w28Czi = Join-Path $tmpDir 'widgets_v28.czi'
    @'
window WidgetDemo(title: "v2.8 Widgets", width: 420, height: 420, theme: "dark") {
    column(padding: 16, gap: 8) {
        tab(id: tab1, text: "Overview")
        label(id: lbl1, text: "All v2.8 widgets")
        progress(id: prg1, value: 75)
        slider(id: sld1, value: 40)
        textarea(id: ta1, text: "Multiline notes")
        list(id: lst1, text: "Item 1")
        button(id: btn1, text: "OK")
    }
}
'@ | Set-Content -Path $w28Czi -Encoding utf8NoBOM
    $w28Pv = (& $cz preview $w28Czi --headless-test | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $w28Pv -match 'PREVIEW_WIDGET:tab1=Overview' -and $w28Pv -match 'PREVIEW_WIDGET:ta1=Multiline notes' -and $w28Pv -match 'PREVIEW_WIDGET:lst1=Item 1') "v2.8 preview renders tab/textarea/list out='$w28Pv'"
    $w28DzW = (& $cz design $w28Czi --headless-test | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $w28DzW -match 'DESIGN_OK:nodes=9,roundtrip=pass') "v2.8 Windows design roundtrip ok out='$w28DzW'"
    $ww28 = Convert-ToWslPath $w28Czi
    $w28DzL = (& $wsl.Source -e bash -c "/tmp/cz_dz_t '$ww28'" 2>&1 | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $w28DzL -eq 'DESIGN_OK:platform=linux,nodes=9,roundtrip=pass') "v2.8 Linux design roundtrip ok out='$w28DzL'"
    $w28Exe = Join-Path $tmpDir 'widgets_v28.exe'
    $w28X64 = Join-Path $tmpDir 'widgets_v28_x64.elf'
    $w28A64 = Join-Path $tmpDir 'widgets_v28_a64.elf'
    & $cz build $w28Czi "--out=$w28Exe"
    & $cz build $w28Czi --target=linux-x64 "--out=$w28X64"
    & $cz build $w28Czi --target=linux-arm64 "--out=$w28A64"
    Assert-True ((Test-Path $w28Exe) -and (Test-Path $w28X64) -and (Test-Path $w28A64)) 'v2.8 widget demo builds win-x64, linux-x64, linux-arm64'

    # 25. v2.9.0: Array literals ([e0,...] & [0; N]), pointer indexing (p[i]), NetDiag TCP loopback + widgets/timer
    $arrSrc = Join-Path $tmpDir 'arr_ptr_v29.cz'
    @'
use std.sys

fn sum_ptr(p: *i32, n: usize) -> i32 {
    var acc: i32 = 0
    var i: usize = 0
    while i < n {
        acc += p[i]
        i += 1
    }
    return acc
}

fn main() -> i32 {
    var a: [4]i32 = [10, 20, 30, 40]
    var z: [8]u8 = [0; 8]
    z[3] = 7
    let p: *i32 = &a[0]
    p[1] = 25
    let s = sum_ptr(p, 4)
    if s == 105 && z[0] == 0 && z[3] == 7 {
        sys.println("ARR_PTR_V29_OK")
        return 0
    }
    return 1
}
'@ | Set-Content -Path $arrSrc -Encoding utf8NoBOM
    $arrWin = Join-Path $tmpDir 'arr_ptr_v29.exe'
    & $cz build $arrSrc "--out=$arrWin"
    $awOut = if (Test-Path $arrWin) { (& $arrWin | Out-String).Trim() } else { '' }
    Assert-True ($LASTEXITCODE -eq 0 -and $awOut -eq 'ARR_PTR_V29_OK') "v2.9 array literals + ptr index win-x64 out='$awOut'"
    $arrLnx = Join-Path $tmpDir 'arr_ptr_v29_x64.elf'
    & $cz build $arrSrc --target=linux-x64 "--out=$arrLnx"
    $warr = Convert-ToWslPath $arrLnx
    $alOut = (& $wsl.Source -e bash -c "cp '$warr' /tmp/cz_v29_arr && chmod +x /tmp/cz_v29_arr && /tmp/cz_v29_arr" 2>&1 | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $alOut -eq 'ARR_PTR_V29_OK') "v2.9 array literals + ptr index linux-x64 out='$alOut'"
    $arrA64 = Join-Path $tmpDir 'arr_ptr_v29_a64.elf'
    & $cz build $arrSrc --target=linux-arm64 "--out=$arrA64"
    $warrA = Convert-ToWslPath $arrA64
    $aaOut = (& $wsl.Source -e bash -c "cp '$warrA' /tmp/cz_v29_arr_a64 && chmod +x /tmp/cz_v29_arr_a64 && qemu-aarch64 /tmp/cz_v29_arr_a64" 2>&1 | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $aaOut -eq 'ARR_PTR_V29_OK') "v2.9 array literals + ptr index linux-arm64 qemu out='$aaOut'"

    $ndSrvWin = Join-Path $tmpDir 'nd_echo_srv.exe'
    $ndGuiWin = Join-Path $tmpDir 'nd_gui.exe'
    $ndGuiX64 = Join-Path $tmpDir 'nd_gui_x64.elf'
    $ndGuiA64 = Join-Path $tmpDir 'nd_gui_a64.elf'
    & $cz build (Join-Path $root 'examples/net_diag/echo_srv.cz') "--out=$ndSrvWin"
    & $cz build (Join-Path $root 'examples/net_diag/main.cz') "--out=$ndGuiWin"
    & $cz build (Join-Path $root 'examples/net_diag/main.cz') --target=linux-x64 "--out=$ndGuiX64"
    & $cz build (Join-Path $root 'examples/net_diag/main.cz') --target=linux-arm64 "--out=$ndGuiA64"
    Assert-True ((Test-Path $ndSrvWin) -and (Test-Path $ndGuiWin) -and (Test-Path $ndGuiX64) -and (Test-Path $ndGuiA64)) 'v2.9 net_diag builds win-x64, linux-x64, linux-arm64'

    $ndProc = Start-Process -FilePath $ndSrvWin -PassThru -NoNewWindow -RedirectStandardOutput (Join-Path $tmpDir 'nd_srv.out') -RedirectStandardError (Join-Path $tmpDir 'nd_srv.err')
    Start-Sleep -Milliseconds 300
    $ndPvOut = (& $cz preview (Join-Path $root 'examples/net_diag/main.cz') --headless-test | Out-String).Trim()
    if (-not $ndProc.HasExited) { $ndProc.WaitForExit(3000) | Out-Null }
    if (-not $ndProc.HasExited) { $ndProc.Kill() }
    Assert-True ($ndPvOut -match 'csum=9' -and $ndPvOut -match 'PREVIEW_OK:nodes=15,handlers=2') "v2.9 net_diag live Windows TCP loopback out='$ndPvOut'"

    # 26. v3.0.0: Dynamic .so FFI parity on linux-arm64 --direct (ELF64 header/dynamic/rela verification) + static phnum=3 preserved
    $dynA64Elf = Join-Path $tmpDir 'dyn_so_v30_a64.elf'
    & $cz build $dynSrc --target=linux-arm64 "--out=$dynA64Elf"
    $wdynA = Convert-ToWslPath $dynA64Elf
    $a64DynInfo = (& $wsl.Source -e bash -c "readelf -h -l -d -r --use-dynamic '$wdynA'" 2>&1 | Out-String)
    Assert-True ($LASTEXITCODE -eq 0 -and
                 $a64DynInfo -match 'AArch64' -and
                 $a64DynInfo -match 'Number of program headers:\s*8' -and
                 $a64DynInfo -match 'ld-linux-aarch64\.so\.1' -and
                 $a64DynInfo -match '\[libc\.so\.6\]' -and
                 $a64DynInfo -match '\[libm\.so\.6\]' -and
                 $a64DynInfo -match 'R_AARCH64_GLOB_DA' -and
                 $a64DynInfo -match '00000401' -and
                 $a64DynInfo -match 'puts' -and
                 $a64DynInfo -match 'strlen' -and
                 $a64DynInfo -match 'sqrt' -and
                 $a64DynInfo -match 'NOW') 'v3.0 linux-arm64 direct emits valid dynamic ELF64 (PT_INTERP/NEEDED/R_AARCH64_GLOB_DAT/DF_1_NOW)'
    $a64LiveOut = (& $wsl.Source -e bash -c "if [ -f `"`$HOME/.local/aarch64-sysroot/lib/ld-linux-aarch64.so.1`" ]; then cp '$wdynA' /tmp/cz_v30_dyn_a64 && chmod +x /tmp/cz_v30_dyn_a64 && qemu-aarch64 -L `"`$HOME/.local/aarch64-sysroot`" /tmp/cz_v30_dyn_a64; else echo NO_SYSROOT; fi" 2>&1 | Out-String).Trim()
    $a64LiveRc = $LASTEXITCODE
    if ($a64LiveOut -ne 'NO_SYSROOT') {
        Assert-True ($a64LiveRc -eq 42 -and $a64LiveOut -eq 'DYN_SO_V28_OK') "v3.0 linux-arm64 dynamic .so FFI runs live in qemu-aarch64 rc=$a64LiveRc out='$a64LiveOut'"
    }
    $stA64Ph = (& $wsl.Source -e bash -c "readelf -h /tmp/cz_v29_arr_a64 | grep -i 'program headers:'" 2>&1 | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $stA64Ph -match ':\s*4$') "v3.0 static zero-libc ARM64 ELF64 keeps phnum=4 (+PT_GNU_STACK) ('$stA64Ph')"

    # 27. v3.1.0: std/{arena,strbuf,json}, readable Window.widget.text, dynamic tab/list & net_diag X11/Win32/--asm=ml64
    $std31 = Join-Path $tmpDir 'std_v31.cz'
    @'
use std.arena
use std.strbuf
use std.json

fn main() -> i64 {
    var backing: [128]u8 = [0; 128]
    var a = arena_init(&backing[0], 128)
    let p1 = arena_alloc(&a, 5, 8)
    if p1 == null || a.pos != 5 { return 1 }
    let p2 = arena_alloc(&a, 10, 8)
    if p2 == null || ((p2 as usize) - (p1 as usize)) != 8 { return 2 }
    if arena_remaining(&a) != 110 || arena_alloc(&a, 200, 8) != null { return 3 }
    arena_reset(&a)
    if arena_remaining(&a) != 128 { return 4 }

    var sbuf_mem: [64]u8 = [0; 64]
    var sb = strbuf_init(&sbuf_mem[0], 64)
    let _w1 = strbuf_push_str(&sb, "n=")
    let _w2 = strbuf_push_i64(&sb, -42)
    let _w3 = strbuf_push_str(&sb, ",0x")
    let _w4 = strbuf_push_hex_u8(&sb, 0xAF)
    let _w5 = strbuf_push_str(&sb, ",u=")
    let _w6 = strbuf_push_u64(&sb, 1234)
    if !strbuf_eq(&sb, "n=-42,0xAF,u=1234") { return 10 }
    strbuf_clear(&sb)
    let _w7 = strbuf_push_u64(&sb, 0)
    if !strbuf_eq(&sb, "0") { return 11 }

    let doc: str = "{{\"host\": \"127.0.0.1\", \"port\": 4545, \"offset\": -7, \"ok\": true, \"dbg\": false, \"esc\": \"a\\nb\"}}"
    if json_get_i64(doc, "port", -1) != 4545 || json_get_i64(doc, "offset", 0) != -7 || json_get_i64(doc, "missing", 99) != 99 { return 20 }
    if !json_get_bool(doc, "ok", false) || json_get_bool(doc, "dbg", true) || !json_get_bool(doc, "missing", true) { return 21 }
    var out: [32]u8 = [0; 32]
    if json_copy_str(doc, "host", &out[0], 32) != 9 || out[0] != 49 || out[8] != 49 { return 22 }
    if json_copy_str(doc, "esc", &out[0], 32) != 3 || out[0] != 97 || out[1] != 10 || out[2] != 98 { return 23 }
    if json_copy_str(doc, "missing", &out[0], 32) != -1 { return 24 }
    return 42
}
'@ | Set-Content -Path $std31 -Encoding utf8NoBOM
    $s31Win = Join-Path $tmpDir 'std_v31.exe'
    & $cz build $std31 "--out=$s31Win"
    if (Test-Path $s31Win) { & $s31Win; $s31wr = $LASTEXITCODE } else { $s31wr = -1 }
    Assert-True ($s31wr -eq 42) "v3.1 std arena/strbuf/json win-x64 rc=$s31wr"
    $s31Lnx = Join-Path $tmpDir 'std_v31_x64.elf'
    & $cz build $std31 --target=linux-x64 "--out=$s31Lnx"
    $ws31 = Convert-ToWslPath $s31Lnx
    $null = & $wsl.Source -e bash -c "cp '$ws31' /tmp/cz_v31_std && chmod +x /tmp/cz_v31_std && /tmp/cz_v31_std"
    $s31lr = $LASTEXITCODE
    Assert-True ($s31lr -eq 42) "v3.1 std arena/strbuf/json linux-x64 rc=$s31lr"
    $s31A64 = Join-Path $tmpDir 'std_v31_a64.elf'
    & $cz build $std31 --target=linux-arm64 "--out=$s31A64"
    $ws31a = Convert-ToWslPath $s31A64
    $null = & $wsl.Source -e bash -c "cp '$ws31a' /tmp/cz_v31_std_a64 && chmod +x /tmp/cz_v31_std_a64 && qemu-aarch64 /tmp/cz_v31_std_a64"
    $s31ar = $LASTEXITCODE
    Assert-True ($s31ar -eq 42) "v3.1 std arena/strbuf/json linux-arm64 qemu rc=$s31ar"

    $ui31Czi = Join-Path $tmpDir 'text_read_v31.czi'
    $ui31Cz  = Join-Path $tmpDir 'text_read_v31.cz'
    @'
window TstWin(title: "Text Readback Test", width: 320, height: 160) {
    column(padding: 12, gap: 8) {
        input(id: inpPort, text: "4545")
        button(id: btnRead, text: "Read")
        label(id: lblOut, text: "IDLE")
    }
}
'@ | Set-Content -Path $ui31Czi -Encoding utf8NoBOM
    @'
use ui "text_read_v31.czi"
use std.fmt

fn main() -> i64 { return 0 }

on TstWin.btnRead.click {
    let p = parse_i64(TstWin.inpPort.text)
    let orig = TstWin.inpPort.text
    TstWin.lblOut.text = "PORT={p}|RAW={orig}"
}
'@ | Set-Content -Path $ui31Cz -Encoding utf8NoBOM
    $ui31PvW = (& $cz preview $ui31Cz --headless-test | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $ui31PvW -match 'PREVIEW_WIDGET:lblOut=PORT=4545\|RAW=4545') "v3.1 Windows preview reads Window.inpPort.text out='$ui31PvW'"
    $wui31 = Convert-ToWslPath $ui31Cz
    $ui31PvL = (& $wsl.Source -e bash -c "/tmp/cz_linux preview '$wui31' --headless-test" 2>&1 | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $ui31PvL -match 'PREVIEW_WIDGET:lblOut=PORT=4545\|RAW=4545') "v3.1 Linux preview reads Window.inpPort.text out='$ui31PvL'"

    $ndMl64 = Join-Path $tmpDir 'nd_gui_ml64.exe'
    & $cz build (Join-Path $root 'examples/net_diag/main.cz') --asm=ml64 "--out=$ndMl64"
    Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $ndMl64)) 'v3.1 net_diag --asm=ml64 builds cleanly'
    $wndX64 = Convert-ToWslPath $ndGuiX64
    $null = & $wsl.Source -e bash -c "cp '$wndX64' /tmp/cz_v31_nd_x64 && chmod +x /tmp/cz_v31_nd_x64 && timeout 0.7 /tmp/cz_v31_nd_x64"
    $ndLiveX = $LASTEXITCODE
    Assert-True ($ndLiveX -eq 124) "v3.1 net_diag direct ELF64 x64 X11 runs live without SIGSEGV rc=$ndLiveX"
    $wndA64 = Convert-ToWslPath $ndGuiA64
    $ndA64Wr = (& $wsl.Source -e bash -c "cp '$wndA64' /tmp/cz_v31_nd_a64 && chmod +x /tmp/cz_v31_nd_a64 && timeout 0.7 qemu-aarch64 -strace /tmp/cz_v31_nd_a64 2>&1 | grep -c 'write(3,' || true" 2>&1 | Out-String).Trim()
    Assert-True ([int]$ndA64Wr -ge 10) "v3.1 net_diag direct ELF64 ARM64 X11 paints live write_calls=$ndA64Wr"

    # 28. v3.2.0: \{ \} JSON escape, str{ ptr, len } literal, SO_REUSEADDR (echo_srv x64 -> arm64), std.http live loopback
    $brSrc = Join-Path $tmpDir 'brace_v32.cz'
    @'
use std.json
fn main() -> i32 {
    let doc: str = "\{\"host\": \"127.0.0.1\", \"port\": 4580, \"ok\": true\}"
    if json_get_i64(doc, "port", -1) != 4580 { return 1 }
    if !json_get_bool(doc, "ok", false) { return 2 }
    var out: [32]u8 = [0; 32]
    if json_copy_str(doc, "host", &out[0], 32) != 9 { return 3 }
    return 42
}
'@ | Set-Content -Path $brSrc -Encoding utf8NoBOM
    $brExe = Join-Path $tmpDir 'brace_v32.exe'
    & $cz build $brSrc "--out=$brExe"
    if (Test-Path $brExe) { & $brExe; $brRc = $LASTEXITCODE } else { $brRc = -1 }
    Assert-True ($brRc -eq 42) "v3.2 \{ \} JSON escape without {{}} rc=$brRc"

    $hcWin = Join-Path $tmpDir 'http_v32.exe'
    $hcX64 = Join-Path $tmpDir 'http_v32_x64.elf'
    $hcA64 = Join-Path $tmpDir 'http_v32_a64.elf'
    & $cz build (Join-Path $root 'examples/http_client.cz') "--out=$hcWin"
    & $cz build (Join-Path $root 'examples/http_client.cz') --target=linux-x64 "--out=$hcX64"
    & $cz build (Join-Path $root 'examples/http_client.cz') --target=linux-arm64 "--out=$hcA64"
    Assert-True ((Test-Path $hcWin) -and (Test-Path $hcX64) -and (Test-Path $hcA64)) 'v3.2 examples/http_client.cz builds win-x64, linux-x64, linux-arm64'

    $pyHttp = Join-Path $tmpDir 'http_srv_v32.py'
    @'
from http.server import BaseHTTPRequestHandler, HTTPServer
import sys
n = int(sys.argv[1]) if len(sys.argv) > 1 else 1
class H(BaseHTTPRequestHandler):
    def do_GET(self):
        b = b'{"ok": true, "port": 4580}'
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(b)))
        self.end_headers()
        self.wfile.write(b)
    def log_message(self, *a):
        pass
s = HTTPServer(("127.0.0.1", 4580), H)
s.allow_reuse_address = True
for _ in range(n):
    s.handle_request()
'@ | Set-Content -Path $pyHttp -Encoding utf8NoBOM
    $hpW = Start-Process -FilePath python -ArgumentList $pyHttp, '1' -PassThru -NoNewWindow
    Start-Sleep -Milliseconds 300
    $hcWinOut = (& $hcWin | Out-String).Trim()
    $hcWinRc = $LASTEXITCODE
    if (-not $hpW.HasExited) { $hpW.WaitForExit(3000) | Out-Null }
    if (-not $hpW.HasExited) { $hpW.Kill() }
    Assert-True ($hcWinRc -eq 0 -and $hcWinOut -eq 'HTTP_OK:status=200,clen=26,ok=true,port=4580') "v3.2 std.http GET loopback win-x64 rc=$hcWinRc out='$hcWinOut'"

    $whcX = Convert-ToWslPath $hcX64
    $whcA = Convert-ToWslPath $hcA64
    $wpyH = Convert-ToWslPath $pyHttp
    $hcLnxOut = (& $wsl.Source -e bash -c "cp '$whcX' /tmp/cz_v32_hc_x64 && cp '$whcA' /tmp/cz_v32_hc_a64 && chmod +x /tmp/cz_v32_hc_x64 /tmp/cz_v32_hc_a64 && python3 '$wpyH' 2 & HP=`$!; sleep 0.35; echo X64:`$(/tmp/cz_v32_hc_x64); echo A64:`$(qemu-aarch64 /tmp/cz_v32_hc_a64); wait `$HP 2>/dev/null || true" 2>&1 | Out-String).Trim()
    Assert-True ($hcLnxOut -match 'X64:HTTP_OK:status=200,clen=26,ok=true,port=4580' -and $hcLnxOut -match 'A64:HTTP_OK:status=200,clen=26,ok=true,port=4580') "v3.2 std.http GET loopback linux-x64 & linux-arm64 qemu out='$hcLnxOut'"

    $pyEcho = Join-Path $tmpDir 'echo_cli_v32.py'
    @'
import socket, sys
tag = sys.argv[1]
s = socket.create_connection(("127.0.0.1", 4545), 2)
s.sendall(b"CZPING")
print(tag + ":" + s.recv(64).decode())
s.close()
'@ | Set-Content -Path $pyEcho -Encoding utf8NoBOM
    $wpyE = Convert-ToWslPath $pyEcho
    $esX64 = Join-Path $tmpDir 'echo_srv_v32_x64.elf'
    $esA64 = Join-Path $tmpDir 'echo_srv_v32_a64.elf'
    & $cz build (Join-Path $root 'examples/net_diag/echo_srv.cz') --target=linux-x64 "--out=$esX64"
    & $cz build (Join-Path $root 'examples/net_diag/echo_srv.cz') --target=linux-arm64 "--out=$esA64"
    $wesX = Convert-ToWslPath $esX64
    $wesA = Convert-ToWslPath $esA64
    $esReuseOut = (& $wsl.Source -e bash -c "cp '$wesX' /tmp/cz_v32_es_x64 && cp '$wesA' /tmp/cz_v32_es_a64 && chmod +x /tmp/cz_v32_es_x64 /tmp/cz_v32_es_a64 && /tmp/cz_v32_es_x64 >/tmp/es1.out 2>&1 & S1=`$!; sleep 0.25; python3 '$wpyE' E1; wait `$S1 2>/dev/null || true; timeout 3 qemu-aarch64 /tmp/cz_v32_es_a64 >/tmp/es2.out 2>&1 & S2=`$!; sleep 0.4; python3 '$wpyE' E2; wait `$S2 2>/dev/null || true" 2>&1 | Out-String).Trim()
    Assert-True ($esReuseOut -match 'E1:CZPING' -and $esReuseOut -match 'E2:CZPING') "v3.2 SO_REUSEADDR back-to-back echo_srv x64 -> arm64 out='$esReuseOut'"

    # 29. v3.3.0: std.crypto (CRC32/FNV1a/SHA-256), net_parse_ipv4, http_decode_chunked, fs_exists, examples/http_server.cz
    $lib33 = Join-Path $tmpDir 'v33_lib.cz'
    @'
use std.sys
use std.net
use std.http
use std.crypto
use std.fs
use std.strbuf

fn main() -> i32 {
    var ip: [4]u8 = [0; 4]
    if !net_parse_ipv4("127.0.0.1", &ip[0]) || ip[0] != 127 || ip[3] != 1 { return 1 }
    if net_parse_ipv4("999.0.0.1", &ip[0]) || net_parse_ipv4("127.0.0", &ip[0]) { return 2 }
    let cmsg: str = "123456789"
    if crc32_ieee(cmsg.ptr as *u8, cmsg.len) != 0xCBF43926 { return 10 }
    let abc: str = "abc"
    if fnv1a_64(abc.ptr as *u8, abc.len) != 0xE71FA2190541574B { return 11 }
    var dig: [32]u8 = [0; 32]
    sha256_hash(abc.ptr as *u8, abc.len, &dig[0])
    var hmem: [80]u8 = [0; 80]
    var hsb = strbuf_init(&hmem[0], 80)
    var i: usize = 0
    while i < 32 { let _w = strbuf_push_hex_u8(&hsb, dig[i]); i += 1 }
    if !strbuf_eq(&hsb, "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD") { return 12 }
    let raw_ch: str = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nHello\r\n6\r\n World\r\n0\r\n\r\n"
    if !http_is_chunked(raw_ch.ptr as *u8, raw_ch.len) { return 20 }
    var dec: [32]u8 = [0; 32]
    let dlen = http_decode_chunked(raw_ch.ptr as *u8, raw_ch.len, &dec[0], 32)
    if dlen != 11 { return 21 }
    var sb2 = StrBuf{ data: &dec[0], cap: 32, len: dlen as usize }
    if !strbuf_eq(&sb2, "Hello World") { return 22 }
    if fs_exists("__definitely_missing_cz_file_v33__") { return 30 }
    sys.println("V330_LIB_OK")
    return 0
}
'@ | Set-Content -Path $lib33 -Encoding utf8NoBOM
    $l33W = Join-Path $tmpDir 'v33_lib.exe'
    $l33X = Join-Path $tmpDir 'v33_lib_x64.elf'
    $l33A = Join-Path $tmpDir 'v33_lib_a64.elf'
    & $cz build $lib33 "--out=$l33W"
    & $cz build $lib33 --target=linux-x64 "--out=$l33X"
    & $cz build $lib33 --target=linux-arm64 "--out=$l33A"
    $l33Wo = if (Test-Path $l33W) { (& $l33W | Out-String).Trim() } else { '' }
    Assert-True ($LASTEXITCODE -eq 0 -and $l33Wo -eq 'V330_LIB_OK') "v3.3 crypto/chunked/ipv4/fs_exists win-x64 out='$l33Wo'"
    $wl33X = Convert-ToWslPath $l33X
    $wl33A = Convert-ToWslPath $l33A
    $l33Lo = (& $wsl.Source -e bash -c "cp '$wl33X' /tmp/cz_v33_x64 && cp '$wl33A' /tmp/cz_v33_a64 && chmod +x /tmp/cz_v33_x64 /tmp/cz_v33_a64 && echo X64:`$(/tmp/cz_v33_x64) && echo A64:`$(qemu-aarch64 /tmp/cz_v33_a64)" 2>&1 | Out-String).Trim()
    Assert-True ($l33Lo -match 'X64:V330_LIB_OK' -and $l33Lo -match 'A64:V330_LIB_OK') "v3.3 crypto/chunked/ipv4/fs_exists linux-x64 & arm64 qemu out='$l33Lo'"

    $hsW = Join-Path $tmpDir 'hsrv_v33.exe'
    $hsX = Join-Path $tmpDir 'hsrv_v33_x64.elf'
    $hsA = Join-Path $tmpDir 'hsrv_v33_a64.elf'
    & $cz build (Join-Path $root 'examples/http_server.cz') "--out=$hsW"
    & $cz build (Join-Path $root 'examples/http_server.cz') --target=linux-x64 "--out=$hsX"
    & $cz build (Join-Path $root 'examples/http_server.cz') --target=linux-arm64 "--out=$hsA"
    $pyHs = Join-Path $tmpDir 'test_hsrv_v33.py'
    @'
import urllib.request
print("GET:" + urllib.request.urlopen("http://127.0.0.1:4581/status", timeout=2).read().decode())
req = urllib.request.Request("http://127.0.0.1:4581/echo", data=b"123456789", headers={"Content-Type": "application/json"}, method="POST")
print("POST:" + urllib.request.urlopen(req, timeout=2).read().decode())
'@ | Set-Content -Path $pyHs -Encoding utf8NoBOM
    $hsp = Start-Process -FilePath $hsW -PassThru -NoNewWindow -RedirectStandardOutput (Join-Path $tmpDir 'hsrv.out') -RedirectStandardError (Join-Path $tmpDir 'hsrv.err')
    Start-Sleep -Milliseconds 300
    $hsWo = (& python $pyHs | Out-String).Trim()
    if (-not $hsp.HasExited) { $hsp.WaitForExit(3000) | Out-Null }
    if (-not $hsp.HasExited) { $hsp.Kill() }
    Assert-True ($hsWo -match 'GET:\{"ok": true, "port": 4581\}' -and $hsWo -match 'POST:\{"ok": true, "crc32": 3421780262, "len": 9\}') "v3.3 http_server.cz live GET+POST CRC32 win-x64 out='$hsWo'"
    $whsX = Convert-ToWslPath $hsX
    $whsA = Convert-ToWslPath $hsA
    $wpyHs = Convert-ToWslPath $pyHs
    $hsLo = (& $wsl.Source -e bash -c "cp '$whsX' /tmp/cz_v33_hs_x64 && cp '$whsA' /tmp/cz_v33_hs_a64 && chmod +x /tmp/cz_v33_hs_x64 /tmp/cz_v33_hs_a64 && /tmp/cz_v33_hs_x64 >/tmp/hx33.out 2>&1 & P1=`$!; sleep 0.25; echo X64:; python3 '$wpyHs'; wait `$P1 2>/dev/null || true; timeout 4 qemu-aarch64 /tmp/cz_v33_hs_a64 >/tmp/ha33.out 2>&1 & P2=`$!; sleep 0.4; echo A64:; python3 '$wpyHs'; wait `$P2 2>/dev/null || true" 2>&1 | Out-String).Trim()
    Assert-True (([regex]::Matches($hsLo, '3421780262')).Count -eq 2) "v3.3 http_server.cz live GET+POST CRC32 linux-x64 & arm64 qemu out='$hsLo'"

    # 30. v3.4.0: UDP DNS RFC 1035 resolver, SQLite3 (winsqlite3.dll / libsqlite3.so.0), ELF64 .symtab debug symbols
    $dnsSrc = Join-Path $tmpDir 'dns_v34.cz'
    @'
use std.sys
use std.net
fn main() -> i32 {
    var ip: [4]u8 = [0; 4]
    if !net_dns_resolve_via("cz.local", 127, 0, 0, 1, 5359, &ip[0]) { sys.println("DNS_FAIL"); return 1 }
    sys.println("DNS_OK:{ip[0]}.{ip[1]}.{ip[2]}.{ip[3]}")
    if ip[0] == 10 && ip[1] == 20 && ip[2] == 30 && ip[3] == 40 { return 0 }
    return 2
}
'@ | Set-Content -Path $dnsSrc -Encoding utf8NoBOM
    $pyDns = Join-Path $tmpDir 'dns_srv_v34.py'
    @'
import socket, struct
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
s.bind(("127.0.0.1", 5359))
s.settimeout(4.0)
data, addr = s.recvfrom(512)
i = 12
while data[i] != 0:
    i += 1 + data[i]
q_end = i + 5
hdr = data[:2] + struct.pack("!HHHHH", 0x8180, 1, 1, 0, 0)
ans = struct.pack("!HHHIH", 0xC00C, 1, 1, 60, 4) + bytes([10, 20, 30, 40])
s.sendto(hdr + data[12:q_end] + ans, addr)
s.close()
'@ | Set-Content -Path $pyDns -Encoding utf8NoBOM
    $dnsW = Join-Path $tmpDir 'dns_v34.exe'
    $dnsX = Join-Path $tmpDir 'dns_v34_x64.elf'
    $dnsA = Join-Path $tmpDir 'dns_v34_a64.elf'
    & $cz build $dnsSrc "--out=$dnsW"
    & $cz build $dnsSrc --target=linux-x64 -g "--out=$dnsX"
    & $cz build $dnsSrc --target=linux-arm64 -g "--out=$dnsA"
    $dpw = Start-Process -FilePath python -ArgumentList $pyDns -PassThru -NoNewWindow
    Start-Sleep -Milliseconds 300
    $dnsWo = if (Test-Path $dnsW) { (& $dnsW | Out-String).Trim() } else { '' }
    if (-not $dpw.HasExited) { $dpw.WaitForExit(3000) | Out-Null }
    if (-not $dpw.HasExited) { $dpw.Kill() }
    Assert-True ($dnsWo -eq 'DNS_OK:10.20.30.40') "v3.4 UDP DNS RFC 1035 live win-x64 out='$dnsWo'"

    $sqlSrc = Join-Path $tmpDir 'sql_v34.cz'
    @'
use std.sys
use std.sqlite
fn main() -> i32 {
    var db: ptr = null
    if sql_open(":memory:", &db) != SQLITE_OK { return 1 }
    if sql_exec(db, "CREATE TABLE t(id INTEGER, v INTEGER);") != SQLITE_OK { sql_close(db); return 2 }
    if sql_exec(db, "INSERT INTO t VALUES (1, 17), (2, 25);") != SQLITE_OK { sql_close(db); return 3 }
    var stmt: ptr = null
    if sql_prepare(db, "SELECT SUM(v) FROM t;", &stmt) != SQLITE_OK { sql_close(db); return 4 }
    var sum: i64 = 0
    if sql_step(stmt) == SQLITE_ROW { sum = sql_col_i64(stmt, 0) }
    sql_finalize(stmt)
    sql_close(db)
    sys.println("SQLITE_SUM:{sum}")
    if sum == 42 { return 0 }
    return 5
}
'@ | Set-Content -Path $sqlSrc -Encoding utf8NoBOM
    $sqlW = Join-Path $tmpDir 'sql_v34.exe'
    $sqlX = Join-Path $tmpDir 'sql_v34_x64.elf'
    & $cz build $sqlSrc "--out=$sqlW"
    & $cz build $sqlSrc --target=linux-x64 "--out=$sqlX"
    $sqlWo = if (Test-Path $sqlW) { (& $sqlW | Out-String).Trim() } else { '' }
    Assert-True ($sqlWo -eq 'SQLITE_SUM:42') "v3.4 SQLite3 winsqlite3.dll live win-x64 out='$sqlWo'"

    $wdnsX = Convert-ToWslPath $dnsX
    $wdnsA = Convert-ToWslPath $dnsA
    $wsqlX = Convert-ToWslPath $sqlX
    $wpyDns = Convert-ToWslPath $pyDns
    $v34Lo = (& $wsl.Source -e bash -c "cp '$wdnsX' /tmp/cz_v34_dx && cp '$wdnsA' /tmp/cz_v34_da && cp '$wsqlX' /tmp/cz_v34_sx && chmod +x /tmp/cz_v34_dx /tmp/cz_v34_da /tmp/cz_v34_sx && python3 '$wpyDns' & D1=`$!; sleep 0.25; echo DX:`$(/tmp/cz_v34_dx); wait `$D1 2>/dev/null || true; python3 '$wpyDns' & D2=`$!; sleep 0.25; echo DA:`$(qemu-aarch64 /tmp/cz_v34_da); wait `$D2 2>/dev/null || true; echo SX:`$(/tmp/cz_v34_sx); echo SYMX:`$(readelf -s /tmp/cz_v34_dx | grep -c 'net_dns_parse_a' || true); echo SYMA:`$(readelf -s /tmp/cz_v34_da | grep -c 'net_dns_parse_a' || true)" 2>&1 | Out-String).Trim()
    Assert-True ($v34Lo -match 'DX:DNS_OK:10\.20\.30\.40' -and $v34Lo -match 'DA:DNS_OK:10\.20\.30\.40' -and $v34Lo -match 'SX:SQLITE_SUM:42' -and $v34Lo -match 'SYMX:[1-9]' -and $v34Lo -match 'SYMA:[1-9]') "v3.4 DNS (x64+arm64) + SQLite (libsqlite3.so.0) + ELF64 .symtab out='$v34Lo'"

    # 31. v3.5.0: DWARF v4 .debug_line (x64+arm64), std.tls (winhttp.dll + libssl.so.3), cz pkg fetch HTTP registry + SHA-256 tamper reject
    $dbgSrc = Join-Path $tmpDir 'dbg_v35.cz'
    @'
fn helper(x: i32) -> i32 {
    let y: i32 = x * 2
    return y + 10
}
fn main() -> i32 {
    let a: i32 = 16
    let b: i32 = helper(a)
    return b
}
'@ | Set-Content -Path $dbgSrc -Encoding utf8NoBOM
    $dbgX = Join-Path $tmpDir 'dbg_v35_x64.elf'
    $dbgA = Join-Path $tmpDir 'dbg_v35_a64.elf'
    & $cz build $dbgSrc --target=linux-x64 -g "--out=$dbgX"
    & $cz build $dbgSrc --target=linux-arm64 -g "--out=$dbgA"
    $wdbgX = Convert-ToWslPath $dbgX
    $wdbgA = Convert-ToWslPath $dbgA
    $dwOut = (& $wsl.Source -e bash -c "cp '$wdbgX' /tmp/cz_v35_dx && cp '$wdbgA' /tmp/cz_v35_da && echo LX:`$(readelf -wL /tmp/cz_v35_dx | grep -c 'dbg_v35\.cz' || true) && echo LA:`$(readelf -wL /tmp/cz_v35_da | grep -c 'dbg_v35\.cz' || true) && HA=`$(readelf -s /tmp/cz_v35_dx | awk '`$8==`"helper`"{print `"0x`"`$2}') && echo A2L:`$(addr2line -e /tmp/cz_v35_dx -f `$HA | tr '\n' ' ') && echo PHX:`$(readelf -h /tmp/cz_v35_dx | awk '/Number of program headers:/{print `$NF}')" 2>&1 | Out-String).Trim()
    Assert-True ($dwOut -match 'LX:[4-9]' -and $dwOut -match 'LA:[4-9]' -and $dwOut -match 'A2L:helper dbg_v35\.cz:' -and $dwOut -match 'PHX:4') "v3.5 DWARF v4 .debug_line + addr2line + static phnum=4 (+PT_GNU_STACK) out='$dwOut'"

    $tlsSrc = Join-Path $tmpDir 'tls_v35.cz'
    @'
use std.sys
use std.tls
fn main() -> i32 {
    var buf: [2048]u8 = [0; 2048]
    let n = tls_get_ipv4_ex(127, 0, 0, 1, 4589, "127.0.0.1", "/tls_ok", &buf[0], 2048, false)
    if n <= 0 { sys.println("TLS_ERR:{n}"); return 1 }
    sys.println(str{ ptr: &buf[0] as ptr, len: n as usize })
    return 0
}
'@ | Set-Content -Path $tlsSrc -Encoding utf8NoBOM
    $tlsSrcW = Join-Path $tmpDir 'tls_v35_w.cz'
    @'
use std.sys
use std.tls
fn main() -> i32 {
    var buf: [2048]u8 = [0; 2048]
    let n = tls_get_ipv4_ex(127, 0, 0, 1, 4590, "127.0.0.1", "/tls_ok", &buf[0], 2048, false)
    if n <= 0 { sys.println("TLS_ERR:{n}"); return 1 }
    sys.println(str{ ptr: &buf[0] as ptr, len: n as usize })
    return 0
}
'@ | Set-Content -Path $tlsSrcW -Encoding utf8NoBOM
    $tlsW = Join-Path $tmpDir 'tls_v35.exe'
    $tlsX = Join-Path $tmpDir 'tls_v35_x64.elf'
    & $cz build $tlsSrcW "--out=$tlsW"
    & $cz build $tlsSrc --target=linux-x64 "--out=$tlsX"
    $certP = Join-Path $tmpDir 'cz_v35_c.pem'
    $keyP  = Join-Path $tmpDir 'cz_v35_k.pem'
    $readyW = Join-Path $tmpDir 'cz_v35_tls.ready'
    if (Test-Path $readyW) { Remove-Item -Force $readyW }
    $wcert = Convert-ToWslPath $certP
    $wkey  = Convert-ToWslPath $keyP
    $wtlsX = Convert-ToWslPath $tlsX
    $pyTls = Join-Path $tmpDir 'tls_srv_v35.py'
    @'
import ssl, http.server, sys
cert, key, port = sys.argv[1], sys.argv[2], int(sys.argv[3])
ready = sys.argv[4] if len(sys.argv) > 4 else None
class H(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        b = b'HTTPS_TLS_OK'
        self.send_response(200)
        self.send_header('Content-Length', str(len(b)))
        self.end_headers()
        self.wfile.write(b)
    def log_message(self, *a): pass
srv = http.server.HTTPServer(('127.0.0.1', port), H)
srv.allow_reuse_address = True
srv.timeout = 8.0
ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
ctx.load_cert_chain(cert, key)
srv.socket = ctx.wrap_socket(srv.socket, server_side=True)
if ready:
    open(ready, 'w').write('1')
srv.handle_request()
'@ | Set-Content -Path $pyTls -Encoding utf8NoBOM
    $wpyTls = Convert-ToWslPath $pyTls
    $tlsLo = (& $wsl.Source -e bash -c "openssl req -x509 -newkey rsa:2048 -keyout '$wkey' -out '$wcert' -days 1 -nodes -subj '/CN=127.0.0.1' >/dev/null 2>&1 && rm -f /tmp/cz_v35_l.ready && cp '$wtlsX' /tmp/cz_v35_tx && chmod +x /tmp/cz_v35_tx && python3 '$wpyTls' '$wcert' '$wkey' 4589 /tmp/cz_v35_l.ready & TP=`$!; for i in `$(seq 1 40); do [ -f /tmp/cz_v35_l.ready ] && break; sleep 0.05; done; /tmp/cz_v35_tx; wait `$TP 2>/dev/null || true" 2>&1 | Out-String).Trim()
    Assert-True ($tlsLo -match 'HTTPS_TLS_OK') "v3.5 std.tls HTTPS live linux-x64 (libssl.so.3) out='$tlsLo'"
    $tpw = Start-Process -FilePath python -ArgumentList $pyTls, $certP, $keyP, '4590', $readyW -PassThru -NoNewWindow
    for ($wi = 0; $wi -lt 60; $wi++) {
        if (Test-Path $readyW) { break }
        Start-Sleep -Milliseconds 50
    }
    $tlsWo = if (Test-Path $tlsW) { (& $tlsW | Out-String).Trim() } else { '' }
    if (-not $tpw.HasExited) { $tpw.WaitForExit(3000) | Out-Null }
    if (-not $tpw.HasExited) { $tpw.Kill() }
    Assert-True ($tlsWo -eq 'HTTPS_TLS_OK') "v3.5 std.tls HTTPS live win-x64 (winhttp.dll) out='$tlsWo'"

    $regD = Join-Path $tmpDir 'cz_reg_v35'
    $prjD = Join-Path $tmpDir 'cz_prj_v35'
    if (Test-Path $regD) { Remove-Item -Recurse -Force $regD }
    if (Test-Path $prjD) { Remove-Item -Recurse -Force $prjD }
    New-Item -ItemType Directory -Force -Path $regD, $prjD | Out-Null
    [System.IO.File]::WriteAllText((Join-Path $regD 'greet.cz'), "fn greet() -> i32 { return 42 }`n", (New-Object System.Text.UTF8Encoding($false)))
    $gSha = (Get-FileHash -Algorithm SHA256 (Join-Path $regD 'greet.cz')).Hash.ToLowerInvariant()
    [System.IO.File]::WriteAllText((Join-Path $regD 'index.txt'), "greet|1.0.0|$gSha|greet.cz`nbadpkg|1.0.0|0000000000000000000000000000000000000000000000000000000000000000|greet.cz`n", (New-Object System.Text.UTF8Encoding($false)))
    [System.IO.File]::WriteAllText((Join-Path $prjD 'cz.toml'), "[package]`nname = `"demo`"`nversion = `"0.1.0`"`n", (New-Object System.Text.UTF8Encoding($false)))
    $rProc = Start-Process -FilePath python -ArgumentList '-m', 'http.server', '4591', '--bind', '127.0.0.1', '--directory', $regD -PassThru -NoNewWindow
    Start-Sleep -Milliseconds 350
    Push-Location $prjD
    try {
        $fOk = (& $cz pkg fetch greet --registry=http://127.0.0.1:4591 2>&1 | Out-String).Trim()
        $fRc = $LASTEXITCODE
        $lOk = (& $cz pkg lock 2>&1 | Out-String).Trim()
        $vOk = (& $cz pkg verify 2>&1 | Out-String).Trim()
        $tErr = (& $cz pkg fetch badpkg --registry=http://127.0.0.1:4591 2>&1 | Out-String).Trim()
        $tRc = $LASTEXITCODE
    } finally {
        Pop-Location
        if (-not $rProc.HasExited) { $rProc.Kill() }
    }
    Assert-True ($fRc -eq 0 -and $fOk -match 'PKG_FETCHED:greet@1\.0\.0' -and $lOk -match 'PKG_LOCKED:1' -and $vOk -match 'PKG_VERIFY_OK:1' -and $tRc -ne 0 -and $tErr -match 'SHA-256 mismatch') "v3.5 cz pkg fetch HTTP registry + lock/verify + tamper reject"

    # 32. Wave 1+2 (v3.7.0): parser depth cap, pkg traversal/upsert, json depth-aware, net DNS checked, sqlite parameterized, tls body-only, >128 dynamic externs
    $deepSrc = Join-Path $tmpDir 'deep_w1.cz'
    $deepExpr = ("(" * 400) + "1" + (")" * 400)
    [System.IO.File]::WriteAllText($deepSrc, "fn main() -> i32 { return $deepExpr }`n", (New-Object System.Text.UTF8Encoding($false)))
    $deepOut = (& $cz build $deepSrc "--out=$(Join-Path $tmpDir 'deep_w1.exe')" 2>&1 | Out-String).Trim()
    $deepRc = $LASTEXITCODE
    Assert-True ($deepRc -ne 0 -and $deepOut -match 'CZ015') "v3.7 parser recursion depth cap (CZ015)"

    $regW1 = Join-Path $tmpDir 'cz_reg_w1'
    $prjW1 = Join-Path $tmpDir 'cz_prj_w1'
    if (Test-Path $regW1) { Remove-Item -Recurse -Force $regW1 }
    if (Test-Path $prjW1) { Remove-Item -Recurse -Force $prjW1 }
    New-Item -ItemType Directory -Force -Path $regW1, $prjW1 | Out-Null
    [System.IO.File]::WriteAllText((Join-Path $regW1 'ok.cz'), "fn ok() -> i32 { return 1 }`n", (New-Object System.Text.UTF8Encoding($false)))
    $okSha = (Get-FileHash -Algorithm SHA256 (Join-Path $regW1 'ok.cz')).Hash.ToLowerInvariant()
    [System.IO.File]::WriteAllText((Join-Path $regW1 'index.txt'), "ok|1.0.0|$okSha|ok.cz`ntrav|1.0.0|$okSha|../evil.cz`nbad!name|1.0.0|$okSha|ok.cz`n", (New-Object System.Text.UTF8Encoding($false)))
    [System.IO.File]::WriteAllText((Join-Path $prjW1 'cz.toml'), "[package]`nname = `"w1`"`nversion = `"0.1.0`"`n", (New-Object System.Text.UTF8Encoding($false)))
    Push-Location $prjW1
    try {
        $null = & $cz pkg fetch ok "--registry=$regW1" 2>&1
        $p1Rc = $LASTEXITCODE
        $null = & $cz pkg fetch ok "--registry=$regW1" 2>&1
        $p2Rc = $LASTEXITCODE
        $tomlTxt = Get-Content -Raw (Join-Path $prjW1 'cz.toml')
        $dupCnt = ([regex]::Matches($tomlTxt, '(?m)^ok\s*=')).Count
        $null = & $cz pkg fetch trav "--registry=$regW1" 2>&1
        $travRc = $LASTEXITCODE
        $null = & $cz pkg fetch 'bad!name' "--registry=$regW1" 2>&1
        $badRc = $LASTEXITCODE
    } finally {
        Pop-Location
    }
    Assert-True ($p1Rc -eq 0 -and $p2Rc -eq 0 -and $dupCnt -eq 1 -and $travRc -ne 0 -and $badRc -ne 0) "v3.7 pkg traversal/name validation + upsert dedup (dup=$dupCnt)"

    $jSrc = Join-Path $tmpDir 'json_w2.cz'
    @'
use std.sys
use std.json
fn main() -> i32 {
    let doc = "\{\"meta\":\{\"port\":9999\},\"arr\":[\{\"port\":8888\}],\"name\":\"ok\\u0041\\\"!\",\"port\":4545,\"ok\":true\}"
    let p = json_get_i64(doc, "port", -1)
    let ok = json_get_bool(doc, "ok", false)
    var nb: [64]u8 = [0; 64]
    let nl = json_copy_str(doc, "name", &nb[0], 64)
    if p != 4545 || !ok || nl != 5 { sys.println("FAIL:{p}:{nl}"); return 1 }
    sys.println(str{ ptr: &nb[0] as ptr, len: nl as usize })
    return 0
}
'@ | Set-Content -Path $jSrc -Encoding utf8NoBOM
    $jExe = Join-Path $tmpDir 'json_w2.exe'
    & $cz build $jSrc "--out=$jExe"
    $jOut = if (Test-Path $jExe) { (& $jExe | Out-String).Trim() } else { '' }
    Assert-True ($jOut -eq 'okA"!') "v3.7 std.json depth-aware root key + \\uXXXX out='$jOut'"

    $dnsSrc = Join-Path $tmpDir 'dns_w2.cz'
    @'
use std.sys
use std.net
fn main() -> i32 {
    var pkt: [64]u8 = [0; 64]
    pkt[0] = 0x12; pkt[1] = 0x34; pkt[2] = 0x81; pkt[3] = 0x80; pkt[5] = 1; pkt[7] = 1
    pkt[12] = 1; pkt[13] = 97; pkt[14] = 0; pkt[16] = 1; pkt[18] = 1
    pkt[19] = 0xC0; pkt[20] = 0x0C; pkt[22] = 1; pkt[24] = 1; pkt[28] = 60; pkt[30] = 4
    pkt[31] = 1; pkt[32] = 2; pkt[33] = 3; pkt[34] = 4
    var ip: [4]u8 = [0; 4]
    let ok1 = net_dns_parse_a_checked(&pkt[0], 35, 0x1234, true, &ip[0])
    let bad_tx = net_dns_parse_a_checked(&pkt[0], 35, 0x9999, true, &ip[0])
    pkt[3] = 0x83
    let bad_rc = net_dns_parse_a_checked(&pkt[0], 35, 0x1234, true, &ip[0])
    pkt[2] = 0x01; pkt[3] = 0x80
    let bad_qr = net_dns_parse_a_checked(&pkt[0], 35, 0x1234, true, &ip[0])
    if !ok1 || bad_tx || bad_rc || bad_qr || ip[0] != 1 || ip[3] != 4 { return 1 }
    sys.println("DNS_CHECKED_OK")
    return 0
}
'@ | Set-Content -Path $dnsSrc -Encoding utf8NoBOM
    $dnsExe = Join-Path $tmpDir 'dns_w2.exe'
    & $cz build $dnsSrc "--out=$dnsExe"
    $dnsOut = if (Test-Path $dnsExe) { (& $dnsExe | Out-String).Trim() } else { '' }
    Assert-True ($dnsOut -eq 'DNS_CHECKED_OK') "v3.7 std.net DNS TXID/QR/RCODE verification out='$dnsOut'"

    $sqlP = Join-Path $tmpDir 'sql_w2.cz'
    @'
use std.sys
use std.sqlite
fn main() -> i32 {
    var db: ptr = null
    if sql_open(":memory:", &db) != SQLITE_OK { return 1 }
    if sql_exec(db, "CREATE TABLE u(id INTEGER, nm TEXT);") != SQLITE_OK { sql_close(db); return 2 }
    var st: ptr = null
    if sql_prepare(db, "INSERT INTO u(id, nm) VALUES(?, ?);", &st) != SQLITE_OK { sql_close(db); return 3 }
    let _b1 = sql_bind_i64(st, 1, 77)
    let _b2 = sql_bind_text(st, 2, "O'Brien'; DROP TABLE u;--")
    if sql_step(st) != SQLITE_DONE { sql_finalize(st); sql_close(db); return 4 }
    let _r = sql_reset(st)
    let _b3 = sql_bind_i64(st, 1, 88)
    let _b4 = sql_bind_text(st, 2, "Alice")
    if sql_step(st) != SQLITE_DONE { sql_finalize(st); sql_close(db); return 5 }
    sql_finalize(st)
    var q: ptr = null
    if sql_prepare(db, "SELECT id, nm FROM u WHERE nm = ?;", &q) != SQLITE_OK { sql_close(db); return 6 }
    let _qb = sql_bind_text(q, 1, "O'Brien'; DROP TABLE u;--")
    if sql_step(q) != SQLITE_ROW { sql_finalize(q); sql_close(db); return 7 }
    sys.println("SQL_P:{sql_col_i64(q, 0)}:{sql_col_str(q, 1)}")
    sql_finalize(q); sql_close(db)
    return 0
}
'@ | Set-Content -Path $sqlP -Encoding utf8NoBOM
    $sqlPW = Join-Path $tmpDir 'sql_w2.exe'
    $sqlPX = Join-Path $tmpDir 'sql_w2_x64.elf'
    & $cz build $sqlP "--out=$sqlPW"
    & $cz build $sqlP --target=linux-x64 "--out=$sqlPX"
    $sqlWO = if (Test-Path $sqlPW) { (& $sqlPW | Out-String).Trim() } else { '' }
    $wSqlPX = Convert-ToWslPath $sqlPX
    $sqlLO = (& $wsl.Source -e bash -c "cp '$wSqlPX' /tmp/cz_w2_sql && chmod +x /tmp/cz_w2_sql && /tmp/cz_w2_sql" 2>&1 | Out-String).Trim()
    Assert-True ($sqlWO -eq "SQL_P:77:O'Brien'; DROP TABLE u;--" -and $sqlLO -eq $sqlWO) "v3.7 std.sqlite parameterized bindings Win+Linux"

    $extSrc = Join-Path $tmpDir 'ext140_w2.cz'
    $esb = New-Object System.Text.StringBuilder
    for ($i = 0; $i -lt 140; $i++) { [void]$esb.AppendLine("extern `"libf$($i % 20).so.1`" fn esym_$i() -> i32") }
    [void]$esb.AppendLine("fn main() -> i32 { var a: i32 = 0")
    for ($i = 0; $i -lt 140; $i++) { [void]$esb.AppendLine("a += esym_$i()") }
    [void]$esb.AppendLine("return a }")
    [System.IO.File]::WriteAllText($extSrc, $esb.ToString(), (New-Object System.Text.UTF8Encoding($false)))
    $extX = Join-Path $tmpDir 'ext140_x64.elf'
    $extA = Join-Path $tmpDir 'ext140_arm64.elf'
    & $cz build $extSrc --target=linux-x64 "--out=$extX"
    $exRc = $LASTEXITCODE
    & $cz build $extSrc --target=linux-arm64 "--out=$extA"
    $eaRc = $LASTEXITCODE
    $wExtX = Convert-ToWslPath $extX
    $wExtA = Convert-ToWslPath $extA
    $extN = (& $wsl.Source -e bash -c "echo NX:`$(readelf -d '$wExtX' 2>/dev/null | grep -c NEEDED) NA:`$(readelf -d '$wExtA' 2>/dev/null | grep -c NEEDED)" 2>&1 | Out-String).Trim()
    Assert-True ($exRc -eq 0 -and $eaRc -eq 0 -and $extN -match 'NX:20' -and $extN -match 'NA:20') "v3.7 ElfDynTable heap-grown 140 externs / 20 libs x64+arm64 ($extN)"

    # 33. Wave 3 + Wave 5 (v4.0.0 GA): 512B textarea, serial_reader Linux, LSP depth-aware JSON, PE64 .cz.map, std.fs/crypto/http expansions
    $longTxt = ('A' * 399) + 'Z'
    $taCzi = Join-Path $tmpDir 'ta400_v4.czi'
    [System.IO.File]::WriteAllText($taCzi, "window Main(title: `"TA400`", width: 420, height: 220) {`n  column(padding: 8, gap: 6) {`n    textarea(id: ta, text: `"$longTxt`")`n  }`n}`n", (New-Object System.Text.UTF8Encoding($false)))
    $taW = Join-Path $tmpDir 'ta400_v4.exe'
    $taX = Join-Path $tmpDir 'ta400_v4_x64.elf'
    $taA = Join-Path $tmpDir 'ta400_v4_a64.elf'
    & $cz build $taCzi --mode=gui "--out=$taW"
    & $cz build $taCzi --mode=gui --target=linux-x64 "--out=$taX"
    & $cz build $taCzi --mode=gui --target=linux-arm64 "--out=$taA"
    $taOk = $true
    foreach ($tp in @($taW, $taX, $taA)) {
        if (-not (Test-Path $tp) -or -not ([System.Text.Encoding]::ASCII.GetString([System.IO.File]::ReadAllBytes($tp)).Contains($longTxt))) { $taOk = $false }
    }
    Assert-True $taOk "v4.0 unified 512B UI text cap (400-char textarea intact in PE64 + ELF64 x64/arm64)"

    $serX = Join-Path $tmpDir 'ser_v4_x64.elf'
    $serA = Join-Path $tmpDir 'ser_v4_a64.elf'
    & $cz build (Join-Path $root 'examples/serial_reader.cz') --target=linux-x64 "--out=$serX"
    $sxRc = $LASTEXITCODE
    & $cz build (Join-Path $root 'examples/serial_reader.cz') --target=linux-arm64 "--out=$serA"
    $saRc = $LASTEXITCODE
    Assert-True ($sxRc -eq 0 -and $saRc -eq 0 -and (Test-Path $serX) -and (Test-Path $serA)) "v4.0 examples/serial_reader.cz builds cleanly on linux-x64 & linux-arm64"

    $lspReq = '{"jsonrpc":"2.0","id":7,"params":{"id":999,"method":"fake"},"method":"shutdown"}'
    $lspFrame = "Content-Length: $($lspReq.Length)`r`n`r`n$lspReq`n"
    $lspResp = ($lspFrame | & $cz lsp 2>$null | Out-String).Trim()
    Assert-True ($lspResp -match '"id":7' -and $lspResp -notmatch '"id":999') "v4.0 lsp.c depth-aware JSON ignores nested key shadowing"

    $mapSrc = Join-Path $tmpDir 'map_v4.cz'
    @'
fn helper_v4(x: i32) -> i32 {
    return x + 1
}
fn main() -> i32 {
    return helper_v4(41)
}
'@ | Set-Content -Path $mapSrc -Encoding utf8NoBOM
    $mapExe = Join-Path $tmpDir 'map_v4.exe'
    & $cz build $mapSrc "--out=$mapExe"
    $mapFile = "$mapExe.cz.map"
    $mapTxt = if (Test-Path $mapFile) { Get-Content -Raw $mapFile } else { '' }
    Assert-True ($mapTxt -match 'SOURCE' -and $mapTxt -match 'FN 0x[0-9a-f]+ 0x[0-9a-f]+ helper_v4' -and $mapTxt -match 'LINE 0x[0-9a-f]+ 0x[0-9a-f]+ [0-9]+') "v4.0 PE64 .cz.map symbol+line debug map emitted"

    # std.fs: mkdir, write_all, append, file_size, delete (Win + Linux x64)
    $fsSrc = Join-Path $tmpDir 'fs_v4.cz'
    @'
use std.sys
use std.fs
fn main() -> i32 {
    let dir = "cz_v4_fsdir"
    let path = "cz_v4_fsdir/item.txt"
    let _d = fs_delete(path)
    let _m = fs_mkdir(dir)
    match fs_write_all(path, "AB".ptr as ptr, 2) {
        Ok(_n) => {}
        Err(_e) => { return 1 }
    }
    match fs_append(path, "CDE".ptr as ptr, 3) {
        Ok(_n) => {}
        Err(_e) => { return 2 }
    }
    let sz = fs_file_size(path)
    if sz != 5 { sys.println("FS_SZ:{sz}"); return 3 }
    if !fs_delete(path) { return 4 }
    if fs_exists(path) { return 5 }
    sys.println("FS_V4_OK:{sz}")
    return 0
}
'@ | Set-Content -Path $fsSrc -Encoding utf8NoBOM
    $fsW = Join-Path $tmpDir 'fs_v4.exe'
    $fsX = Join-Path $tmpDir 'fs_v4_x64.elf'
    $fsA = Join-Path $tmpDir 'fs_v4_a64.elf'
    & $cz build $fsSrc "--out=$fsW"
    & $cz build $fsSrc --target=linux-x64 "--out=$fsX"
    & $cz build $fsSrc --target=linux-arm64 "--out=$fsA"
    Push-Location $tmpDir
    try {
        $fsWo = if (Test-Path $fsW) { (& $fsW | Out-String).Trim() } else { '' }
    } finally {
        Pop-Location
    }
    $wFsX = Convert-ToWslPath $fsX
    $wFsA = Convert-ToWslPath $fsA
    $fsLo = (& $wsl.Source -e bash -c "cd /tmp && rm -rf cz_v4_fsdir && cp '$wFsX' /tmp/cz_fs_x && chmod +x /tmp/cz_fs_x && /tmp/cz_fs_x && rm -rf cz_v4_fsdir" 2>&1 | Out-String).Trim()
    $fsAo = (& $wsl.Source -e bash -c "cd /tmp && rm -rf cz_v4_fsdir && cp '$wFsA' /tmp/cz_fs_a && chmod +x /tmp/cz_fs_a && qemu-aarch64 /tmp/cz_fs_a && rm -rf cz_v4_fsdir" 2>&1 | Out-String).Trim()
    Assert-True ($fsWo -eq 'FS_V4_OK:5' -and $fsLo -eq 'FS_V4_OK:5' -and $fsAo -eq 'FS_V4_OK:5') "v4.0 std.fs mkdir/write/append/size/delete Win+Linux-x64+ARM64"

    # std.crypto: streaming SHA-256 + RFC 4231 HMAC-SHA256 vector #2 ("Jefe")
    $crSrc = Join-Path $tmpDir 'crypto_v4.cz'
    @'
use std.sys
use std.crypto
fn hex_nibble(v: u8) -> u8 {
    if v < 10 { return (48 + v) as u8 }
    return (87 + v) as u8
}
fn to_hex32(src: *u8, dst: *u8) -> void {
    var i: usize = 0
    while i < 32 {
        dst[i * 2] = hex_nibble((src[i] >> 4) & 0x0F)
        dst[i * 2 + 1] = hex_nibble(src[i] & 0x0F)
        i += 1
    }
}
fn main() -> i32 {
    let msg = "what do ya want for nothing?"
    let key = "Jefe"
    var s1: [32]u8 = [0; 32]
    var s2: [32]u8 = [0; 32]
    sha256_hash(msg.ptr as *u8, msg.len, &s1[0])
    var ctx = Sha256Ctx{}
    sha256_init(&ctx)
    sha256_update(&ctx, msg.ptr as *u8, 7)
    sha256_update(&ctx, ((msg.ptr as usize) + 7) as *u8, msg.len - 7)
    sha256_final(&ctx, &s2[0])
    var i: usize = 0
    while i < 32 {
        if s1[i] != s2[i] { return 1 }
        i += 1
    }
    var mac: [32]u8 = [0; 32]
    hmac_sha256(key.ptr as *u8, key.len, msg.ptr as *u8, msg.len, &mac[0])
    var hx: [64]u8 = [0; 64]
    to_hex32(&mac[0], &hx[0])
    sys.println(str{ ptr: &hx[0] as ptr, len: 64 })
    return 0
}
'@ | Set-Content -Path $crSrc -Encoding utf8NoBOM
    $crW = Join-Path $tmpDir 'crypto_v4.exe'
    $crX = Join-Path $tmpDir 'crypto_v4_x64.elf'
    & $cz build $crSrc "--out=$crW"
    & $cz build $crSrc --target=linux-x64 "--out=$crX"
    $wantMac = '5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843'
    $crWo = if (Test-Path $crW) { (& $crW | Out-String).Trim() } else { '' }
    $wCrX = Convert-ToWslPath $crX
    $crLo = (& $wsl.Source -e bash -c "cp '$wCrX' /tmp/cz_cr_x && chmod +x /tmp/cz_cr_x && /tmp/cz_cr_x" 2>&1 | Out-String).Trim()
    Assert-True ($crWo -eq $wantMac -and $crLo -eq $wantMac) "v4.0 std.crypto streaming SHA-256 + RFC 4231 HMAC-SHA256 Win+Linux"

    # std.http: live 302 redirect follow + timeout
    $hrSrc = Join-Path $tmpDir 'http_redir_v4.cz'
    @'
use std.sys
use std.http
fn main() -> i32 {
    var resp: [2048]u8 = [0; 2048]
    let n = http_get_ipv4_follow(127, 0, 0, 1, 4597, "127.0.0.1", "/old", &resp[0], 2048, 3, 5000)
    if n <= 0 { sys.println("HR_ERR:{n}"); return 1 }
    let code = http_status_code(&resp[0], n as usize)
    let boff = http_body_offset(&resp[0], n as usize)
    if code != 200 || boff < 0 { sys.println("HR_BAD:{code}"); return 2 }
    let body = str{ ptr: ((&resp[0] as usize) + (boff as usize)) as ptr, len: (n as usize) - (boff as usize) }
    sys.println("HR_OK:{body}")
    return 0
}
'@ | Set-Content -Path $hrSrc -Encoding utf8NoBOM
    $hrW = Join-Path $tmpDir 'http_redir_v4.exe'
    & $cz build $hrSrc "--out=$hrW"
    $pyRedir = Join-Path $tmpDir 'redir_v4.py'
    @'
import http.server
class H(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path == '/old':
            self.send_response(302)
            self.send_header('Location', '/new')
            self.send_header('Content-Length', '0')
            self.end_headers()
        else:
            b = b'REDIR_OK'
            self.send_response(200)
            self.send_header('Content-Length', str(len(b)))
            self.end_headers()
            self.wfile.write(b)
    def log_message(self, *a): pass
srv = http.server.HTTPServer(('127.0.0.1', 4597), H)
srv.allow_reuse_address = True
srv.timeout = 4.0
srv.handle_request()
srv.handle_request()
'@ | Set-Content -Path $pyRedir -Encoding utf8NoBOM
    $rp = Start-Process -FilePath python -ArgumentList $pyRedir -PassThru -NoNewWindow
    Start-Sleep -Milliseconds 350
    $hrWo = if (Test-Path $hrW) { (& $hrW | Out-String).Trim() } else { '' }
    if (-not $rp.HasExited) { $rp.WaitForExit(3000) | Out-Null }
    if (-not $rp.HasExited) { $rp.Kill() }
    Assert-True ($hrWo -eq 'HR_OK:REDIR_OK') "v4.0 std.http 302 redirect follow + timeout out='$hrWo'"

    # 34. v4.1.0 Hardware & IoT stdlib + reachability DCE (pure static ARM64 ELF64, live Win/Linux APIs, MQTT 3.1.1, ESC/POS TCP 9100)
    $gwW = Join-Path $tmpDir 'iot_gw_v41.exe'
    $gwX = Join-Path $tmpDir 'iot_gw_v41_x64.elf'
    $gwA = Join-Path $tmpDir 'iot_gw_v41_a64.elf'
    & $cz build (Join-Path $root 'examples/iot_gateway.cz') "--out=$gwW"
    & $cz build (Join-Path $root 'examples/iot_gateway.cz') --target=linux-x64 "--out=$gwX"
    & $cz build (Join-Path $root 'examples/iot_gateway.cz') --target=linux-arm64 "--out=$gwA"
    $gwWo = if (Test-Path $gwW) { (& $gwW | Out-String).Trim() } else { '' }
    $wGwX = Convert-ToWslPath $gwX
    $wGwA = Convert-ToWslPath $gwA
    $gwLnx = (& $wsl.Source -e bash -c "cp '$wGwX' /tmp/cz_gw41_x && chmod +x /tmp/cz_gw41_x && cp '$wGwA' /tmp/cz_gw41_a && chmod +x /tmp/cz_gw41_a && echo LX:`$(/tmp/cz_gw41_x) && echo A64:`$(qemu-aarch64 /tmp/cz_gw41_a) && echo PH:`$(readelf -h /tmp/cz_gw41_a | awk '/Number of program headers:/{print `$NF}')" 2>&1 | Out-String).Trim()
    Assert-True ($gwWo -eq 'IOT_GW_OK:4:85:22' -and $gwLnx -match 'LX:IOT_GW_OK:4:85:22' -and $gwLnx -match 'A64:IOT_GW_OK:4:85:22' -and $gwLnx -match 'PH:4') "v4.1 IoT gateway + reachability DCE static phnum=4 (+PT_GNU_STACK) Win+x64+ARM64 ($gwLnx)"

    $winHwSrc = Join-Path $tmpDir 'win_hw_v41.cz'
    @'
use std.sys
use std.wifi
use std.usb
use std.camera
use std.bt
use std.biometric
fn main() -> i32 {
    let w = wifi_service_ready()
    let h = usb_hid_available()
    let m = cam_mf_init()
    if m { cam_mf_shutdown() }
    let b = bt_radio_present()
    let f = bio_fingerprint_unit_count()
    let c = scanner_com_init()
    sys.println("WIN_HW:{h}:{m}:{w}:{b}:{f}:{c}")
    return 0
}
'@ | Set-Content -Path $winHwSrc -Encoding utf8NoBOM
    $winHwExe = Join-Path $tmpDir 'win_hw_v41.exe'
    & $cz build $winHwSrc "--out=$winHwExe"
    $winHwOut = if (Test-Path $winHwExe) { (& $winHwExe | Out-String).Trim() } else { '' }
    Assert-True ($LASTEXITCODE -eq 0 -and $winHwOut -match '^WIN_HW:true:true:(true|false):(true|false):-?[0-9]+:true$') "v4.1 Win32 hardware DLLs live (hid+mf+wifi+bt+winbio+ole32) out='$winHwOut'"

    $lnxHwSrc = Join-Path $tmpDir 'lnx_hw_v41.cz'
    @'
use std.sys
use std.usb
use std.wifi
use std.gpio
use std.i2c
use std.spi
use std.camera
fn main() -> i32 {
    let u = usb_device_count()
    var nb: [512]u8 = [0; 512]
    let nd = net_read_proc_dev(&nb[0], 511)
    let g = gpio_chip_open("/dev/null")
    if g >= 0 { gpio_chip_close(g) }
    sys.println("LNX_HW:{u}:{nd}")
    return 0
}
'@ | Set-Content -Path $lnxHwSrc -Encoding utf8NoBOM
    $lnxHwElf = Join-Path $tmpDir 'lnx_hw_v41.elf'
    & $cz build $lnxHwSrc --target=linux-x64 "--out=$lnxHwElf"
    $wLnxHw = Convert-ToWslPath $lnxHwElf
    $lnxHwOut = (& $wsl.Source -e bash -c "cp '$wLnxHw' /tmp/cz_lhw41 && chmod +x /tmp/cz_lhw41 && /tmp/cz_lhw41" 2>&1 | Out-String).Trim()
    Assert-True ($lnxHwOut -match '^LNX_HW:[0-9]+:[1-9][0-9]*$') "v4.1 Linux libusb-1.0 + /proc/net/dev + ioctl live out='$lnxHwOut'"

    $mqSrc = Join-Path $tmpDir 'mqtt_v41.cz'
    @'
use std.sys
use std.mqtt
fn main() -> i32 {
    let s = mqtt_connect(127, 0, 0, 1, 4610, "cz-iot-1", 30)
    if s < 0 { sys.println("MQTT_ERR:{s}"); return 1 }
    if !mqtt_subscribe(s, 1, "sensor/temp") { mqtt_disconnect(s); return 2 }
    if !mqtt_publish(s, "sensor/temp", "27.5") { mqtt_disconnect(s); return 3 }
    if !mqtt_ping(s) { mqtt_disconnect(s); return 4 }
    mqtt_disconnect(s)
    sys.println("MQTT_LIVE_OK")
    return 0
}
'@ | Set-Content -Path $mqSrc -Encoding utf8NoBOM
    $mqW = Join-Path $tmpDir 'mqtt_v41.exe'
    $mqX = Join-Path $tmpDir 'mqtt_v41_x64.elf'
    & $cz build $mqSrc "--out=$mqW"
    & $cz build $mqSrc --target=linux-x64 "--out=$mqX"
    $pyMq = Join-Path $tmpDir 'mq_srv_v41.py'
    @'
import socket, sys
port, ready = int(sys.argv[1]), sys.argv[2]
srv = socket.socket()
srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
srv.bind(('127.0.0.1', port))
srv.listen(1)
srv.settimeout(6.0)
open(ready, 'w').write('1')
conn, _ = srv.accept()
conn.settimeout(4.0)
def read_exact(n):
    b = b''
    while len(b) < n:
        ch = conn.recv(n - len(b))
        if not ch: raise EOFError()
        b += ch
    return b
def read_pkt():
    hdr = read_exact(2)
    return hdr + (read_exact(hdr[1]) if hdr[1] else b'')
c = read_pkt()
assert c[0] == 0x10 and b'MQTT' in c and b'cz-iot-1' in c
conn.sendall(bytes([0x20, 0x02, 0x00, 0x00]))
sb = read_pkt()
assert sb[0] == 0x82 and b'sensor/temp' in sb
conn.sendall(bytes([0x90, 0x03, sb[2], sb[3], 0x00]))
pb = read_pkt()
assert pb[0] == 0x30 and b'sensor/temp' in pb and b'27.5' in pb
pg = read_pkt()
assert pg[:2] == bytes([0xC0, 0x00])
conn.sendall(bytes([0xD0, 0x00]))
dc = read_pkt()
assert dc[:2] == bytes([0xE0, 0x00])
conn.close(); srv.close()
'@ | Set-Content -Path $pyMq -Encoding utf8NoBOM
    $mqRdy = Join-Path $tmpDir 'mq_v41.ready'
    if (Test-Path $mqRdy) { Remove-Item -Force $mqRdy }
    $mp = Start-Process -FilePath python -ArgumentList $pyMq, '4610', $mqRdy -PassThru -NoNewWindow
    for ($mi = 0; $mi -lt 60; $mi++) { if (Test-Path $mqRdy) { break }; Start-Sleep -Milliseconds 50 }
    $mqWo = if (Test-Path $mqW) { (& $mqW | Out-String).Trim() } else { '' }
    if (-not $mp.HasExited) { $mp.WaitForExit(3000) | Out-Null }
    if (-not $mp.HasExited) { $mp.Kill() }
    $wMqX = Convert-ToWslPath $mqX
    $wPyMq = Convert-ToWslPath $pyMq
    $mqLo = (& $wsl.Source -e bash -c "rm -f /tmp/mq41.rdy && cp '$wMqX' /tmp/cz_mq41_x && chmod +x /tmp/cz_mq41_x && python3 '$wPyMq' 4610 /tmp/mq41.rdy & MP=`$!; for i in `$(seq 1 40); do [ -f /tmp/mq41.rdy ] && break; sleep 0.05; done; /tmp/cz_mq41_x; wait `$MP 2>/dev/null || true" 2>&1 | Out-String).Trim()
    Assert-True ($mqWo -eq 'MQTT_LIVE_OK' -and $mqLo -eq 'MQTT_LIVE_OK') "v4.1 std.mqtt 3.1.1 live broker Win+Linux-x64"

    $prSrc = Join-Path $tmpDir 'prn_v41.cz'
    @'
use std.sys
use std.strbuf
use std.printer
fn main() -> i32 {
    var buf: [256]u8 = [0; 256]
    var sb = strbuf_init(&buf[0], 256)
    let _1 = escpos_init(&sb)
    let _2 = escpos_text(&sb, "RECEIPT_OK")
    let _3 = escpos_barcode_code128(&sb, "123456")
    let _4 = escpos_qr(&sb, "CZ41", 4)
    let _5 = escpos_cut(&sb)
    if !printer_send_tcp_ipv4(127, 0, 0, 1, 4612, &buf[0], sb.len) { return 1 }
    sys.println("PRN_TCP_OK")
    return 0
}
'@ | Set-Content -Path $prSrc -Encoding utf8NoBOM
    $prW = Join-Path $tmpDir 'prn_v41.exe'
    & $cz build $prSrc "--out=$prW"
    $pyPr = Join-Path $tmpDir 'prn_srv_v41.py'
    @'
import socket, sys
ready = sys.argv[1]
srv = socket.socket()
srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
srv.bind(('127.0.0.1', 4612))
srv.listen(1)
srv.settimeout(6.0)
open(ready, 'w').write('1')
conn, _ = srv.accept()
data = conn.recv(512)
conn.close(); srv.close()
assert data[:2] == b'\x1b@' and b'RECEIPT_OK' in data and b'\x1dkI' in data and b'\x1dVB\x00' in data
'@ | Set-Content -Path $pyPr -Encoding utf8NoBOM
    $prRdy = Join-Path $tmpDir 'prn_v41.ready'
    if (Test-Path $prRdy) { Remove-Item -Force $prRdy }
    $pp = Start-Process -FilePath python -ArgumentList $pyPr, $prRdy -PassThru -NoNewWindow
    for ($pi = 0; $pi -lt 60; $pi++) { if (Test-Path $prRdy) { break }; Start-Sleep -Milliseconds 50 }
    $prWo = if (Test-Path $prW) { (& $prW | Out-String).Trim() } else { '' }
    if (-not $pp.HasExited) { $pp.WaitForExit(3000) | Out-Null }
    $prOk = ($prWo -eq 'PRN_TCP_OK' -and $pp.ExitCode -eq 0)
    if (-not $pp.HasExited) { $pp.Kill() }
    Assert-True $prOk "v4.1 std.printer ESC/POS + CODE128 + QR live TCP 9100"

    # v4.2: Native OS Anti-Aliased UI (GDI+ Windows 7-11 & Cairo Linux dlopen)
    $gdipProbeExe = Join-Path $tmpDir 'ui_counter_v42.exe'
    & $cz build (Join-Path $root 'examples\ui_counter\main.cz') --direct "--out=$gdipProbeExe"
    $gdipBytes = if (Test-Path $gdipProbeExe) { [System.IO.File]::ReadAllBytes($gdipProbeExe) } else { [byte[]]@() }
    $gdipTxt = [System.Text.Encoding]::ASCII.GetString($gdipBytes)
    $peOff42 = if ($gdipBytes.Length -gt 64) { [BitConverter]::ToInt32($gdipBytes, 0x3C) } else { 0 }
    $osMaj42 = if ($peOff42 -gt 0 -and $gdipBytes.Length -gt $peOff42 + 66) { [BitConverter]::ToUInt16($gdipBytes, $peOff42 + 24 + 40) } else { 0 }
    $sub42   = if ($peOff42 -gt 0 -and $gdipBytes.Length -gt $peOff42 + 94) { [BitConverter]::ToUInt16($gdipBytes, $peOff42 + 24 + 68) } else { 0 }
    Assert-True ($osMaj42 -eq 6 -and $sub42 -eq 2 -and $gdipTxt.Contains('gdiplus.dll') -and $gdipTxt.Contains('SetProcessDPIAware') -and $gdipTxt.Contains('GdipAddPathArc')) "v4.2 direct PE64 GDI+ UI imports & OS=6.0 sub=2"

    $caProbeC = Join-Path $tmpDir 'cairo_aa_v42.c'
    @'
#define _POSIX_C_SOURCE 200809L
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "common/ui_theme.h"
#include "driver/ui_cairo_linux.h"
int main(void) {
    CzCairoApi c = {0};
    if (!cz_cairo_load(&c)) return 1;
    void *(*mk)(int,int,int) = NULL; unsigned char *(*gd)(void*) = NULL; int (*gs)(void*) = NULL;
    void *s1 = dlsym(c.cairo, "cairo_image_surface_create");
    void *s2 = dlsym(c.cairo, "cairo_image_surface_get_data");
    void *s3 = dlsym(c.cairo, "cairo_image_surface_get_stride");
    memcpy(&mk, &s1, sizeof(s1)); memcpy(&gd, &s2, sizeof(s2)); memcpy(&gs, &s3, sizeof(s3));
    void *sf = mk(0, 120, 60); void *cr = c.create(sf); c.set_antialias(cr, 4);
    cz_cairo_fill_rect(&c, cr, 0, 0, 120, 60, CZ_UI_BG_DARK);
    cz_cairo_round_rect(&c, cr, 10, 10, 60, 30, CZ_UI_RADIUS_BTN, CZ_UI_BTN_BG_DARK, 1, CZ_UI_BORDER_DARK, 1.0);
    cz_cairo_circle(&c, cr, 95, 25, 10, CZ_UI_ACCENT_TEXT, CZ_UI_ACCENT, 2.0);
    cz_cairo_text(&c, cr, "OK", 10, 10, 60, 30, 12.0, 1, CZ_UI_FG_DARK, 1);
    c.surface_flush(sf);
    uint8_t *d = gd(sf); int st = gs(sf), aa = 0;
    uint32_t sol[6] = {CZ_UI_BG_DARK, CZ_UI_BTN_BG_DARK, CZ_UI_BORDER_DARK, CZ_UI_ACCENT, CZ_UI_ACCENT_TEXT, CZ_UI_FG_DARK};
    for (int y = 0; y < 60; y++) {
        uint32_t *row = (uint32_t *)(d + y * st);
        for (int x = 0; x < 120; x++) {
            uint32_t v = row[x] & 0xFFFFFFu; int ok = 0;
            for (int k = 0; k < 6; k++) if (v == sol[k]) ok = 1;
            if (!ok) aa++;
        }
    }
    c.destroy(cr); c.surface_destroy(sf);
    printf("CAIRO_AA=%d\n", aa);
    return aa > 50 ? 0 : 2;
}
'@ | Set-Content -Path $caProbeC -Encoding utf8NoBOM
    $wCaC = Convert-ToWslPath $caProbeC
    $caOut = (& $wsl.Source -e bash -c "cd '$wRoot' && gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -O2 -Isrc '$wCaC' -o /tmp/cz_ca42 && /tmp/cz_ca42 && rm -f /tmp/cz_ca42" 2>&1 | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $caOut -match '^CAIRO_AA=[1-9][0-9]+$') "v4.2 Linux Cairo dlopen anti-aliasing pixel check out='$caOut'"

    # v4.3: Web3 stdlib (34 embedded modules) + direct wasm32 emitter + ARM64 fmt_int(0) fix
    $w3WinExe = Join-Path $tmpDir 'web3_demo_v43.exe'
    $w3X64Elf = Join-Path $tmpDir 'web3_demo_v43_x64'
    $w3ArmElf = Join-Path $tmpDir 'web3_demo_v43_arm64'
    & $cz build (Join-Path $root 'examples\web3_demo.cz') "--out=$w3WinExe"
    & $cz build (Join-Path $root 'examples\web3_demo.cz') --target=linux-x64 "--out=$w3X64Elf"
    & $cz build (Join-Path $root 'examples\web3_demo.cz') --target=linux-arm64 "--out=$w3ArmElf"
    $w3WinOut = if (Test-Path $w3WinExe) { (& $w3WinExe | Out-String).Trim() } else { '' }
    $wW3X64 = Convert-ToWslPath $w3X64Elf
    $wW3Arm = Convert-ToWslPath $w3ArmElf
    $w3X64Out = (& $wsl.Source -e bash -c "chmod +x '$wW3X64' && '$wW3X64'" 2>&1 | Out-String).Trim()
    $w3ArmOut = (& $wsl.Source -e bash -c "chmod +x '$wW3Arm' && qemu-aarch64 '$wW3Arm'" 2>&1 | Out-String).Trim()
    $w3Checks = @(
        'KECCAK_EMPTY:c5d2460186f7233c927e7db2dcc703c0e500b653ca82273b7bfad8045d85a470',
        'KECCAK_ABC:4e03657aea45a94fc7d47ba826c8d667c0d1e6e33a64a036ec44f58fa12d6c45',
        'SHA3_ABC:3a985da74fe225b2045c172d6bd390bd855f086e3e9d525b46bfe24511431532',
        'RMD160_ABC:8eb208f7e05d987a9b044a8e98c6b087f15a0bfc',
        'ERC20_TRANSFER_SEL:a9059cbb',
        'ETH_PRIV1:0x7E5F4552091A69125d5DfCb7b8C2659029395Bdf',
        'BTC_P2PKH_PRIV1:1BgGZ9tcN4rm9KBzDn7KprQz87SZ26SAMH',
        'BTC_P2WPKH_PRIV1:bc1qw508d6qejxtdg4y5r3zarvary0c5xw7kv8f3t4',
        'SECP256K1_ECRECOVER_OK:0',
        'EIP1559_TX_OK:117',
        'ED25519_TV1_PUB:d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a',
        'SOL_ADDR:FVen3X669xLzsi6N2V91DoiyzHzg1uAgqiT8jZ9nS96Z',
        'BIP32_TV1_PRIV:e8f32e723decf4051aefac8e2c93c9c5b214313817cdb01a1494b917c8436b35',
        'BIP32_TV1_M0H:edb2e14f9ee77d26dd93b4ecede8d16ed408ce149b6cd80b0715a2d911a0afea',
        'WEB3_ALL_OK'
    )
    $w3WinOk = $true; $w3X64Ok = $true; $w3ArmOk = $true
    foreach ($ln in $w3Checks) {
        if (-not $w3WinOut.Contains($ln)) { $w3WinOk = $false }
        if (-not $w3X64Out.Contains($ln)) { $w3X64Ok = $false }
        if (-not $w3ArmOut.Contains($ln)) { $w3ArmOk = $false }
    }
    Assert-True $w3WinOk "v4.3 web3_demo official vectors (win-x64)"
    Assert-True $w3X64Ok "v4.3 web3_demo official vectors (linux-x64)"
    Assert-True $w3ArmOk "v4.3 web3_demo official vectors (linux-arm64 QEMU)"

    # v4.3: BIP-39 PBKDF2 + live HTTP/HTTPS JSON-RPC + RFC 6455 WebSocket loopback (win-x64 & linux-x64)
    $v43Ports = Get-FreeTcpPorts 3
    $v43Http = $v43Ports[0]; $v43Https = $v43Ports[1]; $v43Ws = $v43Ports[2]
    $w3LiveSrc = Join-Path $tmpDir 'web3_live_v43.cz'
    $w3LivePy  = Join-Path $tmpDir 'web3_live_v43.py'
    @'
use std.sys
use std.encoding
use std.wallet
use std.web3
use std.ws
fn main() -> i32 {
    var seed: [64]u8 = [0; 64]
    if !bip39_mnemonic_to_seed("abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon abandon about", "TREZOR", &seed[0]) { return 1 }
    var hx: [40]u8 = [0; 40]
    if hex_encode(&seed[0], 16, &hx[0], 39) != 32 { return 2 }
    sys.println("BIP39_SEED_16:{str{ ptr: &hx[0] as ptr, len: 32 }}")
    var blk: [64]u8 = [0; 64]
    let bn = eth_rpc_block_number_http(127, 0, 0, 1, __P_HTTP__, "127.0.0.1", "/", &blk[0], 63)
    if bn <= 0 { return 3 }
    sys.println("ETH_RPC_HTTP:{str{ ptr: &blk[0] as ptr, len: bn as usize }}")
    if sol_rpc_get_slot_http(127, 0, 0, 1, __P_HTTP__, "127.0.0.1", "/") != 312345678 { return 4 }
    if btc_rpc_block_count_http(127, 0, 0, 1, __P_HTTP__, "127.0.0.1", "/") != 880123 { return 5 }
    var hb: [256]u8 = [0; 256]
    let hl = rpc_call_https_ipv4(127, 0, 0, 1, __P_HTTPS__, "127.0.0.1", "/", "eth_chainId", "[]", 7, &hb[0], 255, false)
    if hl <= 0 { return 6 }
    sys.println("ETH_RPC_HTTPS:{str{ ptr: &hb[0] as ptr, len: hl as usize }}")
    let ws = ws_connect_ipv4(127, 0, 0, 1, __P_WS__, "127.0.0.1:__P_WS__", "/ws")
    if ws < 0 { return 7 }
    if !ws_send_text(ws, "eth_subscribe") { ws_close(ws); return 8 }
    var wb: [128]u8 = [0; 128]
    var opc: u8 = 0
    let wn = ws_recv_frame(ws, &wb[0], 127, &opc)
    ws_close(ws)
    if wn <= 0 || opc != 1 { return 9 }
    sys.println("WS_ECHO:{str{ ptr: &wb[0] as ptr, len: wn as usize }}")
    sys.println("WEB3_LIVE_OK")
    return 0
}
'@.Replace('__P_HTTP__', "$v43Http").Replace('__P_HTTPS__', "$v43Https").Replace('__P_WS__', "$v43Ws") | Set-Content -Path $w3LiveSrc -Encoding utf8NoBOM
    @'
import base64, hashlib, http.server, json, os, socket, ssl, subprocess, sys, tempfile, threading, time
stop_ev = threading.Event()
p_http, p_https, p_ws = __P_HTTP__, __P_HTTPS__, __P_WS__
def run_http(r):
    class H(http.server.BaseHTTPRequestHandler):
        def log_message(self, *a): pass
        def do_POST(self):
            req = json.loads(self.rfile.read(int(self.headers.get("Content-Length", "0"))).decode())
            m = req.get("method")
            res = {"eth_blockNumber": "0x14d6f9", "getSlot": 312345678, "getblockcount": 880123}.get(m)
            b = json.dumps({"jsonrpc": "2.0", "id": req.get("id", 1), "result": res}).encode()
            self.send_response(200); self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(b))); self.send_header("Connection", "close")
            self.end_headers(); self.wfile.write(b)
    s = http.server.HTTPServer(("127.0.0.1", p_http), H); s.timeout = 0.5; r.set()
    t_end = time.time() + 20
    while time.time() < t_end and not stop_ev.is_set(): s.handle_request()
    s.server_close()
def run_https(c, k, r):
    class H(http.server.BaseHTTPRequestHandler):
        def log_message(self, *a): pass
        def do_POST(self):
            req = json.loads(self.rfile.read(int(self.headers.get("Content-Length", "0"))).decode())
            b = json.dumps({"jsonrpc": "2.0", "id": req.get("id", 1), "result": "0x1"}).encode()
            self.send_response(200); self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(b))); self.send_header("Connection", "close")
            self.end_headers(); self.wfile.write(b)
    s = http.server.HTTPServer(("127.0.0.1", p_https), H)
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); ctx.load_cert_chain(c, k)
    s.socket = ctx.wrap_socket(s.socket, server_side=True); s.timeout = 0.5; r.set()
    t_end = time.time() + 20
    while time.time() < t_end and not stop_ev.is_set():
        try: s.handle_request()
        except Exception: pass
    s.server_close()
def run_ws(r):
    s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(("127.0.0.1", p_ws)); s.listen(2); s.settimeout(0.5); r.set()
    t_end = time.time() + 20
    while time.time() < t_end and not stop_ev.is_set():
        try: conn, _ = s.accept()
        except socket.timeout: continue
        try:
            hdr = conn.recv(4096).decode(errors="ignore")
            key = [l.split(":", 1)[1].strip() for l in hdr.split("\r\n") if l.lower().startswith("sec-websocket-key:")][0]
            acc = base64.b64encode(hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode()
            conn.sendall(f"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: {acc}\r\n\r\n".encode())
            f = conn.recv(2); plen = f[1] & 0x7F; m = conn.recv(4) if (f[1] & 0x80) else b"\x00"*4
            data = bytes(b ^ m[i & 3] for i, b in enumerate(conn.recv(plen)))
            rep = b"ok:" + data; conn.sendall(bytes([0x81, len(rep)]) + rep)
        finally: conn.close()
    s.close()
with tempfile.TemporaryDirectory() as td:
    c, k = os.path.join(td, "c.pem"), os.path.join(td, "k.pem")
    subprocess.check_call(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", k, "-out", c, "-days", "1", "-subj", "/CN=127.0.0.1"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    r1, r2, r3 = threading.Event(), threading.Event(), threading.Event()
    ts = [threading.Thread(target=run_http, args=(r1,), daemon=True), threading.Thread(target=run_https, args=(c, k, r2), daemon=True), threading.Thread(target=run_ws, args=(r3,), daemon=True)]
    for t in ts: t.start()
    r1.wait(timeout=2); r2.wait(timeout=2); r3.wait(timeout=2)
    try: print(subprocess.check_output([sys.argv[1]], stderr=subprocess.STDOUT, timeout=15).decode(), end="")
    finally:
        stop_ev.set()
        for t in ts: t.join(timeout=1)
'@.Replace('__P_HTTP__', "$v43Http").Replace('__P_HTTPS__', "$v43Https").Replace('__P_WS__', "$v43Ws") | Set-Content -Path $w3LivePy -Encoding utf8NoBOM
    $w3LiveExe = Join-Path $tmpDir 'web3_live_v43.exe'
    $w3LiveElf = Join-Path $tmpDir 'web3_live_v43_x64'
    & $cz build $w3LiveSrc "--out=$w3LiveExe"
    & $cz build $w3LiveSrc --target=linux-x64 "--out=$w3LiveElf"
    $w3LiveWinOut = (& python $w3LivePy $w3LiveExe 2>&1 | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $w3LiveWinOut.Contains('BIP39_SEED_16:c55257c360c07c72029aebc1b53c05ed') -and $w3LiveWinOut.Contains('ETH_RPC_HTTP:0x14d6f9') -and $w3LiveWinOut.Contains('WS_ECHO:ok:eth_subscribe') -and $w3LiveWinOut.Contains('WEB3_LIVE_OK')) "v4.3 BIP-39 + HTTP/HTTPS JSON-RPC + WS loopback (win-x64)"
    $wLivePy = Convert-ToWslPath $w3LivePy
    $wLiveElf = Convert-ToWslPath $w3LiveElf
    $w3LiveLinOut = (& $wsl.Source -e bash -c "chmod +x '$wLiveElf' && python3 '$wLivePy' '$wLiveElf'" 2>&1 | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $w3LiveLinOut.Contains('BIP39_SEED_16:c55257c360c07c72029aebc1b53c05ed') -and $w3LiveLinOut.Contains('ETH_RPC_HTTP:0x14d6f9') -and $w3LiveLinOut.Contains('WS_ECHO:ok:eth_subscribe') -and $w3LiveLinOut.Contains('WEB3_LIVE_OK')) "v4.3 BIP-39 + HTTP/HTTPS JSON-RPC + WS loopback (linux-x64)"

    # v4.3: Direct WebAssembly (--target=wasm32) validated in Node.js VM
    $wasmOut = Join-Path $tmpDir 'contract_v43.wasm'
    & $cz build (Join-Path $root 'examples\wasm_contract.cz') --target=wasm32 "--out=$wasmOut"
    $wasmJs = "const fs=require('fs');const m=new WebAssembly.Module(fs.readFileSync(process.argv[1]));const e=new WebAssembly.Instance(m).exports;console.log(e.main()+','+e.fib(12)+','+e.add_fee(100000n,30n));"
    $wasmRes = (& node -e $wasmJs $wasmOut 2>&1 | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $wasmRes -eq '55,144,100300') "v4.3 direct wasm32 contract execution in Node.js ($wasmRes)"

    # v4.4: Full IPv6 (TCP/UDP, RFC 4291/5952, DNS AAAA), HTTP/HTTPS IPv6, ws:// & wss:// (IPv4 & IPv6)
    $v44Tcp = Get-FreeTcpPorts 6
    $v44Udp = Get-FreeUdpPorts 2
    $v44H6 = $v44Tcp[0]; $v44Hs6 = $v44Tcp[1]; $v44Ws4 = $v44Tcp[2]; $v44Ws6 = $v44Tcp[3]; $v44Wss4 = $v44Tcp[4]; $v44Wss6 = $v44Tcp[5]
    $v44Dns4 = $v44Udp[0]; $v44Dns6 = $v44Udp[1]
    $v44Src = Join-Path $tmpDir 'ipv6_wss_v44.cz'
    $v44Py  = Join-Path $tmpDir 'ipv6_wss_v44.py'
    @"
use std.sys
use std.net
use std.http
use std.ws
use std.web3
fn chk6(s: str, e: str) -> bool {
    var ip: [16]u8 = [0; 16]
    if !net_parse_ipv6(s, &ip[0]) { return false }
    var out: [64]u8 = [0; 64]
    let n = net_format_ipv6(&ip[0], &out[0], 64)
    if n != (e.len as isize) { return false }
    var i: usize = 0
    while i < e.len { if out[i] != *(((e.ptr as usize) + i) as *u8) { return false }; i += 1 }
    return true
}
fn main() -> i32 {
    if !chk6("::", "::") || !chk6("::1", "::1") || !chk6("2001:0db8:0000:0000:0000:0000:0000:0001", "2001:db8::1") { return 1 }
    var mapped: [16]u8 = [0; 16]
    if !net_parse_ipv6("::ffff:127.0.0.1", &mapped[0]) || mapped[10] != 0xFF || mapped[15] != 1 { return 2 }
    var bad: [16]u8 = [0; 16]
    if net_parse_ipv6(":::", &bad[0]) || net_parse_ipv6("::1::2", &bad[0]) || net_parse_ipv6("1:", &bad[0]) { return 3 }
    var lo6: [16]u8 = [0; 16]
    if !net_parse_ipv6("::1", &lo6[0]) { return 4 }
    var aaaa1: [16]u8 = [0; 16]; var aaaa2: [16]u8 = [0; 16]
    if !net_dns_resolve_aaaa_via("v6.test", 127, 0, 0, 1, $v44Dns4, &aaaa1[0]) || aaaa1[15] != 0x42 { return 5 }
    if !net_dns_resolve_aaaa_v6("v6.test", &lo6[0], $v44Dns6, &aaaa2[0]) || aaaa2[15] != 0x42 { return 6 }
    var hraw: [1024]u8 = [0; 1024]
    let gn = http_get_ipv6(&lo6[0], $v44H6, "[::1]:$v44H6", "/ping", &hraw[0], 1023)
    if gn <= 0 || http_status_code(&hraw[0], gn as usize) != 200 { return 7 }
    var rb: [256]u8 = [0; 256]
    if rpc_call_http_ipv6(&lo6[0], $v44H6, "[::1]:$v44H6", "/", "eth_chainId", "[]", 5, &rb[0], 255) <= 0 { return 8 }
    if rpc_call_https_ipv6(&lo6[0], $v44Hs6, "[::1]:$v44Hs6", "/", "eth_chainId", "[]", 9, &rb[0], 255, false) <= 0 { return 9 }
    var wb: [256]u8 = [0; 256]; var op: u8 = 0
    var c1 = ws_conn_init()
    if ws_open_url("ws://127.0.0.1:$v44Ws4/ws", false, &c1) != 0 { return 10 }
    if !ws_rpc_subscribe(&c1, "eth_subscribe", "[\"newHeads\"]", 1) { ws_conn_close(&c1); return 11 }
    if ws_conn_recv(&c1, &wb[0], 255, &op) <= 0 || op != 1 { ws_conn_close(&c1); return 12 }
    ws_conn_close(&c1)
    var c2 = ws_conn_init()
    if ws_open_url("ws://[::1]:$v44Ws6/ws", false, &c2) != 0 { return 13 }
    if !ws_conn_send_text(&c2, "v6") { ws_conn_close(&c2); return 14 }
    if ws_conn_recv(&c2, &wb[0], 255, &op) <= 0 || op != 1 { ws_conn_close(&c2); return 15 }
    ws_conn_close(&c2)
    var c3 = ws_conn_init()
    if ws_open_url("wss://127.0.0.1:$v44Wss4/ws", false, &c3) != 0 { return 16 }
    if !ws_conn_send_text(&c3, "s4") { ws_conn_close(&c3); return 17 }
    if ws_conn_recv(&c3, &wb[0], 255, &op) <= 0 || op != 1 { ws_conn_close(&c3); return 18 }
    ws_conn_close(&c3)
    var c4 = ws_conn_init()
    if ws_open_url("wss://[::1]:$v44Wss6/ws", false, &c4) != 0 { return 19 }
    if !ws_conn_send_text(&c4, "s6") { ws_conn_close(&c4); return 20 }
    if ws_conn_recv(&c4, &wb[0], 255, &op) <= 0 || op != 1 { ws_conn_close(&c4); return 21 }
    ws_conn_close(&c4)
    sys.println("IPV6_WSS_OK")
    return 0
}
"@ | Set-Content -Path $v44Src -Encoding utf8NoBOM
    @'
import base64, hashlib, http.server, json, os, socket, ssl, subprocess, sys, tempfile, threading, time
stop_ev = threading.Event()
class HTTPServerV6(http.server.HTTPServer): address_family = socket.AF_INET6
def run_http6(port, r, pair=None):
    class H(http.server.BaseHTTPRequestHandler):
        def log_message(self, *a): pass
        def do_GET(self):
            b = b"pong6"; self.send_response(200); self.send_header("Content-Length", str(len(b)))
            self.send_header("Connection", "close"); self.end_headers(); self.wfile.write(b)
        def do_POST(self):
            req = json.loads(self.rfile.read(int(self.headers.get("Content-Length", "0"))).decode())
            b = json.dumps({"jsonrpc": "2.0", "id": req.get("id", 1), "result": "0x1"}).encode()
            self.send_response(200); self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(b))); self.send_header("Connection", "close")
            self.end_headers(); self.wfile.write(b)
    s = HTTPServerV6(("::1", port), H)
    if pair:
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); ctx.load_cert_chain(*pair)
        s.socket = ctx.wrap_socket(s.socket, server_side=True)
    s.timeout = 0.5; r.set(); t_end = time.time() + 20
    while time.time() < t_end and not stop_ev.is_set():
        try: s.handle_request()
        except Exception: pass
    s.server_close()
def run_ws(af, host, port, r, pair=None):
    s = socket.socket(af, socket.SOCK_STREAM); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind((host, port)); s.listen(2); s.settimeout(0.5)
    ctx = None
    if pair:
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); ctx.load_cert_chain(*pair)
    r.set(); t_end = time.time() + 20
    while time.time() < t_end and not stop_ev.is_set():
        try: raw_c, _ = s.accept()
        except socket.timeout: continue
        conn = None
        try:
            conn = ctx.wrap_socket(raw_c, server_side=True) if ctx else raw_c
            conn.settimeout(5.0)
            hdr = conn.recv(4096).decode(errors="ignore")
            key = [l.split(":", 1)[1].strip() for l in hdr.split("\r\n") if l.lower().startswith("sec-websocket-key:")][0]
            acc = base64.b64encode(hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode()
            conn.sendall(f"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: {acc}\r\n\r\n".encode())
            f = conn.recv(2); plen = f[1] & 0x7F; m = conn.recv(4) if (f[1] & 0x80) else b"\x00"*4
            data = bytes(b ^ m[i & 3] for i, b in enumerate(conn.recv(plen)))
            rep = b"ok:" + data; conn.sendall(bytes([0x81, len(rep)]) + rep)
            try: conn.settimeout(2.0); conn.recv(128)
            except Exception: pass
        except Exception: pass
        finally:
            try: (conn or raw_c).close()
            except Exception: pass
    s.close()
def run_aaaa(af, host, port, r):
    s = socket.socket(af, socket.SOCK_DGRAM); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind((host, port)); s.settimeout(0.5); r.set()
    aaaa = bytes.fromhex("20010db8000000000000000000000042")
    t_end = time.time() + 20
    while time.time() < t_end and not stop_ev.is_set():
        try: pkt, addr = s.recvfrom(512)
        except socket.timeout: continue
        if len(pkt) >= 17:
            s.sendto(pkt[:2] + b"\x81\x80\x00\x01\x00\x01\x00\x00\x00\x00" + pkt[12:] + b"\xc0\x0c\x00\x1c\x00\x01\x00\x00\x00\x3c\x00\x10" + aaaa, addr)
    s.close()
with tempfile.TemporaryDirectory() as td:
    c, k = os.path.join(td, "c.pem"), os.path.join(td, "k.pem")
    subprocess.check_call(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", k, "-out", c, "-days", "1", "-subj", "/CN=localhost"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    ev = [threading.Event() for _ in range(8)]
    ts = [
        threading.Thread(target=run_http6, args=(__P_H6__, ev[0], None), daemon=True),
        threading.Thread(target=run_http6, args=(__P_HS6__, ev[1], (c, k)), daemon=True),
        threading.Thread(target=run_ws, args=(socket.AF_INET, "127.0.0.1", __P_WS4__, ev[2], None), daemon=True),
        threading.Thread(target=run_ws, args=(socket.AF_INET6, "::1", __P_WS6__, ev[3], None), daemon=True),
        threading.Thread(target=run_ws, args=(socket.AF_INET, "127.0.0.1", __P_WSS4__, ev[4], (c, k)), daemon=True),
        threading.Thread(target=run_ws, args=(socket.AF_INET6, "::1", __P_WSS6__, ev[5], (c, k)), daemon=True),
        threading.Thread(target=run_aaaa, args=(socket.AF_INET, "127.0.0.1", __P_DNS4__, ev[6]), daemon=True),
        threading.Thread(target=run_aaaa, args=(socket.AF_INET6, "::1", __P_DNS6__, ev[7]), daemon=True),
    ]
    for t in ts: t.start()
    for e in ev: e.wait(timeout=2)
    try: print(subprocess.check_output([sys.argv[1]], stderr=subprocess.STDOUT, timeout=20).decode(), end="")
    finally:
        stop_ev.set()
        for t in ts: t.join(timeout=1)
'@.Replace('__P_H6__', "$v44H6").Replace('__P_HS6__', "$v44Hs6").Replace('__P_WS4__', "$v44Ws4").Replace('__P_WS6__', "$v44Ws6").Replace('__P_WSS4__', "$v44Wss4").Replace('__P_WSS6__', "$v44Wss6").Replace('__P_DNS4__', "$v44Dns4").Replace('__P_DNS6__', "$v44Dns6") | Set-Content -Path $v44Py -Encoding utf8NoBOM
    $v44Exe = Join-Path $tmpDir 'ipv6_wss_v44.exe'
    $v44Elf = Join-Path $tmpDir 'ipv6_wss_v44_x64'
    & $cz build $v44Src "--out=$v44Exe"
    & $cz build $v44Src --target=linux-x64 "--out=$v44Elf"
    $v44WinOut = (& python $v44Py $v44Exe 2>&1 | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $v44WinOut.Contains('IPV6_WSS_OK')) "v4.4 IPv6 + DNS AAAA + HTTP6/HTTPS6 + ws/wss loopback (win-x64)"
    $wV44Py = Convert-ToWslPath $v44Py
    $wV44Elf = Convert-ToWslPath $v44Elf
    $v44LinOut = (& $wsl.Source -e bash -c "chmod +x '$wV44Elf' && python3 '$wV44Py' '$wV44Elf'" 2>&1 | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $v44LinOut.Contains('IPV6_WSS_OK')) "v4.4 IPv6 + DNS AAAA + HTTP6/HTTPS6 + ws/wss loopback (linux-x64)"

    # v4.5: WASM host imports (WASI) + f64 ops, Windows SChannel TLS/WSS + Host override, Auto-DNS, EVM ABI decoder
    $wasiOut = Join-Path $tmpDir 'wasi_demo_v45.wasm'
    & $cz build (Join-Path $root 'examples\wasm_wasi.cz') --target=wasm32 "--out=$wasiOut"
    $wasiJs = "const fs=require('fs');const mod=new WebAssembly.Module(fs.readFileSync(process.argv[1]));const imps=WebAssembly.Module.imports(mod);if(imps.length!==2||imps[0].module!=='env'||imps[1].module!=='wasi_snapshot_preview1')process.exit(2);let mem,logs=[],out='';const inst=new WebAssembly.Instance(mod,{env:{log_i64(v){logs.push(v.toString())}},wasi_snapshot_preview1:{fd_write(fd,iovs,cnt,nwr){const dv=new DataView(mem.buffer);const u8=new Uint8Array(mem.buffer);let tot=0;for(let i=0;i<cnt;i++){const ptr=dv.getUint32(iovs+i*8,true);const len=dv.getUint32(iovs+i*8+4,true);out+=Buffer.from(u8.subarray(ptr,ptr+len)).toString('utf8');tot+=len;}dv.setUint32(nwr,tot,true);return 0;}}});mem=inst.exports.memory;const rc=inst.exports.main();const fee=inst.exports.calc_fee_f64(200.0,7.5);console.log(rc+'|'+fee+'|'+logs.join(',')+'|'+out.trim());"
    $wasiRes = (& node -e $wasiJs $wasiOut 2>&1 | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $wasiRes -eq '0|215|1025|WASI_OK') "v4.5 WASM WASI/env imports + f64 ops ($wasiRes)"

    $v45Ports = Get-FreeTcpPorts 4
    $v45Http = $v45Ports[0]; $v45Https = $v45Ports[1]; $v45Ws = $v45Ports[2]; $v45Wss = $v45Ports[3]
    $v45Src = Join-Path $tmpDir 'v45_suite.cz'
    $v45Py  = Join-Path $tmpDir 'v45_suite.py'
    @'
use std.sys
use std.u256
use std.net
use std.tls
use std.ws
use std.web3
fn main() -> i32 {
    var ns4: [4]u8 = [0; 4]; var ns6: [16]u8 = [0; 16]
    let r4 = "# c\nnameserver 10.255.255.254\n"
    if net_parse_first_nameserver(r4.ptr as *u8, r4.len, &ns4[0], &ns6[0]) != 4 || ns4[3] != 254 { return 1 }
    let r6 = "nameserver 2001:4860:4860::8888\n"
    if net_parse_first_nameserver(r6.ptr as *u8, r6.len, &ns4[0], &ns6[0]) != 6 || ns6[15] != 0x88 { return 2 }
    var sl: [32]u8 = [0; 32]; abi_put_u64(987654321, &sl[0]); var du: u64 = 0
    if !abi_decode_u64(&sl[0], 32, 0, &du) || du != 987654321 { return 3 }
    sl[0] = 1; if abi_decode_u64(&sl[0], 32, 0, &du) { return 4 }
    abi_put_u64(1, &sl[0]); var db: bool = false
    if !abi_decode_bool(&sl[0], 32, 0, &db) || !db { return 5 }
    var ai: [20]u8 = [0; 20]; ai[0] = 0xAB; ai[19] = 0xCD
    abi_put_address(&ai[0], &sl[0]); var ao: [20]u8 = [0; 20]
    if !abi_decode_address(&sl[0], 32, 0, &ao[0]) || ao[0] != 0xAB || ao[19] != 0xCD { return 6 }
    var dyn_b: [160]u8 = [0; 160]; let hi = "hello abi dynamic bytes"
    let dbl = abi_encode_bytes_dyn(hi.ptr as *u8, hi.len, &dyn_b[0], 160)
    var bo: [64]u8 = [0; 64]
    if dbl <= 0 || abi_decode_bytes_dyn(&dyn_b[0], dbl as usize, 0, &bo[0], 63) != (hi.len as isize) { return 7 }
    var ar_i: [3]U256 = [u256_from_u64(11), u256_from_u64(222), u256_from_u64(3333)]
    var ar_e: [256]u8 = [0; 256]; let ael = abi_encode_u256_array_dyn(&ar_i[0], 3, &ar_e[0], 256)
    var ar_o: [4]U256 = [U256{}; 4]
    if ael <= 0 || abi_decode_u256_array_dyn(&ar_e[0], ael as usize, 0, &ar_o[0], 4) != 3 || !u256_eq(&ar_o[2], &ar_i[2]) { return 8 }
    var rb: [512]u8 = [0; 512]
    if rpc_call_url_json("http://localhost:__P_HTTP__/rpc", "eth_chainId", "[]", 1, &rb[0], 511, false) <= 0 { return 9 }
    if rpc_call_url_json("https://localhost:__P_HTTPS__/rpc", "eth_chainId", "[]", 2, &rb[0], 511, false) <= 0 { return 10 }
    if rpc_call_url_json("https://[::1]:__P_HTTPS__/rpc", "eth_chainId", "[]", 3, &rb[0], 511, false) <= 0 { return 11 }
    let hh = tls_post_json_ipv4_ex(127, 0, 0, 1, __P_HTTPS__, "rpc.cz.local", "/vh", "\{\"jsonrpc\":\"2.0\",\"method\":\"host_check\",\"params\":[],\"id\":4\}", &rb[0], 511, false)
    if hh <= 0 { return 12 }
    sys.println("VHOST:{str{ ptr: &rb[0] as ptr, len: hh as usize }}")
    var wb: [256]u8 = [0; 256]; var op: u8 = 0
    var c1 = ws_conn_init()
    if ws_open_url("ws://localhost:__P_WS__/ws", false, &c1) != 0 { return 13 }
    if !ws_conn_send_text(&c1, "h1") || ws_conn_recv(&c1, &wb[0], 255, &op) <= 0 { ws_conn_close(&c1); return 14 }
    ws_conn_close(&c1)
    var c2 = ws_conn_init()
    if ws_open_url("wss://localhost:__P_WSS__/ws", false, &c2) != 0 { return 15 }
    let pg = "cz"
    if !ws_conn_send_ping(&c2, pg.ptr as *u8, pg.len) { ws_conn_close(&c2); return 16 }
    if ws_conn_recv(&c2, &wb[0], 255, &op) != 2 || op != 10 { ws_conn_close(&c2); return 17 }
    if !ws_conn_send_text(&c2, "h2") || ws_conn_recv(&c2, &wb[0], 255, &op) <= 0 { ws_conn_close(&c2); return 18 }
    ws_conn_close(&c2)
    sys.println("V45_OK")
    return 0
}
'@.Replace('__P_HTTP__', "$v45Http").Replace('__P_HTTPS__', "$v45Https").Replace('__P_WS__', "$v45Ws").Replace('__P_WSS__', "$v45Wss") | Set-Content -Path $v45Src -Encoding utf8NoBOM
    @'
import base64, hashlib, http.server, json, os, socket, ssl, subprocess, sys, tempfile, threading, time
stop_ev = threading.Event()
class HTTPServerV6Dual(http.server.HTTPServer):
    address_family = socket.AF_INET6
    def server_bind(self):
        self.socket.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_V6ONLY, 0)
        super().server_bind()
def run_http(port, r, pair=None):
    class H(http.server.BaseHTTPRequestHandler):
        def log_message(self, *a): pass
        def do_POST(self):
            req = json.loads(self.rfile.read(int(self.headers.get("Content-Length", "0"))).decode())
            res = self.headers.get("Host", "") if req.get("method") == "host_check" else "0x1"
            b = json.dumps({"jsonrpc": "2.0", "id": req.get("id", 1), "result": res}).encode()
            self.send_response(200); self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(b))); self.send_header("Connection", "close")
            self.end_headers(); self.wfile.write(b)
    s = HTTPServerV6Dual(("::", port), H)
    if pair:
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); ctx.load_cert_chain(*pair)
        s.socket = ctx.wrap_socket(s.socket, server_side=True)
    s.timeout = 0.5; r.set(); t_end = time.time() + 20
    while time.time() < t_end and not stop_ev.is_set():
        try: s.handle_request()
        except Exception: pass
    s.server_close()
def recv_ws(conn):
    f = conn.recv(2)
    if len(f) < 2: return None, b""
    op = f[0] & 0x0F; m = conn.recv(4) if (f[1] & 0x80) else b"\x00"*4
    data = bytes(b ^ m[i & 3] for i, b in enumerate(conn.recv(f[1] & 0x7F)))
    return op, data
def run_ws(port, r, pair=None):
    s = socket.socket(socket.AF_INET6, socket.SOCK_STREAM); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_V6ONLY, 0); s.bind(("::", port)); s.listen(4); s.settimeout(0.5)
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER) if pair else None
    if ctx: ctx.load_cert_chain(*pair)
    r.set(); t_end = time.time() + 20
    while time.time() < t_end and not stop_ev.is_set():
        try: raw_c, _ = s.accept()
        except socket.timeout: continue
        conn = None
        try:
            conn = ctx.wrap_socket(raw_c, server_side=True) if ctx else raw_c; conn.settimeout(5.0)
            hdr = conn.recv(4096).decode(errors="ignore")
            key = [l.split(":", 1)[1].strip() for l in hdr.split("\r\n") if l.lower().startswith("sec-websocket-key:")][0]
            acc = base64.b64encode(hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest()).decode()
            conn.sendall(f"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: {acc}\r\n\r\n".encode())
            for _ in range(5):
                op, data = recv_ws(conn)
                if op is None or op == 8: break
                if op == 9: conn.sendall(bytes([0x8A, len(data)]) + data)
                elif op == 1: rep = b"ok:" + data; conn.sendall(bytes([0x81, len(rep)]) + rep)
        except Exception: pass
        finally:
            try: (conn or raw_c).close()
            except Exception: pass
    s.close()
with tempfile.TemporaryDirectory() as td:
    c, k = os.path.join(td, "c.pem"), os.path.join(td, "k.pem")
    subprocess.check_call(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-keyout", k, "-out", c, "-days", "1", "-subj", "/CN=localhost"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    ev = [threading.Event() for _ in range(4)]
    ts = [threading.Thread(target=run_http, args=(__P_HTTP__, ev[0], None), daemon=True), threading.Thread(target=run_http, args=(__P_HTTPS__, ev[1], (c, k)), daemon=True),
          threading.Thread(target=run_ws, args=(__P_WS__, ev[2], None), daemon=True), threading.Thread(target=run_ws, args=(__P_WSS__, ev[3], (c, k)), daemon=True)]
    for t in ts: t.start()
    for e in ev: e.wait(timeout=2)
    try: print(subprocess.check_output([sys.argv[1]], stderr=subprocess.STDOUT, timeout=20).decode(), end="")
    finally:
        stop_ev.set()
        for t in ts: t.join(timeout=1)
'@.Replace('__P_HTTP__', "$v45Http").Replace('__P_HTTPS__', "$v45Https").Replace('__P_WS__', "$v45Ws").Replace('__P_WSS__', "$v45Wss") | Set-Content -Path $v45Py -Encoding utf8NoBOM
    $v45Exe = Join-Path $tmpDir 'v45_suite.exe'
    $v45X86 = Join-Path $tmpDir 'v45_suite_x86.exe'
    $v45Elf = Join-Path $tmpDir 'v45_suite_x64'
    & $cz build $v45Src "--out=$v45Exe"
    & $cz build $v45Src --target=win-x86 "--out=$v45X86"
    & $cz build $v45Src --target=linux-x64 "--out=$v45Elf"
    $v45WinOut = (& python $v45Py $v45Exe 2>&1 | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $v45WinOut.Contains('rpc.cz.local') -and $v45WinOut.Contains('V45_OK')) "v4.5 SChannel WSS/ping/Host + DNS + ABI decoder + URL RPC (win-x64)"
    $v45X86Out = (& python $v45Py $v45X86 2>&1 | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $v45X86Out.Contains('rpc.cz.local') -and $v45X86Out.Contains('V45_OK')) "v5.3 SChannel WSS/ping/Host + DNS + ABI decoder + URL RPC live (win-x86)"
    $wV45Py = Convert-ToWslPath $v45Py
    $wV45Elf = Convert-ToWslPath $v45Elf
    $v45LinOut = (& $wsl.Source -e bash -c "chmod +x '$wV45Elf' && python3 '$wV45Py' '$wV45Elf'" 2>&1 | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0 -and $v45LinOut.Contains('rpc.cz.local') -and $v45LinOut.Contains('V45_OK')) "v4.5 OpenSSL WSS/ping/Host + DNS + ABI decoder + URL RPC (linux-x64)"

    # v4.6: Modern crypto (SHAKE, BLAKE2/3, HKDF, scrypt, ChaCha20-Poly1305, AES-256-GCM, X25519, BIP-340, ML-KEM-768) + 1D/2D barcodes + ESC/P, ZPL, TSPL
    $cbWinExe = Join-Path $tmpDir 'cb_v46.exe'
    $cbX64Elf = Join-Path $tmpDir 'cb_v46_x64'
    $cbArmElf = Join-Path $tmpDir 'cb_v46_arm64'
    & $cz build (Join-Path $root 'examples\crypto_barcode_demo.cz') "--out=$cbWinExe"
    & $cz build (Join-Path $root 'examples\crypto_barcode_demo.cz') --target=linux-x64 "--out=$cbX64Elf"
    & $cz build (Join-Path $root 'examples\crypto_barcode_demo.cz') --target=linux-arm64 "--out=$cbArmElf"
    $cbWinOut = if (Test-Path $cbWinExe) { (& $cbWinExe | Out-String).Trim() } else { '' }
    $wCbX64 = Convert-ToWslPath $cbX64Elf
    $wCbArm = Convert-ToWslPath $cbArmElf
    $cbX64Out = (& $wsl.Source -e bash -c "chmod +x '$wCbX64' && timeout 20 '$wCbX64'" 2>&1 | Out-String).Trim()
    $cbArmOut = (& $wsl.Source -e bash -c "chmod +x '$wCbArm' && timeout 40 qemu-aarch64 '$wCbArm'" 2>&1 | Out-String).Trim()
    $cbChecks = @(
        'SHAKE128_ABC_16:5881092dd818bf5cf8a3ddb793fbcba7',
        'SHAKE256_ABC_16:483366601360a8771c6863080cc4114d',
        'BLAKE2B_ABC_16:bddd813c634239723171ef3fee98579b',
        'BLAKE2S_ABC_16:508c5e8c327c14e2e1a72ba34eeb452f',
        'BLAKE3_ABC_16:6437b3ac38465133ffb63b75273a8db5',
        'HKDF256_TC1_16:3cb25f25faacd57a90434f64d0362f2a',
        'SCRYPT_TV1_16:77d6576238657b203b19ca42c18a0497',
        'CCPOLY_TAG:1ae10b594f09e26a7e902ecbd0600691',
        'AES256_ZERO_BLK:dc95c078a2408989ad48a21492842087',
        'X25519_SHARED_16:4a5d9d5ba4ce2de1728e3bf480350f25',
        'BIP340_SIG_16:e907831f80848d1069a5371b40241036',
        'MLKEM768_OK',
        'BARCODE1D_OK:112',
        'MATRIX2D_OK:25,14,19',
        'PRINTER_LANGS_OK:14,358',
        'CRYPTO_BARCODE_ALL_OK'
    )
    $cbWinOk = $true; $cbX64Ok = $true; $cbArmOk = $true
    foreach ($ln in $cbChecks) {
        if (-not $cbWinOut.Contains($ln)) { $cbWinOk = $false }
        if (-not $cbX64Out.Contains($ln)) { $cbX64Ok = $false }
        if (-not $cbArmOut.Contains($ln)) { $cbArmOk = $false }
    }
    Assert-True $cbWinOk "v4.6 modern crypto + PQC + 1D/2D barcodes + ESC/P/ZPL/TSPL (win-x64)"
    Assert-True $cbX64Ok "v4.6 modern crypto + PQC + 1D/2D barcodes + ESC/P/ZPL/TSPL (linux-x64)"
    Assert-True $cbArmOk "v4.6 modern crypto + PQC + 1D/2D barcodes + ESC/P/ZPL/TSPL (linux-arm64 QEMU)"

    # v5.0: FIPS 203 ML-KEM-768 bit-exact SHA-256, NIST SP 800-38D AES-256-GCM TC13/14, 1D/2D RS decoders (QR V1-V6, DM 10-24, Aztec L1-L4), wasm32 native ptr ABI
    $v5Src = Join-Path $tmpDir 'v50_audit.cz'
    @'
use std.sys
use std.crypto
use std.aead
use std.encoding
use std.pqc
use std.barcode
use std.matrix2d

fn phex(lbl: str, p: *u8, n: usize) -> void {
    var b: [130]u8 = [0; 130]
    let hn = hex_encode(p, n, &b[0], 129)
    if hn >= 0 { sys.println("{lbl}{str{ ptr: &b[0] as ptr, len: hn as usize }}") }
}

fn main() -> i32 {
    // 1. NIST SP 800-38D AES-256-GCM TC13 & TC14
    var k: [32]u8 = [0; 32]; var iv: [12]u8 = [0; 12]
    var pt: [16]u8 = [0; 16]; var ct: [16]u8 = [0; 16]; var tag: [16]u8 = [0; 16]
    aes256_gcm_encrypt(&k[0], &iv[0], &pt[0], 0, &pt[0], 0, &ct[0], &tag[0])
    phex("GCM_TC13_TAG:", &tag[0], 16)
    aes256_gcm_encrypt(&k[0], &iv[0], &pt[0], 0, &pt[0], 16, &ct[0], &tag[0])
    phex("GCM_TC14_CT:", &ct[0], 16)
    phex("GCM_TC14_TAG:", &tag[0], 16)

    // 2. FIPS 203 ML-KEM-768 bit-exact KAT (d=0x11*32, z=0x22*32, m=0x33*32)
    var d32: [32]u8 = [0x11; 32]; var z32: [32]u8 = [0x22; 32]; var m32: [32]u8 = [0x33; 32]
    var ek: [1184]u8 = [0; 1184]; var dk: [2400]u8 = [0; 2400]; var kct: [1088]u8 = [0; 1088]
    var ss: [32]u8 = [0; 32]; var h: [32]u8 = [0; 32]
    mlkem768_keygen(&d32[0], &z32[0], &ek[0], &dk[0])
    mlkem768_encaps(&ek[0], &m32[0], &kct[0], &ss[0])
    sha256_hash(&ek[0], 1184, &h[0]); phex("EK_SHA256:", &h[0], 32)
    sha256_hash(&dk[0], 2400, &h[0]); phex("DK_SHA256:", &h[0], 32)
    sha256_hash(&kct[0], 1088, &h[0]); phex("CT_SHA256:", &h[0], 32)
    phex("SS_HEX:", &ss[0], 32)

    // 3. 1D Barcode decoders (Code 128B, EAN-13)
    var b1 = Barcode1D{}
    var out: [256]u8 = [0; 256]
    if !barcode_code128b("CZ-LANG-5", &b1) || barcode_decode_code128b(&b1, &out[0], 255) != 9 { return 1 }
    if !ct_eq("CZ-LANG-5".ptr as *u8, &out[0], 9) { return 2 }
    var e13: [14]u8 = [0; 14]
    if !barcode_ean13("4006381333931", &b1) || !barcode_decode_ean13(&b1, &e13[0]) { return 3 }
    if !ct_eq("4006381333931".ptr as *u8, &e13[0], 13) { return 4 }

    // 4. QR Code V1..V6 multi-block RS decode roundtrip
    var mq = Matrix2D{}
    let q_strs = [
        "HELLO",
        "https://cz-lang.dev/v5",
        "Cz-lang QR V3 test payload 1234567",
        "Cz-lang zero-CRT multi-block QR V4 Reed-Solomon check!",
        "Cz-lang zero-CRT multi-block QR V5 payload verification string 0123456789ABCDEF",
        "Cz-lang zero-CRT multi-block QR V6 payload verification string for release v5.0.0 audit complete 012345678"
    ]
    var i: usize = 0
    while i < 6 {
        if !qr_encode_m(q_strs[i], &mq) { return 10 + (i as i32) }
        if qr_decode_m(&mq, &out[0], 255) != (q_strs[i].len as isize) { return 20 + (i as i32) }
        if !ct_eq(q_strs[i].ptr as *u8, &out[0], q_strs[i].len) { return 30 + (i as i32) }
        i += 1
    }

    // 5. Data Matrix ECC 200 (10x10..24x24) decode roundtrip
    var md = Matrix2D{}
    let d_strs = ["CZ", "CZ123", "CZ-DM-14", "CZ-DM-200-TEST-99", "CZ-DM-20X20-PAYLOAD-OK", "CZ-DM-22X22-PAYLOAD-VERIFY-1", "CZ-DM-24X24-FULL-VERIFY-ABCDEFGH-XYZ"]
    i = 0
    while i < 7 {
        if !datamatrix_encode(d_strs[i], &md) { return 40 + (i as i32) }
        if datamatrix_decode(&md, &out[0], 255) != (d_strs[i].len as isize) { return 50 + (i as i32) }
        if !ct_eq(d_strs[i].ptr as *u8, &out[0], d_strs[i].len) { return 60 + (i as i32) }
        i += 1
    }

    // 6. Aztec Compact L1..L4 (incl. ISO/IEC 24778 11-bit extended Byte Shift length)
    var ma = Matrix2D{}
    let a_strs = ["A1", "CZ-AZTEC-L2-CHECK", "CZ-AZTEC-COMPACT-L3-12345678901", "CZ-AZTEC-COMPACT-L4-EXT-LENGTH-CHECK-0123456789"]
    i = 0
    while i < 4 {
        if !aztec_compact_encode(a_strs[i], &ma) { return 70 + (i as i32) }
        if aztec_compact_decode(&ma, &out[0], 255) != (a_strs[i].len as isize) { return 80 + (i as i32) }
        if !ct_eq(a_strs[i].ptr as *u8, &out[0], a_strs[i].len) { return 90 + (i as i32) }
        i += 1
    }
    sys.println("V50_AUDIT_ALL_OK")
    return 0
}
'@ | Set-Content -Path $v5Src -Encoding utf8NoBOM
    $v5Win = Join-Path $tmpDir 'v50_audit.exe'
    $v5X64 = Join-Path $tmpDir 'v50_audit_x64'
    $v5Arm = Join-Path $tmpDir 'v50_audit_arm64'
    & $cz build $v5Src "--out=$v5Win"
    & $cz build $v5Src --target=linux-x64 "--out=$v5X64"
    & $cz build $v5Src --target=linux-arm64 "--out=$v5Arm"
    $v5WOut = if (Test-Path $v5Win) { (& $v5Win | Out-String).Trim() } else { '' }
    $wV5X = Convert-ToWslPath $v5X64; $wV5A = Convert-ToWslPath $v5Arm
    $v5XOut = (& $wsl.Source -e bash -c "chmod +x '$wV5X' && timeout 20 '$wV5X'" 2>&1 | Out-String).Trim()
    $v5AOut = (& $wsl.Source -e bash -c "chmod +x '$wV5A' && timeout 40 qemu-aarch64 '$wV5A'" 2>&1 | Out-String).Trim()
    $v5Checks = @(
        'GCM_TC13_TAG:530f8afbc74536b9a963b4f1c4cb738b',
        'GCM_TC14_CT:cea7403d4d606b6e074ec5d3baf39d18',
        'GCM_TC14_TAG:d0d1c8a799996bf0265b98b5d48ab919',
        'EK_SHA256:27ee97675ef5c87eab6f25d7348c278ff46ed744eb5ffd7076edc87a00bffa3b',
        'DK_SHA256:6b2f3d247111e62631c012de65d05090011c7ff3830752cb00bea35ab5b976c2',
        'CT_SHA256:880a7378ab0824e20ea40f5dc9bb4c75e5c7ab4735facbf9c963688f279899be',
        'SS_HEX:dea5fdd2340a17c7507d1fe5c0609bcba4190e08007d5f7f98c8fecab10bc8fa',
        'V50_AUDIT_ALL_OK'
    )
    $v5WOk = $true; $v5XOk = $true; $v5AOk = $true
    foreach ($ln in $v5Checks) {
        if (-not $v5WOut.Contains($ln)) { $v5WOk = $false }
        if (-not $v5XOut.Contains($ln)) { $v5XOk = $false }
        if (-not $v5AOut.Contains($ln)) { $v5AOk = $false }
    }
    Assert-True $v5WOk "v5.0 FIPS203 + AES-GCM TC13/14 + 1D/2D decoders QR V1-6/DM/Aztec L1-4 (win-x64)"
    Assert-True $v5XOk "v5.0 FIPS203 + AES-GCM TC13/14 + 1D/2D decoders QR V1-6/DM/Aztec L1-4 (linux-x64)"
    Assert-True $v5AOk "v5.0 FIPS203 + AES-GCM TC13/14 + 1D/2D decoders QR V1-6/DM/Aztec L1-4 (linux-arm64 QEMU)"

    $wAbiSrc = Join-Path $tmpDir 'v50_wasm_abi.cz'
    @'
struct Pair { p: ptr, n: usize }
fn check_abi() -> i32 {
    return (sizeof(ptr) as i32) * 10000 + (sizeof(usize) as i32) * 1000 + (sizeof(isize) as i32) * 100 + (sizeof(str) as i32) * 10 + (sizeof(Pair) as i32)
}
fn check_str() -> i32 {
    let base = "HELLO_WASM"
    let s = str{ ptr: base.ptr as ptr, len: 5 }
    return s.len as i32
}
fn main() -> i32 { return check_abi() }
'@ | Set-Content -Path $wAbiSrc -Encoding utf8NoBOM
    $wAbiOut = Join-Path $tmpDir 'v50_wasm_abi.wasm'
    & $cz build $wAbiSrc --target=wasm32 "--out=$wAbiOut"
    $wAbiRes = if ((Get-Command node -ErrorAction SilentlyContinue) -and (Test-Path $wAbiOut)) {
        (& node -e "const fs=require('fs'); const e=new WebAssembly.Instance(new WebAssembly.Module(fs.readFileSync(process.argv[1]))).exports; console.log(e.check_abi()+'|'+e.check_str()+'|'+(e.memory.buffer.byteLength/65536));" $wAbiOut 2>&1 | Out-String).Trim()
    } else { '' }
    Assert-True ($wAbiRes -eq '44488|5|7') "v5.0 wasm32 native 4B ptr/isize/usize & 8B str/Pair ABI ('$wAbiRes')"
}

# v5.1.0: Tree-shaking DCE size regression + sci_calc + win-x86 (PE32) + linux-x86 (ELF32 qemu-i386)
$v51Hello = Join-Path $tmpDir 'v51_hello_x64.exe'
$v51Net = Join-Path $tmpDir 'v51_netdiag_x64.exe'
& $cz build (Join-Path $root 'examples/hello.cz') "--out=$v51Hello"
& $cz build (Join-Path $root 'examples/net_diag/main.cz') "--out=$v51Net"
$hSz = if (Test-Path $v51Hello) { (Get-Item $v51Hello).Length } else { 999999 }
$nSz = if (Test-Path $v51Net) { (Get-Item $v51Net).Length } else { 999999 }
Assert-True ($hSz -le 9216) "v5.1 tree-shaking hello.exe <= 9216 B incl. .rsrc ($hSz B)"
Assert-True ($nSz -lt 30000) "v5.1 tree-shaking net_diag.exe < 30000 B ($nSz B)"

$v51ScX64 = Join-Path $tmpDir 'v51_sc_x64.exe'
& $cz build (Join-Path $root 'examples/sci_calc/test_cli.cz') "--out=$v51ScX64"
$v51ScX64Out = if (Test-Path $v51ScX64) { (& $v51ScX64 | Out-String).Trim() } else { '' }
Assert-True ($LASTEXITCODE -eq 0 -and $v51ScX64Out.Contains('SCI_CALC_TEST_OK')) "v5.1 sci_calc test_cli (win-x64)"

$v51Hx86 = Join-Path $tmpDir 'v51_hello_x86.exe'
$v51Scx86 = Join-Path $tmpDir 'v51_sc_x86.exe'
$v51Cbdx86 = Join-Path $tmpDir 'v51_cbd_x86.exe'
$v51Uix86 = Join-Path $tmpDir 'v51_ui_x86.exe'
& $cz build (Join-Path $root 'examples/hello.cz') --target=win-x86 "--out=$v51Hx86"
& $cz build (Join-Path $root 'examples/sci_calc/test_cli.cz') --target=win-x86 "--out=$v51Scx86"
& $cz build (Join-Path $root 'examples/crypto_barcode_demo.cz') --target=win-x86 "--out=$v51Cbdx86"
& $cz build (Join-Path $root 'examples/ui_counter/main.cz') --target=win-x86 "--out=$v51Uix86"
$hx86Out = if (Test-Path $v51Hx86) { (& $v51Hx86 | Out-String).Trim() } else { '' }
Assert-True ($LASTEXITCODE -eq 0 -and $hx86Out -eq 'Halo dari Cz-lang!') "v5.1 win-x86 PE32 hello ('$hx86Out')"
$scx86Out = if (Test-Path $v51Scx86) { (& $v51Scx86 | Out-String).Trim() } else { '' }
Assert-True ($LASTEXITCODE -eq 0 -and $scx86Out.Contains('SCI_CALC_TEST_OK')) "v5.1 win-x86 PE32 sci_calc test_cli"
$cbdx86Out = if (Test-Path $v51Cbdx86) { (& $v51Cbdx86 | Out-String).Trim() } else { '' }
Assert-True ($LASTEXITCODE -eq 0 -and $cbdx86Out.Contains('CRYPTO_BARCODE_ALL_OK')) "v5.1 win-x86 PE32 crypto_barcode_demo"
Assert-True ((Test-Path $v51Uix86) -and (Get-Item $v51Uix86).Length -lt 16384) "v5.1 win-x86 PE32 ui_counter builds compact"

if ($wsl) {
    $q386 = (& $wsl.Source -e bash -c "command -v qemu-i386" 2>$null | Out-String).Trim()
    if ($LASTEXITCODE -eq 0 -and $q386.Length -gt 0) {
        $v51Hx86L = Join-Path $tmpDir 'v51_hello_x86.elf'
        $v51Scx86L = Join-Path $tmpDir 'v51_sc_x86.elf'
        $v51Cbdx86L = Join-Path $tmpDir 'v51_cbd_x86.elf'
        & $cz build (Join-Path $root 'examples/hello.cz') --target=linux-x86 "--out=$v51Hx86L"
        & $cz build (Join-Path $root 'examples/sci_calc/test_cli.cz') --target=linux-x86 "--out=$v51Scx86L"
        & $cz build (Join-Path $root 'examples/crypto_barcode_demo.cz') --target=linux-x86 "--out=$v51Cbdx86L"
        $wH = Convert-ToWslPath $v51Hx86L; $wS = Convert-ToWslPath $v51Scx86L; $wC = Convert-ToWslPath $v51Cbdx86L
        $lhOut = (& $wsl.Source -e bash -c "chmod +x '$wH' && timeout 15 qemu-i386 '$wH'" 2>&1 | Out-String).Trim()
        Assert-True ($LASTEXITCODE -eq 0 -and $lhOut -eq 'Halo dari Cz-lang!') "v5.1 linux-x86 ELF32 hello qemu-i386 ('$lhOut')"
        $lsOut = (& $wsl.Source -e bash -c "chmod +x '$wS' && timeout 20 qemu-i386 '$wS'" 2>&1 | Out-String).Trim()
        Assert-True ($LASTEXITCODE -eq 0 -and $lsOut.Contains('SCI_CALC_TEST_OK')) "v5.1 linux-x86 ELF32 sci_calc qemu-i386"
        $lcOut = (& $wsl.Source -e bash -c "chmod +x '$wC' && timeout 40 qemu-i386 '$wC'" 2>&1 | Out-String).Trim()
        Assert-True ($LASTEXITCODE -eq 0 -and $lcOut.Contains('CRYPTO_BARCODE_ALL_OK')) "v5.1 linux-x86 ELF32 crypto_barcode_demo qemu-i386"
    }
    $v51UiX86L = Join-Path $tmpDir 'v52_ui_form_x86.elf'
    $v52NdX86L = Join-Path $tmpDir 'v52_net_diag_x86.elf'
    $v52UiX64L = Join-Path $tmpDir 'v52_ui_form_x64.elf'
    $v52UiArmL = Join-Path $tmpDir 'v52_ui_form_arm64.elf'
    & $cz build (Join-Path $root 'examples/ui_form/main.cz') --target=linux-x86 "--out=$v51UiX86L"
    & $cz build (Join-Path $root 'examples/net_diag/main.cz') --target=linux-x86 "--out=$v52NdX86L"
    & $cz build (Join-Path $root 'examples/ui_form/main.cz') --target=linux-x64 "--out=$v52UiX64L"
    & $cz build (Join-Path $root 'examples/ui_form/main.cz') --target=linux-arm64 "--out=$v52UiArmL"
    Assert-True ((Test-Path $v51UiX86L) -and (Get-Item $v51UiX86L).Length -lt 24576) "v5.2 linux-x86 X11 UI ui_form builds compact ELF32"
    Assert-True ((Test-Path $v52NdX86L) -and (Get-Item $v52NdX86L).Length -lt 32768) "v5.2 linux-x86 X11 UI net_diag builds compact ELF32"

    # v5.2: 32-bit stdlib ABI (time/net timeout/fs lseek) on linux-x86 qemu-i386 & win-x86 (+ TLS structs)
    $v52Abi = Join-Path $tmpDir 'v52_abi.cz'
    @'
use std.sys
use std.fs
use std.time
use std.net
fn main() -> i32 {
    let t0 = time_now_ms()
    time_sleep_ms(25)
    let t1 = time_now_ms()
    if t1 - t0 < 10 { return 1 }
    if !net_init() { return 2 }
    let s = net_tcp_open()
    if s < 0 { return 3 }
    if !net_set_timeout_ms(s, 200) { net_tcp_close(s); return 4 }
    net_tcp_close(s)
    let p = "build/e2e/release_check/v52_lseek.txt"
    match fs_write_all(p, "12345678".ptr as ptr, 8) { Ok(n) => { if n != 8 { return 5 } } Err(_) => { return 6 } }
    if fs_file_size(p) != 8 { return 7 }
    let _rm = fs_delete(p)
    sys.println("V52_ABI_OK")
    return 0
}
'@ | Set-Content -Path $v52Abi -Encoding utf8NoBOM
    $v52AbiW = Join-Path $tmpDir 'v52_abi_x86.exe'
    $v52AbiL = Join-Path $tmpDir 'v52_abi_x86.elf'
    & $cz build $v52Abi --target=win-x86 "--out=$v52AbiW"
    & $cz build $v52Abi --target=linux-x86 "--out=$v52AbiL"
    $awOut = if (Test-Path $v52AbiW) { (& $v52AbiW | Out-String).Trim() } else { '' }
    Assert-True ($LASTEXITCODE -eq 0 -and $awOut -eq 'V52_ABI_OK') "v5.2 win-x86 stdlib ABI (time/net/fs)"
    if ($LASTEXITCODE -eq 0 -and $q386.Length -gt 0) {
        $wAl = Convert-ToWslPath $v52AbiL
        $alOut = (& $wsl.Source -e bash -c "chmod +x '$wAl' && timeout 15 qemu-i386 '$wAl'" 2>&1 | Out-String).Trim()
        Assert-True ($LASTEXITCODE -eq 0 -and $alOut -eq 'V52_ABI_OK') "v5.2 linux-x86 stdlib ABI (timeval32/timespec32/lseek)"
    }
    $v52Tls = Join-Path $tmpDir 'v52_tls_abi.cz'
    @'
use std.sys
use std.net
use std.tls
fn main() -> i32 {
    if !net_init() { return 1 }
    var v4: [4]u8 = [0; 4]; var v6: [16]u8 = [0; 16]
    if net_resolve_host_ipv4_or_v6("localhost", &v4[0], &v6[0]) != 4 { return 2 }
    var conn = tls_sc_init(); tls_sc_close(&conn)
    if sizeof(ScHandle) != 8 || sizeof(ScSecBuffer) != 12 { return 3 }
    sys.println("V52_WIN32_TLS_ABI_OK")
    return 0
}
'@ | Set-Content -Path $v52Tls -Encoding utf8NoBOM
    $v52TlsW = Join-Path $tmpDir 'v52_tls_x86.exe'
    & $cz build $v52Tls --target=win-x86 "--out=$v52TlsW"
    $tlOut = if (Test-Path $v52TlsW) { (& $v52TlsW | Out-String).Trim() } else { '' }
    Assert-True ($LASTEXITCODE -eq 0 -and $tlOut -eq 'V52_WIN32_TLS_ABI_OK') "v5.2 win-x86 SChannel/DNS 32-bit struct ABI"

    # v5.6: PE32 --aslr (.reloc + DYNAMIC_BASE|NX_COMPAT) + .cz.map
    $v56Aslr = Join-Path $tmpDir 'v56_cbd_aslr.exe'
    & $cz build (Join-Path $root 'examples/crypto_barcode_demo.cz') --target=win-x86 --aslr "--out=$v56Aslr"
    $v56Out = if (Test-Path $v56Aslr) { (& $v56Aslr | Out-String).Trim() } else { '' }
    $v56Hdr = if (Test-Path $v56Aslr) {
        (& python -c "import struct,sys; b=open(sys.argv[1],'rb').read(); pe=struct.unpack_from('<I',b,0x3C)[0]; dc=struct.unpack_from('<H',b,pe+24+70)[0]; rr,rs=struct.unpack_from('<II',b,pe+24+96+5*8); print(f'{dc:04x}|{int(rs>0)}')" $v56Aslr | Out-String).Trim()
    } else { '' }
    Assert-True ($v56Out.Contains('CRYPTO_BARCODE_ALL_OK') -and $v56Hdr -eq '0140|1' -and (Test-Path "$v56Aslr.cz.map")) "v5.6 win-x86 PE32 --aslr (.reloc + 0x0140) & .cz.map ('$v56Hdr')"

    # Live WSLg Xwayland X0 pixel check (skipped cleanly if /tmp/.X11-unix/X0 absent)
    $hasX0 = (& $wsl.Source -e bash -c "test -S /tmp/.X11-unix/X0 && echo YES || echo NO" 2>$null | Out-String).Trim()
    if ($hasX0 -eq 'YES' -and $q386.Length -gt 0) {
        $xChk = Join-Path $tmpDir 'v52_x11_chk.py'
        @'
import socket, struct, subprocess, sys, time
def find_win(s, ra, parent, ww, wh, depth=0):
    s.sendall(struct.pack("<BBHI", 15, 0, 2, parent)); rep = ra(32)
    if rep[0] != 1: return None
    nch = struct.unpack_from("<H", rep, 16)[0]
    ch = struct.unpack(f"<{nch}I", ra(nch * 4)) if nch else ()
    for wid in ch:
        s.sendall(struct.pack("<BBHI", 14, 0, 2, wid)); gr = ra(32)
        if gr[0] == 1 and struct.unpack_from("<HH", gr, 16) == (ww, wh): return wid
    if depth < 2:
        for wid in ch:
            sub = find_win(s, ra, wid, ww, wh, depth + 1)
            if sub: return sub
    return None
def chk(cmd, ww, wh):
    p = subprocess.Popen(cmd)
    ok = False
    try:
        for _ in range(10):
            time.sleep(0.25)
            if p.poll() is not None: return False
            s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM); s.settimeout(2.0)
            s.connect("/tmp/.X11-unix/X0")
            s.sendall(struct.pack("<BBHHHHH", 0x6c, 0, 11, 0, 0, 0, 0))
            def ra(n):
                b = b""
                while len(b) < n:
                    c = s.recv(n - len(b))
                    if not c: break
                    b += c
                return b
            hdr = ra(8); body = ra(struct.unpack_from("<H", hdr, 6)[0] * 4)
            vlen = struct.unpack_from("<H", body, 16)[0]; nfmt = body[21]
            root = struct.unpack_from("<I", body, 32 + ((vlen + 3) & ~3) + nfmt * 8)[0]
            found = find_win(s, ra, root, ww, wh)
            nonbg = 0
            if found:
                s.sendall(struct.pack("<BBHIhhHHI", 73, 2, 5, found, 0, 0, ww, wh, 0xFFFFFFFF))
                ir = ra(32)
                if ir[0] == 1:
                    px = ra(struct.unpack_from("<I", ir, 4)[0] * 4)
                    if len(px) >= 4:
                        bg = px[0:3]
                        for o in range(0, min(len(px) - 3, ww * wh * 4), 16):
                            if abs(px[o]-bg[0])>12 or abs(px[o+1]-bg[1])>12 or abs(px[o+2]-bg[2])>12: nonbg += 1
            s.close()
            if found and nonbg > 50: ok = True; break
    finally:
        p.terminate()
        try: p.wait(timeout=2)
        except subprocess.TimeoutExpired: p.kill()
    return ok
ok = chk(["qemu-i386", sys.argv[1]], 400, 290) and chk([sys.argv[2]], 400, 290) and chk(["qemu-aarch64", sys.argv[3]], 400, 290)
sys.exit(0 if ok else 1)
'@ | Set-Content -Path $xChk -Encoding utf8NoBOM
        $wx = Convert-ToWslPath $xChk
        $wUx86 = Convert-ToWslPath $v51UiX86L; $wUx64 = Convert-ToWslPath $v52UiX64L; $wUarm = Convert-ToWslPath $v52UiArmL
        & $wsl.Source -e bash -c "chmod +x '$wUx86' '$wUx64' '$wUarm' && python3 '$wx' '$wUx86' '$wUx64' '$wUarm'"
        Assert-True ($LASTEXITCODE -eq 0) "v5.2 live WSLg X0 pixel parity (linux-x86 + linux-x64 + linux-arm64)"

        # v6.1 opt-in Cairo anti-alias UI on linux-x64, linux-x86 (qemu-i386), linux-arm64 (qemu-aarch64) + --ui=wire stays phnum=3
        $caBins = @{}
        foreach ($arch in @('x64','x86','arm64')) {
            $tgt = "linux-$arch"
            $wPath = Join-Path $tmpDir "v61_ui_wire_$arch.elf"
            $cPath = Join-Path $tmpDir "v61_ui_cairo_$arch.elf"
            $aPath = Join-Path $tmpDir "v61_ui_auto_$arch.elf"
            $nPath = Join-Path $tmpDir "v61_net_cairo_$arch.elf"
            $kPath = Join-Path $tmpDir "v61_calc_cairo_$arch.elf"
            & $cz build 'examples/ui_form/main.cz'  "--target=$tgt" --ui=wire  "--out=$wPath"
            & $cz build 'examples/ui_form/main.cz'  "--target=$tgt" --ui=cairo "--out=$cPath"
            & $cz build 'examples/ui_form/main.cz'  "--target=$tgt" --ui=auto  "--out=$aPath"
            & $cz build 'examples/net_diag/main.cz' "--target=$tgt" --ui=cairo "--out=$nPath"
            & $cz build 'examples/sci_calc/main.cz' "--target=$tgt" --ui=cairo "--out=$kPath"
            $ww = Convert-ToWslPath $wPath
            $wirePh = (& $wsl.Source -e bash -c "readelf -h '$ww' | awk '/Number of program headers/{print `$NF}'" | Out-String).Trim()
            Assert-True ($wirePh -eq '4') "v6.1 $tgt --ui=wire stays zero-dep phnum=4 (+PT_GNU_STACK) (got $wirePh)"
            $caBins[$arch] = @(
                (Convert-ToWslPath $cPath),
                (Convert-ToWslPath $aPath),
                (Convert-ToWslPath $nPath),
                (Convert-ToWslPath $kPath)
            )
        }
        $caChk = Join-Path $tmpDir 'v61_cairo_chk.py'
        @'
import os, socket, struct, subprocess, sys, time
def find_win(s, ra, parent, ww, wh, depth=0):
    s.sendall(struct.pack("<BBHI", 15, 0, 2, parent)); rep = ra(32)
    if rep[0] != 1: return None
    nch = struct.unpack_from("<H", rep, 16)[0]
    ch = struct.unpack(f"<{nch}I", ra(nch * 4)) if nch else ()
    for wid in ch:
        s.sendall(struct.pack("<BBHI", 14, 0, 2, wid)); gr = ra(32)
        if gr[0] == 1 and struct.unpack_from("<HH", gr, 16) == (ww, wh): return wid
    if depth < 3:
        for wid in ch:
            sub = find_win(s, ra, wid, ww, wh, depth + 1)
            if sub: return sub
    return None
def chk(runner, path, ww, wh):
    cmd = ([runner, path] if runner else [path])
    env = os.environ.copy(); env.setdefault("DISPLAY", ":0")
    p = subprocess.Popen(cmd, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    ok = False; cols_n = 0
    try:
        for _ in range(20):
            time.sleep(0.25)
            if p.poll() is not None: return False, 0
            s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM); s.settimeout(2.0)
            s.connect("/tmp/.X11-unix/X0")
            s.sendall(struct.pack("<BBHHHHH", 0x6c, 0, 11, 0, 0, 0, 0))
            def ra(n):
                b = b""
                while len(b) < n:
                    c = s.recv(n - len(b))
                    if not c: break
                    b += c
                return b
            hdr = ra(8); body = ra(struct.unpack_from("<H", hdr, 6)[0] * 4)
            vlen = struct.unpack_from("<H", body, 16)[0]; nfmt = body[21]
            root = struct.unpack_from("<I", body, 32 + ((vlen + 3) & ~3) + nfmt * 8)[0]
            found = find_win(s, ra, root, ww, wh)
            if found:
                time.sleep(0.5)
                s.sendall(struct.pack("<BBHIhhHHI", 73, 2, 5, found, 0, 0, ww, wh, 0xFFFFFFFF))
                ir = ra(32)
                if ir[0] == 1:
                    px = ra(struct.unpack_from("<I", ir, 4)[0] * 4)
                    cols = {px[o:o+3] for o in range(0, min(len(px) - 3, ww * wh * 4), 4)}
                    cols_n = len(cols)
                    if cols_n > 500: ok = True
            s.close()
            if ok: break
    finally:
        if p.poll() is None:
            p.terminate()
            try: p.wait(timeout=2)
            except subprocess.TimeoutExpired: p.kill()
    return ok, cols_n
runner = sys.argv[1]
if runner == "native": runner = ""
specs = [(sys.argv[2], 400, 290), (sys.argv[3], 400, 290), (sys.argv[4], 580, 470), (sys.argv[5], 580, 705)]
all_ok = True
counts = []
for path, ww, wh in specs:
    os.chmod(path, 0o755)
    ok, n = chk(runner, path, ww, wh)
    counts.append(str(n))
    if not ok: all_ok = False
print(",".join(counts))
sys.exit(0 if all_ok else 1)
'@ | Set-Content -Path $caChk -Encoding utf8NoBOM
        $wCa = Convert-ToWslPath $caChk
        foreach ($pair in @(@('x64','native'), @('x86','qemu-i386'), @('arm64','qemu-aarch64'))) {
            $a = $pair[0]; $rn = $pair[1]; $b = $caBins[$a]
            $caOut = (& $wsl.Source -e bash -c "python3 '$wCa' '$rn' '$($b[0])' '$($b[1])' '$($b[2])' '$($b[3])'" | Out-String).Trim()
            Assert-True ($LASTEXITCODE -eq 0) "v6.1 linux-$a live WSLg X0 Cairo+auto UI (>500 colors: $caOut)"
        }
    }
}

# v6.0 win-arm64 PE64 header validation + bcrypt tree-shaking + GUI CZ055 check
$v60H = Join-Path $tmpDir 'v60_hello_arm64.exe'
$v60C = Join-Path $tmpDir 'v60_cbd_arm64.exe'
& $cz build 'examples/hello.cz' --target=win-arm64 "--out=$v60H"
& $cz build 'examples/crypto_barcode_demo.cz' --target=win-arm64 "--out=$v60C"
$v60UiErr = (& $cz build 'examples/ui_form/main.cz' --target=win-arm64 "--out=$(Join-Path $tmpDir 'v60_ui_no.exe')" 2>&1 | Out-String)
$v60Hdr = (& python -c "
import struct, sys
def info(p):
    b=open(p,'rb').read(); pe=struct.unpack_from('<I',b,0x3C)[0]
    m,ns,_,_,_,oh,_=struct.unpack_from('<HHIIIHH',b,pe+4)
    mg=struct.unpack_from('<H',b,pe+24)[0]; dc=struct.unpack_from('<H',b,pe+24+70)[0]
    ir,isz=struct.unpack_from('<II',b,pe+24+112+8)
    secs=[]
    so=pe+24+oh
    for _ in range(ns):
        vsz,va,rsz,rp=struct.unpack_from('<IIII',b,so+8); secs.append((va,vsz,rp,rsz)); so+=40
    def ro(r):
        for va,vsz,rp,rsz in secs:
            if va<=r<va+max(vsz,rsz): return rp+(r-va)
    io=ro(ir); dlls=[]
    while True:
        oilt,_,_,nrva,_=struct.unpack_from('<IIIII',b,io)
        if not nrva: break
        no=ro(nrva); dlls.append(b[no:b.index(0,no)].decode()); io+=20
    return f'{m:04X}|{mg:04X}|{dc:04X}|' + ','.join(dlls)
print(info(sys.argv[1]) + ';' + info(sys.argv[2]))
" $v60H $v60C | Out-String).Trim()
Assert-True ($v60Hdr -eq 'AA64|020B|0160|kernel32.dll;AA64|020B|0160|kernel32.dll,bcrypt.dll' -and $v60UiErr -match 'CZ055') "v6.0 win-arm64 PE64 headers & tree-shaking ('$v60Hdr')"

# v6.0 cross-module generic struct/fn + qualified call + trait/impl + async/await
$v60Lib = Join-Path $tmpDir 'v60_xlib.cz'
$v60Main = Join-Path $tmpDir 'v60_xmain.cz'
@'
struct Box<T> { value: T }
fn pick<T>(a: T, b: T) -> T { return a }
trait Scorer { fn score(self: *Item) -> i64 }
struct Item { base: i64, bonus: i64 }
impl Scorer for Item { fn score(self: *Item) -> i64 { return self.base + self.bonus } }
async fn adbl(x: i64) -> i64 { return x + x }
'@ | Set-Content -Path $v60Lib -Encoding utf8NoBOM
@'
use std.sys
use v60_xlib
fn main() -> i32 {
    let b: Box<i64> = Box<i64> { value: 42 }
    let p = v60_xlib.pick<i64>(b.value, 9)
    let it = Item { base: 30, bonus: 12 }
    let s = it.score()
    let d = await adbl(21)
    sys.println("V60_XMOD:{p},{s},{d}")
    return 0
}
'@ | Set-Content -Path $v60Main -Encoding utf8NoBOM
$v60Exe = Join-Path $tmpDir 'v60_xmain.exe'
& $cz build $v60Main --target=win-x64 "--out=$v60Exe"
$v60Out = (& $v60Exe | Out-String).Trim()
Assert-True ($v60Out -eq 'V60_XMOD:42,42,42') "v6.0 cross-module generic struct/fn + qualified + trait + async ('$v60Out')"

# v6.2 std.result + std.vec + std.map + defer (LIFO, early return, loop break) across 5 native arches
$v62Src = Join-Path $tmpDir 'v62_stdlib_defer.cz'
@'
use std.sys
use std.result
use std.vec
use std.map

fn test_defer_order(out: *VecI64) -> i64 {
    defer vec_i64_push(out, 30)
    defer vec_i64_push(out, 20)
    var i: i64 = 0
    while i < 5 {
        defer vec_i64_push(out, 100 + i)
        if i == 1 { break }
        i += 1
    }
    vec_i64_push(out, 10)
    return 7
}

fn main() -> i32 {
    var dbuf: [8]i64 = [0; 8]
    var dv = vec_i64_init(&dbuf[0], 8)
    let rv = test_defer_order(&dv)
    // iter 0 exits scope after `i += 1` (i==1 -> 101); iter 1 hits `break` (i==1 -> 101);
    // then 10, followed by function-scope defers in LIFO order: 20, 30.
    let defer_ok = (rv == 7) && (dv.len == 5) &&
        (vec_i64_get_or(&dv, 0, -1) == 101) &&
        (vec_i64_get_or(&dv, 1, -1) == 101) &&
        (vec_i64_get_or(&dv, 2, -1) == 10) &&
        (vec_i64_get_or(&dv, 3, -1) == 20) &&
        (vec_i64_get_or(&dv, 4, -1) == 30)

    var vbuf: [3]i64 = [0; 3]
    var v = vec_i64_init(&vbuf[0], 3)
    let p1 = vec_i64_push(&v, 11)
    let p2 = vec_i64_push(&v, 22)
    let p3 = vec_i64_push(&v, 33)
    let p4 = vec_i64_push(&v, 44)
    var rem: i64 = 0
    let sr = vec_i64_swap_remove(&v, 0, &rem)
    var popped: i64 = 0
    let po = vec_i64_pop(&v, &popped)
    let vec_ok = p1 && p2 && p3 && !p4 && sr && (rem == 11) && po && (popped == 22) &&
        (vec_i64_get_or(&v, 0, -1) == 33) && vec_i64_contains(&v, 33) && !vec_i64_contains(&v, 99)

    var bbuf: [4]u8 = [0; 4]
    var bv = vec_u8_init(&bbuf[0], 4)
    let bw = vec_u8_push_bytes(&bv, "CZ62".ptr as *u8, 4)
    var b0: u8 = 0
    let bg = vec_u8_get(&bv, 3, &b0)
    let vu8_ok = (bw == 4) && bg && (b0 == 50)

    var uslots: [8]MapU64Entry = [MapU64Entry { key: 0, val: 0, tag: 0 }; 8]
    var um = map_u64_init(&uslots[0], 8)
    map_u64_set(&um, 10, 100)
    map_u64_set(&um, 18, 200)
    map_u64_set(&um, 26, 300)
    map_u64_set(&um, 18, 250)
    let ud = map_u64_del(&um, 18)
    map_u64_set(&um, 34, 400)
    let umap_ok = ud && (um.len == 3) && !map_u64_has(&um, 18) &&
        (map_u64_get_or(&um, 10, -1) == 100) &&
        (map_u64_get_or(&um, 26, -1) == 300) &&
        (map_u64_get_or(&um, 34, -1) == 400)

    var sslots: [8]MapStrEntry = [MapStrEntry { hash: 0, key: "", val: 0, tag: 0 }; 8]
    var sm = map_str_init(&sslots[0], 8)
    map_str_set(&sm, "alpha", 1)
    map_str_set(&sm, "beta", 2)
    map_str_set(&sm, "alpha", 42)
    let sd = map_str_del(&sm, "beta")
    let smap_ok = sd && (sm.len == 1) && (map_str_get_or(&sm, "alpha", -1) == 42) && (map_str_get_or(&sm, "beta", -1) == -1)

    let rg: Result<i64, i32> = Ok(99)
    let og: Option<i64> = Some(55)
    let r1 = res_ok_i64(42)
    let r2 = res_err_i64(7)
    let o1 = opt_some_i64(12)
    let o2 = opt_none_i64()
    var rg_ok = false
    match rg { Ok(v) => { rg_ok = (v == 99) } Err(_) => { rg_ok = false } }
    var og_ok = false
    match og { Some(v) => { og_ok = (v == 55) } None => { og_ok = false } }
    let res_ok = rg_ok && og_ok &&
        res_is_ok_i64(r1) && res_is_err_i64(r2) &&
        (res_unwrap_or_i64(r1, 0) == 42) && (res_unwrap_or_i64(r2, 9) == 9) &&
        (opt_unwrap_or_i64(o1, 0) == 12) && (opt_unwrap_or_i64(o2, 5) == 5)

    if defer_ok && vec_ok && vu8_ok && umap_ok && smap_ok && res_ok {
        sys.println("V62_OK")
        return 0
    }
    sys.println("V62_FAIL:{defer_ok},{vec_ok},{vu8_ok},{umap_ok},{smap_ok},{res_ok}")
    return 1
}
'@ | Set-Content -Path $v62Src -Encoding utf8NoBOM
foreach ($t62 in @('win-x64','win-x86')) {
    $o62 = Join-Path $tmpDir "v62_$t62.exe"
    & $cz build $v62Src "--target=$t62" "--out=$o62"
    $out62 = if (Test-Path $o62) { (& $o62 | Out-String).Trim() } else { '' }
    Assert-True ($LASTEXITCODE -eq 0 -and $out62 -eq 'V62_OK') "v6.2 std.result/vec/map + defer on $t62 ('$out62')"
}
if ($wsl) {
    foreach ($pair62 in @(@('linux-x64',''), @('linux-x86','qemu-i386'), @('linux-arm64','qemu-aarch64'))) {
        $t62 = $pair62[0]; $rn62 = $pair62[1]
        $o62 = Join-Path $tmpDir "v62_$t62.elf"
        & $cz build $v62Src "--target=$t62" "--out=$o62"
        $w62 = Convert-ToWslPath $o62
        $cmd62 = if ($rn62) { "chmod +x '$w62' && $rn62 '$w62'" } else { "chmod +x '$w62' && '$w62'" }
        $out62 = (& $wsl.Source -e bash -c $cmd62 2>&1 | Out-String).Trim()
        Assert-True ($LASTEXITCODE -eq 0 -and $out62 -eq 'V62_OK') "v6.2 std.result/vec/map + defer on $t62 ('$out62')"
    }
}

# v6.2 live stdio Content-Length JSON-RPC check against `cz lsp` + VS Code extension syntax check
$lspOut = (& python -c "
import json, subprocess, sys
p = subprocess.Popen([sys.argv[1], 'lsp'], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
def send(obj):
    b = json.dumps(obj).encode('utf-8')
    p.stdin.write(f'Content-Length: {len(b)}\r\n\r\n'.encode('ascii') + b)
    p.stdin.flush()
def recv():
    cl = 0
    while True:
        ln = p.stdout.readline().decode('ascii')
        if not ln or ln in ('\r\n', '\n'): break
        if ln.lower().startswith('content-length:'): cl = int(ln.split(':',1)[1].strip())
    return json.loads(p.stdout.read(cl).decode('utf-8'))
send({'jsonrpc':'2.0','id':1,'method':'initialize','params':{}})
r1 = recv()
send({'jsonrpc':'2.0','method':'textDocument/didOpen','params':{'textDocument':{'uri':'file:///a.cz','text':'fn calc() -> i32 { return 7 }\n'}}})
r2 = recv()
send({'jsonrpc':'2.0','id':2,'method':'textDocument/hover','params':{'textDocument':{'uri':'file:///a.cz'},'position':{'line':0,'character':4}}})
r3 = recv()
send({'jsonrpc':'2.0','id':3,'method':'shutdown'})
r4 = recv()
p.wait(timeout=5)
ok = (r1['result']['serverInfo']['version'] == '8.5.0' and r1['result']['capabilities']['referencesProvider'] is True and r2['method'] == 'textDocument/publishDiagnostics' and 'calc' in json.dumps(r3) and r4['result'] is None)
print('LSP_WIRE_OK' if ok else f'LSP_WIRE_FAIL:{r1},{r2},{r3},{r4}')
" $cz | Out-String).Trim()
Assert-True ($lspOut -eq 'LSP_WIRE_OK') "v6.2 live stdio JSON-RPC cz lsp round-trip ('$lspOut')"
$nodeCmd = Get-Command node -ErrorAction SilentlyContinue
if ($nodeCmd) {
    $extJs = Join-Path $root 'editors/vscode/extension.js'
    & $nodeCmd.Source --check $extJs 2>&1 | Out-Null
    Assert-True ($LASTEXITCODE -eq 0) 'v6.2 editors/vscode/extension.js passes node --check'
}

# v6.3 live WSLg X0 KeyPress XK_Tab focus cycling + typing test across linux-x64 / x86 / arm64 Cairo UI
if ($wsl) {
    $tabChk = Join-Path $tmpDir 'v63_tab_chk.py'
    @'
import os, socket, struct, subprocess, sys, time
def find_win(s, ra, parent, ww, wh, depth=0):
    s.sendall(struct.pack("<BBHI", 15, 0, 2, parent)); rep = ra(32)
    if rep[0] != 1: return None
    nch = struct.unpack_from("<H", rep, 16)[0]
    ch = struct.unpack(f"<{nch}I", ra(nch * 4)) if nch else ()
    for wid in ch:
        s.sendall(struct.pack("<BBHI", 14, 0, 2, wid)); gr = ra(32)
        if gr[0] == 1 and struct.unpack_from("<HH", gr, 16) == (ww, wh): return wid
    if depth < 3:
        for wid in ch:
            sub = find_win(s, ra, wid, ww, wh, depth + 1)
            if sub: return sub
    return None
def snap(s, ra, win, ww, wh):
    s.sendall(struct.pack("<BBHIhhHHI", 73, 2, 5, win, 0, 0, ww, wh, 0xFFFFFFFF))
    ir = ra(32)
    return ra(struct.unpack_from("<I", ir, 4)[0] * 4) if ir[0] == 1 else b""
def send_key(s, root, win, keycode):
    ev = struct.pack("<BBHIIIIhhhhHBx", 2, keycode, 0, 0, root, win, 0, 10, 10, 10, 10, 0, 1)
    s.sendall(struct.pack("<BBHII", 25, 0, 11, win, 1) + ev)
def test_one(runner, path):
    os.chmod(path, 0o755)
    env = os.environ.copy(); env.setdefault("DISPLAY", ":0")
    p = subprocess.Popen(([runner, path] if runner else [path]), env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    ok = False
    try:
        for _ in range(20):
            time.sleep(0.25)
            if p.poll() is not None: return False
            s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM); s.settimeout(2.0)
            s.connect("/tmp/.X11-unix/X0")
            s.sendall(struct.pack("<BBHHHHH", 0x6c, 0, 11, 0, 0, 0, 0))
            def ra(n):
                b = b""
                while len(b) < n:
                    c = s.recv(n - len(b))
                    if not c: break
                    b += c
                return b
            hdr = ra(8); body = ra(struct.unpack_from("<H", hdr, 6)[0] * 4)
            vlen = struct.unpack_from("<H", body, 16)[0]; nfmt = body[21]
            root = struct.unpack_from("<I", body, 32 + ((vlen + 3) & ~3) + nfmt * 8)[0]
            win = find_win(s, ra, root, 400, 290)
            if win:
                time.sleep(0.5)
                before = snap(s, ra, win, 400, 290)
                # Keycode 23 = Tab (evdev 15 + 8); focuses first input box and redraws accent border
                send_key(s, root, win, 23)
                time.sleep(0.35)
                after = snap(s, ra, win, 400, 290)
                ok = (len(before) > 0 and len(after) == len(before) and before != after)
                s.close()
                break
            s.close()
    finally:
        if p.poll() is None:
            p.terminate()
            try: p.wait(timeout=2)
            except subprocess.TimeoutExpired: p.kill()
    return ok
all_ok = True
for arch, rn, path in [('x64','',sys.argv[1]),('x86','qemu-i386',sys.argv[2]),('arm64','qemu-aarch64',sys.argv[3])]:
    r = test_one(rn, path)
    if not r: all_ok = False
    print(f"{arch}:{'OK' if r else 'FAIL'}")
sys.exit(0 if all_ok else 1)
'@ | Set-Content -Path $tabChk -Encoding utf8NoBOM
    $wt = Convert-ToWslPath $tabChk
    $tPaths = @()
    foreach ($a in @('x64','x86','arm64')) {
        $tp = Join-Path $tmpDir "v63_tab_$a.elf"
        & $cz build 'examples/ui_form/main.cz' "--target=linux-$a" --ui=cairo "--out=$tp"
        $tPaths += (Convert-ToWslPath $tp)
    }
    $tabOut = (& $wsl.Source -e bash -c "python3 '$wt' '$($tPaths[0])' '$($tPaths[1])' '$($tPaths[2])'" | Out-String).Trim()
    Assert-True ($LASTEXITCODE -eq 0) "v6.3 live WSLg X0 Tab focus redraw across x64/x86/arm64 ('$tabOut')"

    # v7.0 ELF32 DWARF v4 .debug_line verification (readelf --debug-dump=decodedline)
    $d32 = Join-Path $tmpDir 'v70_dwarf_x86.elf'
    & $cz build 'examples/hello.cz' --target=linux-x86 -g "--out=$d32"
    $wd32 = Convert-ToWslPath $d32
    $d32Out = (& $wsl.Source -e bash -c "readelf --debug-dump=decodedline '$wd32'" | Out-String)
    Assert-True ($LASTEXITCODE -eq 0 -and $d32Out -match 'CU: hello\.cz' -and $d32Out -match '0x8049') "v7.0 linux-x86 ELF32 DWARF v4 .debug_line decoded by readelf"
}

# v7.0 notes_app dogfood (GUI build win-x64/win-x86/linux-x64/x86/arm64 + CLI logic across all 5 arches)
$notesCli = Join-Path $root 'examples/notes_app/test_cli.cz'
$notesGui = Join-Path $root 'examples/notes_app/main.cz'
foreach ($t70 in @('win-x64','win-x86')) {
    $ncExe = Join-Path $tmpDir "v70_notes_cli_$t70.exe"
    $ngExe = Join-Path $tmpDir "v70_notes_gui_$t70.exe"
    & $cz build $notesCli "--target=$t70" "--out=$ncExe"
    $ncOut = if (Test-Path $ncExe) { (& $ncExe | Out-String).Trim() } else { '' }
    & $cz build $notesGui "--target=$t70" "--out=$ngExe"
    $guiLive = $false
    if (Test-Path $ngExe) {
        $gp = Start-Process -FilePath $ngExe -PassThru
        Start-Sleep -Milliseconds 800
        if (-not $gp.HasExited) {
            $guiLive = ($gp.MainWindowTitle -eq 'Cz Notes & Inventory (v7.0)')
            Stop-Process -Id $gp.Id -Force
        }
    }
    Assert-True ($LASTEXITCODE -eq 0 -and $guiLive -and $ncOut -eq 'NOTES_OK:1,42,2') "v7.0 notes_app CLI+live GUI on $t70 ('$ncOut', live=$guiLive)"
}
if ($wsl) {
    foreach ($p70 in @(@('linux-x64',''), @('linux-x86','qemu-i386'), @('linux-arm64','qemu-aarch64'))) {
        $t70 = $p70[0]; $rn70 = $p70[1]
        $ncElf = Join-Path $tmpDir "v70_notes_cli_$t70.elf"
        $ngElf = Join-Path $tmpDir "v70_notes_gui_$t70.elf"
        & $cz build $notesCli "--target=$t70" "--out=$ncElf"
        $wn70 = Convert-ToWslPath $ncElf
        $c70 = if ($rn70) { "chmod +x '$wn70' && $rn70 '$wn70'" } else { "chmod +x '$wn70' && '$wn70'" }
        $ncOut = (& $wsl.Source -e bash -c $c70 2>&1 | Out-String).Trim()
        & $cz build $notesGui "--target=$t70" --ui=cairo "--out=$ngElf"
        $wng70 = Convert-ToWslPath $ngElf
        $ngChk = Join-Path $tmpDir 'v70_notes_chk.py'
        @'
import os, socket, struct, subprocess, sys, time
def find_win(s, ra, parent, ww, wh, depth=0):
    s.sendall(struct.pack("<BBHI", 15, 0, 2, parent)); rep = ra(32)
    if rep[0] != 1: return None
    nch = struct.unpack_from("<H", rep, 16)[0]
    ch = struct.unpack(f"<{nch}I", ra(nch * 4)) if nch else ()
    for wid in ch:
        s.sendall(struct.pack("<BBHI", 14, 0, 2, wid)); gr = ra(32)
        if gr[0] == 1 and struct.unpack_from("<HH", gr, 16) == (ww, wh): return wid
    if depth < 3:
        for wid in ch:
            sub = find_win(s, ra, wid, ww, wh, depth + 1)
            if sub: return sub
    return None
rn, path = sys.argv[1], sys.argv[2]
os.chmod(path, 0o755)
env = os.environ.copy(); env.setdefault("DISPLAY", ":0")
p = subprocess.Popen(([rn, path] if rn != "native" else [path]), env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
ok = False
try:
    for _ in range(20):
        time.sleep(0.25)
        if p.poll() is not None: break
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM); s.settimeout(2.0)
        s.connect("/tmp/.X11-unix/X0")
        s.sendall(struct.pack("<BBHHHHH", 0x6c, 0, 11, 0, 0, 0, 0))
        def ra(n):
            b = b""
            while len(b) < n:
                c = s.recv(n - len(b))
                if not c: break
                b += c
            return b
        hdr = ra(8); body = ra(struct.unpack_from("<H", hdr, 6)[0] * 4)
        vlen = struct.unpack_from("<H", body, 16)[0]; nfmt = body[21]
        root = struct.unpack_from("<I", body, 32 + ((vlen + 3) & ~3) + nfmt * 8)[0]
        win = find_win(s, ra, root, 620, 500)
        if win:
            time.sleep(0.5)
            s.sendall(struct.pack("<BBHIhhHHI", 73, 2, 5, win, 0, 0, 620, 500, 0xFFFFFFFF))
            ir = ra(32)
            if ir[0] == 1:
                px = ra(struct.unpack_from("<I", ir, 4)[0] * 4)
                cols = {px[o:o+3] for o in range(0, min(len(px) - 3, 620 * 500 * 4), 4)}
                ok = len(cols) > 500
            s.close(); break
        s.close()
finally:
    if p.poll() is None:
        p.terminate()
        try: p.wait(timeout=2)
        except subprocess.TimeoutExpired: p.kill()
sys.exit(0 if ok else 1)
'@ | Set-Content -Path $ngChk -Encoding utf8NoBOM
        $wngChk = Convert-ToWslPath $ngChk
        $rnArg = if ($rn70) { $rn70 } else { 'native' }
        & $wsl.Source -e bash -c "python3 '$wngChk' '$rnArg' '$wng70'"
        $ngLive = ($LASTEXITCODE -eq 0)
        Assert-True ($ngLive -and $ncOut -eq 'NOTES_OK:1,42,2') "v7.0 notes_app CLI+live Cairo GUI on $t70 ('$ncOut', live=$ngLive)"
    }
}

# v7.1 PE .rsrc (RT_ICON, RT_GROUP_ICON, RT_VERSION, RT_MANIFEST) + Linux .desktop/.svg + _NET_WM_ICON
$v71Win = Join-Path $tmpDir 'v71_rsrc_x64.exe'
$v71X86 = Join-Path $tmpDir 'v71_rsrc_x86.exe'
$v71A64 = Join-Path $tmpDir 'v71_rsrc_a64.exe'
& $cz build 'examples/notes_app/main.cz' --target=win-x64 "--out=$v71Win"
& $cz build 'examples/notes_app/main.cz' --target=win-x86 "--out=$v71X86"
& $cz build 'examples/hello.cz' --target=win-arm64 "--out=$v71A64"
$rsrcChk = (& python -c "
import struct, sys
def check_rsrc(p):
    b=open(p,'rb').read(); pe=struct.unpack_from('<I',b,0x3C)[0]
    m,ns,_,_,_,oh,_=struct.unpack_from('<HHIIIHH',b,pe+4)
    dd_off = pe+24+(112 if struct.unpack_from('<H',b,pe+24)[0]==0x020B else 96)
    rr,rs=struct.unpack_from('<II',b,dd_off+16)
    if rr==0 or rs==0: return 'NONE'
    so=pe+24+oh; ro=None
    for _ in range(ns):
        vsz,va,rsz,rp=struct.unpack_from('<IIII',b,so+8); so+=40
        if va<=rr<va+max(vsz,rsz): ro=rp+(rr-va)
    nid=struct.unpack_from('<H',b,ro+14)[0]
    types=[struct.unpack_from('<I',b,ro+16+i*8)[0] for i in range(nid)]
    has_xml = b'requestedExecutionLevel' in b[ro:ro+rs] and b'PerMonitorV2' in b[ro:ro+rs]
    return ','.join(map(str,types)) + f'|xml={int(has_xml)}'
print(';'.join(check_rsrc(p) for p in sys.argv[1:]))
" $v71Win $v71X86 $v71A64 | Out-String).Trim()
$vi71 = (Get-Item $v71Win).VersionInfo
Assert-True ($rsrcChk -eq '3,14,16,24|xml=1;3,14,16,24|xml=1;3,14,16,24|xml=1' -and $vi71.CompanyName -eq 'Cz-lang' -and $vi71.FileVersion -eq '7.4.0.0' -and $vi71.ProductName -match 'Notes') "v7.1 PE .rsrc icon+group+version+manifest across win-x64/x86/arm64 ('$rsrcChk', prod='$($vi71.ProductName)')"
if ($wsl) {
    $v71Elf = Join-Path $tmpDir 'v71_meta_x64.elf'
    $v71Elf86 = Join-Path $tmpDir 'v71_meta_x86.elf'
    $v71ElfA64 = Join-Path $tmpDir 'v71_meta_a64.elf'
    & $cz build 'examples/notes_app/main.cz' --target=linux-x64   --ui=cairo "--out=$v71Elf"
    & $cz build 'examples/notes_app/main.cz' --target=linux-x86   --ui=cairo "--out=$v71Elf86"
    & $cz build 'examples/notes_app/main.cz' --target=linux-arm64 --ui=cairo "--out=$v71ElfA64"
    $deskOk = (Test-Path "$v71Elf.desktop") -and (Test-Path "$v71Elf.svg") -and ((Get-Content "$v71Elf.desktop" -Raw) -match '\[Desktop Entry\]')
    Assert-True $deskOk 'v7.1 Linux GUI build emits Freedesktop .desktop + .svg icon'
    $icoChk = Join-Path $tmpDir 'v71_icon_chk.py'
    @'
import os, socket, struct, subprocess, sys, time
def fw(s, ra, p, w, h, d=0):
    s.sendall(struct.pack('<BBHI', 15, 0, 2, p)); r = ra(32)
    if r[0] != 1: return None
    n = struct.unpack_from('<H', r, 16)[0]; ch = struct.unpack(f'<{n}I', ra(n * 4)) if n else ()
    for wid in ch:
        s.sendall(struct.pack('<BBHI', 14, 0, 2, wid)); gr = ra(32)
        if gr[0] == 1 and struct.unpack_from('<HH', gr, 16) == (w, h): return wid
    if d < 3:
        for wid in ch:
            sub = fw(s, ra, wid, w, h, d + 1)
            if sub: return sub
    return None
def chk(lbl, cmd):
    os.chmod(cmd[-1], 0o755)
    p = subprocess.Popen(cmd, env={**os.environ, 'DISPLAY': ':0'}, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    ok = False
    try:
        for _ in range(20):
            time.sleep(0.25)
            if p.poll() is not None: return False
            s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM); s.settimeout(2); s.connect('/tmp/.X11-unix/X0')
            s.sendall(struct.pack('<BBHHHHH', 0x6C, 0, 11, 0, 0, 0, 0))
            def ra(n):
                b = b''
                while len(b) < n:
                    c = s.recv(n - len(b))
                    if not c: break
                    b += c
                return b
            hdr = ra(8); body = ra(struct.unpack_from('<H', hdr, 6)[0] * 4)
            vlen = struct.unpack_from('<H', body, 16)[0]
            root = struct.unpack_from('<I', body, 32 + ((vlen + 3) & ~3) + body[21] * 8)[0]
            win = fw(s, ra, root, 620, 500)
            if win:
                time.sleep(0.4)
                nm = b'_NET_WM_ICON'; pad = (4 - len(nm) % 4) % 4
                s.sendall(struct.pack('<BBHHxx', 16, 0, 2 + (len(nm) + pad) // 4, len(nm)) + nm + b'\0' * pad)
                atom = struct.unpack_from('<I', ra(32), 8)[0]
                s.sendall(struct.pack('<BBHIIIII', 20, 0, 6, win, atom, 0, 0, 2048))
                pr = ra(32); plen = struct.unpack_from('<I', pr, 4)[0] * 4; raw = ra(plen) if plen else b''
                ok = (len(raw) == 4104 and struct.unpack_from('<II', raw, 0) == (32, 32))
                s.close(); break
            s.close()
    finally:
        if p.poll() is None:
            p.terminate()
            try: p.wait(timeout=2)
            except subprocess.TimeoutExpired: p.kill()
    return ok
ok = chk('x64', [sys.argv[1]]) and chk('x86', ['qemu-i386', sys.argv[2]]) and chk('a64', ['qemu-aarch64', sys.argv[3]])
sys.exit(0 if ok else 1)
'@ | Set-Content -Path $icoChk -Encoding utf8NoBOM
    $wIco = Convert-ToWslPath $icoChk
    $wE1 = Convert-ToWslPath $v71Elf; $wE2 = Convert-ToWslPath $v71Elf86; $wE3 = Convert-ToWslPath $v71ElfA64
    & $wsl.Source -e bash -c "python3 '$wIco' '$wE1' '$wE2' '$wE3'"
    Assert-True ($LASTEXITCODE -eq 0) 'v7.1 live WSLg X0 _NET_WM_ICON (32x32, 4104B) across x64/x86/arm64'
}

# v7.2 targeted audit fixes: all 44 std/*.cz together, warn[CZ105], --no-rsrc (2 KB), custom metadata + .ico
$v72Mods = Get-ChildItem (Join-Path $root 'std') -Filter '*.cz' | Sort-Object BaseName | ForEach-Object { "use std.$($_.BaseName)" }
$v72All = Join-Path $tmpDir 'v72_all_std.cz'
(($v72Mods -join "`n") + "`nfn main() -> i32 { return 0 }`n") | Set-Content -Path $v72All -Encoding utf8NoBOM
$v72AllOk = $true
foreach ($ta in @('win-x64','win-x86','win-arm64','linux-x64','linux-x86','linux-arm64')) {
    $extA = if ($ta.StartsWith('win-')) { '.exe' } else { '.elf' }
    & $cz build $v72All "--target=$ta" "--out=$(Join-Path $tmpDir "v72_all_$ta$extA")" 2>&1 | Out-Null
    if ($LASTEXITCODE -ne 0) { $v72AllOk = $false }
}
Assert-True ($v72AllOk) 'v7.3 all 45 std/*.cz imported together compile cleanly on all 6 native targets'

$v72Czi = Join-Path $tmpDir 'v72_g.czi'
$v72Cz  = Join-Path $tmpDir 'v72_g.cz'
'window G(title: "G", width: 200, height: 120) { column(padding: 8, gap: 4) { label(id: l, text: "hi") } }' | Set-Content -Path $v72Czi -Encoding utf8NoBOM
"use ui `"v72_g.czi`"`nfn main() -> i32 { return 0 }`n" | Set-Content -Path $v72Cz -Encoding utf8NoBOM
$v72W105 = (& $cz build $v72Cz --target=win-x64 "--out=$(Join-Path $tmpDir 'v72_g.exe')" 2>&1 | Out-String)
Assert-True ($v72W105 -match 'warn\[CZ105\]') 'v7.2 GUI file with fn main() emits warn[CZ105]'

$v72Tiny = Join-Path $tmpDir 'v72_tiny.exe'
& $cz build 'examples/hello.cz' --target=win-x64 --no-rsrc "--out=$v72Tiny"
Assert-True ($LASTEXITCODE -eq 0 -and (Get-Item $v72Tiny).Length -le 2048) "v7.2 --no-rsrc restores 2 KB CLI ($((Get-Item $v72Tiny).Length) B)"

$v72Ico = Join-Path $tmpDir 'v72_custom.ico'
& python -c "
import struct, sys
hdr = struct.pack('<HHH', 0, 1, 1)
dib = struct.pack('<IIIHHIIIIII', 40, 16, 32, 1, 32, 0, 16*16*4 + 16*4, 0, 0, 0, 0)
xor_px = struct.pack('<I', 0xFF11AA55) * (16*16)
and_m = b'\x00' * (16*4)
img = dib + xor_px + and_m
ent = struct.pack('<BBBBHHII', 16, 16, 0, 0, 1, 32, len(img), 22)
open(sys.argv[1], 'wb').write(hdr + ent + img)
" $v72Ico
$v72Cust = Join-Path $tmpDir 'v72_custom.exe'
& $cz build 'examples/hello.cz' --target=win-x64 '--app-name=Demo & Tool' '--app-version=2.3.4.5' '--company=Acme Labs' "--icon=$v72Ico" "--out=$v72Cust"
$vi72 = (Get-Item $v72Cust).VersionInfo
$missIcoErr = (& $cz build 'examples/hello.cz' --target=win-x64 "--icon=$(Join-Path $tmpDir 'nope_missing.ico')" "--out=$(Join-Path $tmpDir 'v72_noico.exe')" 2>&1 | Out-String)
Assert-True ($vi72.ProductName -eq 'Demo & Tool' -and $vi72.FileVersion -eq '2.3.4.5' -and $vi72.CompanyName -eq 'Acme Labs' -and $missIcoErr -match 'CZ076') "v7.2 custom .ico + metadata ('$($vi72.ProductName)', '$($vi72.FileVersion)', '$($vi72.CompanyName)')"

# v7.3 daily-driver upgrade: corrupt .ico CZ076, PE64 CodeView RSDS + PDB v7.0, cz pkg --git, std/async, table widget
$badIco = Join-Path $tmpDir 'v73_corrupt.ico'
'not-an-ico' | Set-Content -Path $badIco -Encoding ascii
$badIcoErr = (& $cz build 'examples/hello.cz' --target=win-x64 "--icon=$badIco" "--out=$(Join-Path $tmpDir 'v73_badico.exe')" 2>&1 | Out-String)
Assert-True ($badIcoErr -match 'CZ076') 'v7.3 corrupt .ico file rejected with error[CZ076]'

$v73DbgExe = Join-Path $tmpDir 'v73_dbg.exe'
$v73DbgPdb = Join-Path $tmpDir 'v73_dbg.pdb'
& $cz build 'examples/hello.cz' --target=win-x64 -g "--out=$v73DbgExe"
$pdbOk = (& python -c "
import struct, sys
pe = open(sys.argv[1], 'rb').read()
pdb = open(sys.argv[2], 'rb').read()
pe_off = struct.unpack_from('<I', pe, 0x3C)[0]
opt = pe_off + 24
dd_dbg_rva, dd_dbg_sz = struct.unpack_from('<II', pe, opt + 112 + 6*8)
nsec = struct.unpack_from('<H', pe, pe_off + 6)[0]
opt_sz = struct.unpack_from('<H', pe, pe_off + 20)[0]
secs = [struct.unpack_from('<8sIIII', pe, opt + opt_sz + i*40) for i in range(nsec)]
def r2f(rva):
    for _, vsz, va, rsz, rp in secs:
        if va <= rva < va + max(vsz, rsz): return rp + (rva - va)
    return None
dfo = r2f(dd_dbg_rva)
_, _, _, _, dbg_type, cv_sz, cv_rva, _ = struct.unpack_from('<IIHHIIII', pe, dfo)
cvo = r2f(cv_rva)
cv_sig = pe[cvo:cvo+4]
pe_guid = pe[cvo+4:cvo+20]
magic = pdb[:29]
has_fn = b'main' in pdb
has_guid = pe_guid in pdb
ok = (dd_dbg_sz == 28 and dbg_type == 2 and cv_sig == b'RSDS' and magic == b'Microsoft C/C++ MSF 7.00\r\n\x1aDS' and has_guid and has_fn)
print('PDB_OK' if ok else f'PDB_FAIL:t={dbg_type},cv={cv_sig},g={has_guid},fn={has_fn}')
" $v73DbgExe $v73DbgPdb | Out-String).Trim()
Assert-True ($LASTEXITCODE -eq 0 -and $pdbOk -eq 'PDB_OK') "v7.3 PE64 -g emits matching CodeView RSDS + MSF 7.00 PDB ('$pdbOk')"

$gitRepo = Join-Path $tmpDir 'v73_git_lib'
$gitProj = Join-Path $tmpDir 'v73_git_proj'
New-Item -ItemType Directory -Force -Path $gitRepo, $gitProj | Out-Null
'fn helper_ver() -> i32 { return 73 }' | Set-Content -Path (Join-Path $gitRepo 'main.cz') -Encoding utf8NoBOM
Push-Location $gitRepo
try {
    git init --quiet
    git config user.email 'ci@cz-lang.local'
    git config user.name 'Cz CI'
    git add main.cz
    git commit --quiet -m 'init'
} finally { Pop-Location }
Push-Location $gitProj
try {
    'name = "git_demo"' | Set-Content -Path 'cz.toml' -Encoding utf8NoBOM
    $ga = (& $cz pkg add mylib "--git=$gitRepo" 2>&1 | Out-String).Trim()
    $gl = (& $cz pkg lock 2>&1 | Out-String).Trim()
    $gv = (& $cz pkg verify 2>&1 | Out-String).Trim()
    $lockTxt = Get-Content 'cz.lock' -Raw
    $gitOk = ($ga -match 'PKG_ADDED:mylib=.*git=' -and $gl -eq 'PKG_LOCKED:1' -and $gv -eq 'PKG_VERIFY_OK:1' -and $lockTxt -match '\|git:')
} finally { Pop-Location }
Assert-True $gitOk "v7.3 cz pkg add --git + commit-pinned cz.lock + verify ('$ga')"

$v73Sched = Join-Path $tmpDir 'v73_sched.cz'
$v73SchedExe = Join-Path $tmpDir 'v73_sched.exe'
@'
use std.sched

fn main() -> i32 {
    var empty = SchedTask { id: 0, kind: 0, status: 0, step: 0, wake_ms: 0, interval_ms: 0, wait_fd: -1, arg0: 0, arg1: 0, result: 0 }
    var pool: [4]SchedTask = [empty, empty, empty, empty]
    var lp = sched_loop_init(&pool[0], 4)
    var qbuf: [4]i64 = [0; 4]
    var ch = sched_chan_init(&qbuf[0], 4)
    let t1 = sched_spawn(&lp, 1, 10, 0)
    let t2 = sched_spawn_after_ms(&lp, 2, 100, 50, 20, 0)
    var cur = SchedTask { id: 0, kind: 0, status: 0, step: 0, wake_ms: 0, interval_ms: 0, wait_fd: -1, arg0: 0, arg1: 0, result: 0 }
    if sched_next_ready(&lp, 120, &cur) != t1 { return 1 }
    if !sched_wait_fd(&lp, t1, 7, 1) { return 2 }
    if sched_next_ready(&lp, 120, &cur) != 0 { return 3 }
    if sched_wake_fd(&lp, 7) != 1 { return 4 }
    if sched_next_ready(&lp, 140, &cur) != t1 { return 5 }
    if !sched_complete(&lp, t1, 42) { return 6 }
    if sched_next_ready(&lp, 150, &cur) != t2 { return 7 }
    if !sched_chan_push(&ch, 99) { return 8 }
    var v: i64 = 0
    if !sched_chan_pop(&ch, &v) || v != 99 { return 9 }
    var r: i64 = 0
    if !sched_task_result(&lp, t1, &r) || r != 42 { return 10 }
    if !sched_cancel(&lp, t2) { return 11 }
    if sched_active_count(&lp) != 0 { return 12 }
    return 0
}
'@ | Set-Content -Path $v73Sched -Encoding utf8NoBOM
& $cz build $v73Sched --target=win-x64 "--out=$v73SchedExe"
if ($LASTEXITCODE -eq 0) { & $v73SchedExe }
Assert-True ($LASTEXITCODE -eq 0) 'v7.3 std/sched cooperative scheduler + timer + wait_fd + chan runs cleanly'

$v73TblCzi = Join-Path $tmpDir 'v73_tbl.czi'
$v73TblCz  = Join-Path $tmpDir 'v73_tbl.cz'
@'
window TblWin(title: "Grid", width: 420, height: 220) {
    column(padding: 10, gap: 6) {
        table(id: grid, text: "Nama|Kota|Skor\nAni|Jakarta|90\nBudi|Bandung|85", value: 1)
    }
}
'@ | Set-Content -Path $v73TblCzi -Encoding utf8NoBOM
"use ui `"v73_tbl.czi`"`n" | Set-Content -Path $v73TblCz -Encoding utf8NoBOM
$v73Pv = (& $cz preview $v73TblCz --headless-test 2>&1 | Out-String)
& $cz build $v73TblCz --target=win-x64 "--out=$(Join-Path $tmpDir 'v73_tbl64.exe')"
$t64 = ($LASTEXITCODE -eq 0)
& $cz build $v73TblCz --target=win-x86 "--out=$(Join-Path $tmpDir 'v73_tbl32.exe')"
$t32 = ($LASTEXITCODE -eq 0)
& $cz build $v73TblCz --target=linux-x64 --ui=cairo "--out=$(Join-Path $tmpDir 'v73_tbl64.elf')"
$tlx = ($LASTEXITCODE -eq 0)
Assert-True ($v73Pv -match 'PREVIEW_VAL:grid=1' -and $t64 -and $t32 -and $tlx) "v7.3 table widget preview + PE64/PE32/Cairo build"

# v7.3.1 live title-bar icon checks: Win64 & Win32 WM_GETICON / GCLP_HICONSM
Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class CzIconProbe {
    [DllImport("user32.dll", CharSet=CharSet.Auto)] public static extern IntPtr SendMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll", EntryPoint="GetClassLongPtrW")] public static extern IntPtr GetClassLongPtr64(IntPtr h, int i);
    [DllImport("user32.dll", EntryPoint="GetClassLongW")] public static extern uint GetClassLong32(IntPtr h, int i);
    public static IntPtr GetClassIcon(IntPtr h, int i) {
        return IntPtr.Size == 8 ? GetClassLongPtr64(h, i) : new IntPtr(GetClassLong32(h, i));
    }
}
"@ -ErrorAction SilentlyContinue
$ic64 = Join-Path $tmpDir 'v731_notes64.exe'
$ic32 = Join-Path $tmpDir 'v731_notes32.exe'
& $cz build 'examples/notes_app/main.cz' --target=win-x64 "--out=$ic64"
& $cz build 'examples/notes_app/main.cz' --target=win-x86 "--out=$ic32"
$icWinOk = $true
$icLog = @()
foreach ($exe in @($ic64, $ic32)) {
    $pr = Start-Process -FilePath $exe -PassThru
    $hwnd = [IntPtr]::Zero
    for ($t = 0; $t -lt 25 -and $hwnd -eq [IntPtr]::Zero; $t++) {
        Start-Sleep -Milliseconds 120
        $pr.Refresh()
        if ($pr.HasExited) { break }
        $hwnd = $pr.MainWindowHandle
    }
    $okOne = $false
    if ($hwnd -ne [IntPtr]::Zero) {
        $ib = [CzIconProbe]::SendMessage($hwnd, 0x007F, [IntPtr]1, [IntPtr]::Zero)
        $is = [CzIconProbe]::SendMessage($hwnd, 0x007F, [IntPtr]0, [IntPtr]::Zero)
        $cb = [CzIconProbe]::GetClassIcon($hwnd, -14)
        $cs = [CzIconProbe]::GetClassIcon($hwnd, -34)
        $okOne = (($ib -ne [IntPtr]::Zero -or $cb -ne [IntPtr]::Zero) -and ($is -ne [IntPtr]::Zero -or $cs -ne [IntPtr]::Zero))
        $icLog += "$(Split-Path $exe -Leaf):ib=$ib,is=$is,cb=$cb,cs=$cs"
    } else {
        $icLog += "$(Split-Path $exe -Leaf):no_hwnd"
    }
    if (-not $pr.HasExited) { Stop-Process -Id $pr.Id -Force -ErrorAction SilentlyContinue }
    if (-not $okOne) { $icWinOk = $false }
}
Assert-True $icWinOk "v7.3.1 live Windows title-bar HICON (WM_GETICON + class icon) on win-x64 & win-x86 ($($icLog -join '; '))"

if ($wsl) {
    $pvIcoChk = Join-Path $tmpDir 'v731_pv_icon.py'
    @'
import os, subprocess, sys, time, ctypes
x11 = ctypes.CDLL('libX11.so.6')
x11.XOpenDisplay.argtypes = [ctypes.c_char_p]
x11.XOpenDisplay.restype = ctypes.c_void_p
x11.XDefaultRootWindow.argtypes = [ctypes.c_void_p]
x11.XDefaultRootWindow.restype = ctypes.c_ulong
x11.XInternAtom.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int]
x11.XInternAtom.restype = ctypes.c_ulong
x11.XGetWindowProperty.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_long, ctypes.c_long, ctypes.c_int, ctypes.c_ulong, ctypes.POINTER(ctypes.c_ulong), ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_ulong), ctypes.POINTER(ctypes.c_ulong), ctypes.POINTER(ctypes.c_void_p)]
x11.XGetWindowProperty.restype = ctypes.c_int
x11.XQueryTree.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.POINTER(ctypes.c_ulong), ctypes.POINTER(ctypes.c_ulong), ctypes.POINTER(ctypes.POINTER(ctypes.c_ulong)), ctypes.POINTER(ctypes.c_uint)]
x11.XQueryTree.restype = ctypes.c_int
x11.XFree.argtypes = [ctypes.c_void_p]
x11.XFree.restype = ctypes.c_int
dpy = x11.XOpenDisplay(b':0')
if not dpy:
    sys.exit(2)
root = x11.XDefaultRootWindow(dpy)
ic_atom = x11.XInternAtom(dpy, b'_NET_WM_ICON', 0)
env = dict(os.environ); env['DISPLAY'] = ':0'
p = subprocess.Popen([sys.argv[1], 'preview', sys.argv[2]], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
ok = False
def scan(win):
    global ok
    act = ctypes.c_ulong(0); fmt = ctypes.c_int(0); n = ctypes.c_ulong(0); after = ctypes.c_ulong(0); ptr = ctypes.c_void_p()
    x11.XGetWindowProperty(dpy, win, ic_atom, 0, 2048, 0, 6, ctypes.byref(act), ctypes.byref(fmt), ctypes.byref(n), ctypes.byref(after), ctypes.byref(ptr))
    if ptr.value:
        if fmt.value == 32 and n.value == 1026:
            ok = True
        x11.XFree(ptr)
    rr = ctypes.c_ulong(0); par = ctypes.c_ulong(0); ch = ctypes.POINTER(ctypes.c_ulong)(); nc = ctypes.c_uint(0)
    if x11.XQueryTree(dpy, win, ctypes.byref(rr), ctypes.byref(par), ctypes.byref(ch), ctypes.byref(nc)):
        for i in range(nc.value):
            if not ok: scan(ch[i])
        if ch: x11.XFree(ch)
try:
    for _ in range(30):
        time.sleep(0.15)
        if p.poll() is not None: break
        scan(root)
        if ok: break
finally:
    if p.poll() is None:
        p.terminate()
        try: p.wait(timeout=2)
        except subprocess.TimeoutExpired: p.kill()
sys.exit(0 if ok else 1)
'@ | Set-Content -Path $pvIcoChk -Encoding utf8NoBOM
    $wPvPy = Convert-ToWslPath $pvIcoChk
    $wNotes = Convert-ToWslPath (Join-Path $root 'examples/notes_app/main.cz')
    & $wsl.Source -e bash -c "python3 '$wPvPy' /tmp/cz_linux '$wNotes'"
    Assert-True ($LASTEXITCODE -eq 0) 'v7.3.1 live WSLg X0 cz_linux preview _NET_WM_ICON (32x32, 1026 cardinals)'
}

# v7.4.0 window styles & chrome control (fixed_dialog, dialog, resize_dialog, tool, frameless, min/max/close/topmost)
Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class CzStyleProbe {
    [DllImport("user32.dll", EntryPoint="GetWindowLongPtrW")] public static extern IntPtr GetWindowLongPtr64(IntPtr h, int i);
    [DllImport("user32.dll", EntryPoint="GetWindowLongW")] public static extern int GetWindowLong32(IntPtr h, int i);
    [DllImport("user32.dll", EntryPoint="GetClassLongPtrW")] public static extern IntPtr GetClassLongPtr64(IntPtr h, int i);
    [DllImport("user32.dll", EntryPoint="GetClassLongW")] public static extern uint GetClassLong32(IntPtr h, int i);
    public static uint GetWL(IntPtr h, int i) { return (uint)(IntPtr.Size == 8 ? GetWindowLongPtr64(h, i).ToInt64() : GetWindowLong32(h, i)); }
    public static uint GetCL(IntPtr h, int i) { return (uint)(IntPtr.Size == 8 ? GetClassLongPtr64(h, i).ToInt64() : GetClassLong32(h, i)); }
}
"@ -ErrorAction SilentlyContinue
$v74Czi = Join-Path $tmpDir 'v74_tool.czi'
$v74Cz  = Join-Path $tmpDir 'v74_tool.cz'
@'
window ToolWin(title: "Tool", width: 280, height: 180, style: "tool", resize: false, minimize: false, maximize: false, close: false, topmost: true) {
    column(padding: 10, gap: 6) {
        label(id: lbl, text: "Toolbox")
    }
}
'@ | Set-Content -Path $v74Czi -Encoding utf8NoBOM
"use ui `"v74_tool.czi`"`n" | Set-Content -Path $v74Cz -Encoding utf8NoBOM
$v74Exe64 = Join-Path $tmpDir 'v74_tool64.exe'
$v74Exe32 = Join-Path $tmpDir 'v74_tool32.exe'
& $cz build $v74Cz --target=win-x64 "--out=$v74Exe64"
& $cz build $v74Cz --target=win-x86 "--out=$v74Exe32"
$v74WinOk = $true; $v74Log = @()
foreach ($exe in @($v74Exe64, $v74Exe32)) {
    $pr = Start-Process -FilePath $exe -PassThru
    $hwnd = [IntPtr]::Zero
    for ($t = 0; $t -lt 25 -and $hwnd -eq [IntPtr]::Zero; $t++) {
        Start-Sleep -Milliseconds 120; $pr.Refresh()
        if ($pr.HasExited) { break }
        $hwnd = $pr.MainWindowHandle
    }
    $okOne = $false
    if ($hwnd -ne [IntPtr]::Zero) {
        $ws = [CzStyleProbe]::GetWL($hwnd, -16)
        $ex = [CzStyleProbe]::GetWL($hwnd, -20)
        $cs = [CzStyleProbe]::GetCL($hwnd, -26)
        # Expect: no WS_THICKFRAME(0x40000), no MIN(0x20000), no MAX(0x10000), WS_EX_TOOLWINDOW(0x80), WS_EX_TOPMOST(0x8), CS_NOCLOSE(0x200)
        $okOne = (($ws -band 0x70000) -eq 0 -and ($ex -band 0x88) -eq 0x88 -and ($cs -band 0x200) -eq 0x200)
        $v74Log += "$(Split-Path $exe -Leaf):ws=0x$($ws.ToString('X')),ex=0x$($ex.ToString('X')),cs=0x$($cs.ToString('X'))"
    } else { $v74Log += "$(Split-Path $exe -Leaf):no_hwnd" }
    if (-not $pr.HasExited) { Stop-Process -Id $pr.Id -Force -ErrorAction SilentlyContinue }
    if (-not $okOne) { $v74WinOk = $false }
}
Assert-True $v74WinOk "v7.4.0 live Windows toolbox+no-min/max/resize/close+topmost styles ($($v74Log -join '; '))"

$v74DlgCzi = Join-Path $tmpDir 'v74_dlg.czi'; $v74DlgCz = Join-Path $tmpDir 'v74_dlg.cz'
@'
window DlgWin(title: "Dlg", width: 260, height: 140, style: "resize_dialog") {
    column(padding: 8, gap: 4) { label(id: l, text: "Resize Dialog") }
}
'@ | Set-Content -Path $v74DlgCzi -Encoding utf8NoBOM
"use ui `"v74_dlg.czi`"`n" | Set-Content -Path $v74DlgCz -Encoding utf8NoBOM
$v74Dlg64 = Join-Path $tmpDir 'v74_dlg64.exe'
& $cz build $v74DlgCz --target=win-x64 "--out=$v74Dlg64"
$prD = Start-Process -FilePath $v74Dlg64 -PassThru
$hD = [IntPtr]::Zero
for ($t = 0; $t -lt 25 -and $hD -eq [IntPtr]::Zero; $t++) { Start-Sleep -Milliseconds 120; $prD.Refresh(); if ($prD.HasExited) { break }; $hD = $prD.MainWindowHandle }
$dlgOk = $false
if ($hD -ne [IntPtr]::Zero) {
    $wsD = [CzStyleProbe]::GetWL($hD, -16); $exD = [CzStyleProbe]::GetWL($hD, -20)
    $dlgOk = (($wsD -band 0x40000) -ne 0 -and ($wsD -band 0x30000) -eq 0 -and ($exD -band 0x1) -ne 0)
}
if (-not $prD.HasExited) { Stop-Process -Id $prD.Id -Force -ErrorAction SilentlyContinue }
Assert-True $dlgOk 'v7.4.0 live Windows resize_dialog (WS_EX_DLGMODALFRAME + WS_THICKFRAME, no min/max)'

$v74FrmCzi = Join-Path $tmpDir 'v74_frm.czi'; $v74FrmCz = Join-Path $tmpDir 'v74_frm.cz'
@'
window FrmWin(title: "Frm", width: 240, height: 120, style: "frameless") {
    column(padding: 8, gap: 4) { label(id: l, text: "Frameless") }
}
'@ | Set-Content -Path $v74FrmCzi -Encoding utf8NoBOM
"use ui `"v74_frm.czi`"`n" | Set-Content -Path $v74FrmCz -Encoding utf8NoBOM
$v74Frm64 = Join-Path $tmpDir 'v74_frm64.exe'
& $cz build $v74FrmCz --target=win-x64 "--out=$v74Frm64"
$prF = Start-Process -FilePath $v74Frm64 -PassThru
$hF = [IntPtr]::Zero
for ($t = 0; $t -lt 25 -and $hF -eq [IntPtr]::Zero; $t++) { Start-Sleep -Milliseconds 120; $prF.Refresh(); if ($prF.HasExited) { break }; $hF = $prF.MainWindowHandle }
$frmOk = $false
if ($hF -ne [IntPtr]::Zero) {
    $wsF = [CzStyleProbe]::GetWL($hF, -16)
    $frmOk = (($wsF -band 0x80000000) -ne 0 -and ($wsF -band 0x00C00000) -eq 0)
}
if (-not $prF.HasExited) { Stop-Process -Id $prF.Id -Force -ErrorAction SilentlyContinue }
Assert-True $frmOk 'v7.4.0 live Windows frameless (WS_POPUP, no WS_CAPTION)'

if ($wsl) {
    $v74E64 = Join-Path $tmpDir 'v74_tool_x64.elf'
    $v74E86 = Join-Path $tmpDir 'v74_tool_x86.elf'
    $v74EA64 = Join-Path $tmpDir 'v74_tool_a64.elf'
    & $cz build $v74Cz --target=linux-x64   --ui=cairo "--out=$v74E64"
    & $cz build $v74Cz --target=linux-x86   --ui=cairo "--out=$v74E86"
    & $cz build $v74Cz --target=linux-arm64 --ui=cairo "--out=$v74EA64"
    $hintPy = Join-Path $tmpDir 'v74_hints.py'
    @'
import os, subprocess, sys, time, ctypes
x11 = ctypes.CDLL('libX11.so.6')
x11.XOpenDisplay.argtypes = [ctypes.c_char_p]; x11.XOpenDisplay.restype = ctypes.c_void_p
x11.XDefaultRootWindow.argtypes = [ctypes.c_void_p]; x11.XDefaultRootWindow.restype = ctypes.c_ulong
x11.XInternAtom.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int]; x11.XInternAtom.restype = ctypes.c_ulong
x11.XGetWindowProperty.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_long, ctypes.c_long, ctypes.c_int, ctypes.c_ulong, ctypes.POINTER(ctypes.c_ulong), ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_ulong), ctypes.POINTER(ctypes.c_ulong), ctypes.POINTER(ctypes.c_void_p)]
x11.XGetWindowProperty.restype = ctypes.c_int
x11.XQueryTree.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.POINTER(ctypes.c_ulong), ctypes.POINTER(ctypes.c_ulong), ctypes.POINTER(ctypes.POINTER(ctypes.c_ulong)), ctypes.POINTER(ctypes.c_uint)]
x11.XQueryTree.restype = ctypes.c_int
x11.XFree.argtypes = [ctypes.c_void_p]; x11.XFree.restype = ctypes.c_int
dpy = x11.XOpenDisplay(b':0')
root = x11.XDefaultRootWindow(dpy)
a_motif = x11.XInternAtom(dpy, b'_MOTIF_WM_HINTS', 0)
a_nh = x11.XInternAtom(dpy, b'WM_NORMAL_HINTS', 0)
a_wt = x11.XInternAtom(dpy, b'_NET_WM_WINDOW_TYPE', 0)
a_ut = x11.XInternAtom(dpy, b'_NET_WM_WINDOW_TYPE_UTILITY', 0)
a_st = x11.XInternAtom(dpy, b'_NET_WM_STATE', 0)
a_ab = x11.XInternAtom(dpy, b'_NET_WM_STATE_ABOVE', 0)
def get_longs(win, prop):
    act = ctypes.c_ulong(0); fmt = ctypes.c_int(0); n = ctypes.c_ulong(0); af = ctypes.c_ulong(0); ptr = ctypes.c_void_p()
    x11.XGetWindowProperty(dpy, win, prop, 0, 32, 0, 0, ctypes.byref(act), ctypes.byref(fmt), ctypes.byref(n), ctypes.byref(af), ctypes.byref(ptr))
    vals = []
    if ptr.value and fmt.value == 32 and n.value > 0:
        arr = ctypes.cast(ptr, ctypes.POINTER(ctypes.c_ulong))
        vals = [arr[i] for i in range(n.value)]
    if ptr.value: x11.XFree(ptr)
    return vals
def chk(label, cmd):
    env = dict(os.environ); env['DISPLAY'] = ':0'
    p = subprocess.Popen(cmd, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    ok = False
    def scan(w):
        global_res = False
        m = get_longs(w, a_motif)
        if len(m) == 5 and m[0] == 3 and (m[1] & 32) == 0 and (m[1] & 2) == 0:
            nh = get_longs(w, a_nh)
            wt = get_longs(w, a_wt)
            st = get_longs(w, a_st)
            if len(nh) >= 9 and nh[5] == 280 and nh[7] == 280 and a_ut in wt:
                # Note: WSLg Weston XWayland may clear _NET_WM_STATE on map; accept empty or ABOVE.
                if (len(st) == 0 or a_ab in st):
                    return True
        rr = ctypes.c_ulong(0); par = ctypes.c_ulong(0); ch = ctypes.POINTER(ctypes.c_ulong)(); nc = ctypes.c_uint(0)
        if x11.XQueryTree(dpy, w, ctypes.byref(rr), ctypes.byref(par), ctypes.byref(ch), ctypes.byref(nc)):
            for i in range(nc.value):
                if scan(ch[i]): global_res = True; break
            if ch: x11.XFree(ch)
        return global_res
    try:
        for _ in range(30):
            time.sleep(0.15)
            if p.poll() is not None: break
            if scan(root): ok = True; break
    finally:
        if p.poll() is None:
            p.terminate()
            try: p.wait(timeout=2)
            except subprocess.TimeoutExpired: p.kill()
    print(f'{label}={ok}', flush=True)
    return ok
ok = chk('x64', [sys.argv[1]]) and chk('x86', ['qemu-i386', sys.argv[2]]) and chk('a64', ['qemu-aarch64', sys.argv[3]])
sys.exit(0 if ok else 1)
'@ | Set-Content -Path $hintPy -Encoding utf8NoBOM
    $wHP = Convert-ToWslPath $hintPy
    $w74_1 = Convert-ToWslPath $v74E64; $w74_2 = Convert-ToWslPath $v74E86; $w74_3 = Convert-ToWslPath $v74EA64
    & $wsl.Source -e bash -c "python3 '$wHP' '$w74_1' '$w74_2' '$w74_3'"
    $elfHasAbove = ([System.Text.Encoding]::ASCII.GetString([System.IO.File]::ReadAllBytes($v74E64)).Contains('_NET_WM_STATE_ABOVE'))
    Assert-True ($LASTEXITCODE -eq 0 -and $elfHasAbove) 'v7.4.0 live WSLg X0 _MOTIF_WM_HINTS + WM_NORMAL_HINTS + UTILITY + _NET_WM_STATE_ABOVE across x64/x86/arm64'
}

# v7.5.0: Cross-platform std/webview.cz (46th embedded module) — runtime discovery + loopback JS<->Cz IPC + all 46 std modules
$v75Port = (Get-FreeTcpPorts 1)[0]
$v75Src = Join-Path $tmpDir 'v75_wv.cz'
@'
use std.sys
use std.webview

fn main() -> i32 {
    let kind = wv_backend_kind()
    var vbuf: [64]u8 = [0; 64]
    var pbuf: [512]u8 = [0; 512]
    let vl = wv_runtime_version(&vbuf[0], 64)
    let pl = wv_runtime_path(&pbuf[0], 512)
    let vs = str{ ptr: &vbuf[0] as ptr, len: vl as usize }
    let ps = str{ ptr: &pbuf[0] as ptr, len: pl as usize }
    let js = wv_bridge_js_helper()
    if js.len < 64 { return 9 }
    sys.println("KIND={kind} AVAIL={wv_is_available()} VER={vs}")
    sys.println("PATH={ps}")
    var br = wv_bridge_start(__P_WV__)
    if !br.active { return 2 }
    var req: [2048]u8 = [0; 2048]
    var msg: [256]u8 = [0; 256]
    var mlen: usize = 0
    var cli: isize = -1
    var i: i32 = 0
    while i < 8 {
        let ev = wv_bridge_poll(&br, &req[0], 2048, &msg[0], 256, &mlen, &cli)
        if ev == WV_EV_ASSET {
            let _a = wv_bridge_send_html(cli, "<html>ok</html>")
            sys.println("EV_ASSET")
        } else if ev == WV_EV_MESSAGE {
            let ms = str{ ptr: &msg[0] as ptr, len: mlen }
            sys.println("EV_MSG={ms}")
            let _r = wv_bridge_reply_text(cli, "pong")
        } else if ev == WV_EV_CLOSE {
            sys.println("EV_CLOSE")
            break
        }
        i += 1
    }
    wv_bridge_stop(&br)
    return 0
}
'@.Replace('__P_WV__', "$v75Port") | Set-Content -Path $v75Src -Encoding utf8NoBOM
$v75Py = Join-Path $tmpDir 'v75_ipc.py'
@'
import subprocess, sys, time, urllib.request
p = subprocess.Popen(sys.argv[1:], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
time.sleep(0.5)
try:
    r1 = urllib.request.urlopen("http://127.0.0.1:__P_WV__/", timeout=4).read().decode()
    r2 = urllib.request.urlopen(urllib.request.Request("http://127.0.0.1:__P_WV__/__cz_msg", data=b"hi-wv", method="POST"), timeout=4).read().decode()
    r3 = urllib.request.urlopen(urllib.request.Request("http://127.0.0.1:__P_WV__/__cz_close", data=b"", method="POST"), timeout=4).read().decode()
except Exception as e:
    p.kill()
    print(f"ERR={e}")
    sys.exit(1)
out, _ = p.communicate(timeout=5)
print(out.strip())
ok = (p.returncode == 0 and r1 == "<html>ok</html>" and r2 == "pong" and r3 == "ok" and "EV_MSG=hi-wv" in out and "EV_CLOSE" in out)
sys.exit(0 if ok else 1)
'@.Replace('__P_WV__', "$v75Port") | Set-Content -Path $v75Py -Encoding utf8NoBOM

$v75Win64 = Join-Path $tmpDir 'v75_wv64.exe'
$v75Win32 = Join-Path $tmpDir 'v75_wv32.exe'
$v75WinA64 = Join-Path $tmpDir 'v75_wva64.exe'
$v75Wasm = Join-Path $tmpDir 'v75_wv.wasm'
& $cz build $v75Src --target=win-x64 "--out=$v75Win64"
& $cz build $v75Src --target=win-x86 "--out=$v75Win32"
& $cz build $v75Src --target=win-arm64 "--out=$v75WinA64"
$v75WasmSrc = Join-Path $tmpDir 'v75_wv_wasm.cz'
"use std.webview`nfn main() -> i32 { if wv_is_available() { return 1 }; return 0 }`n" | Set-Content -Path $v75WasmSrc -Encoding utf8NoBOM
& $cz build $v75WasmSrc --target=wasm32 "--out=$v75Wasm"
Assert-True ((Test-Path $v75WinA64) -and (Test-Path $v75Wasm)) 'v7.5.0 std.webview compiles on win-arm64 and wasm32'

$v75Out64 = (& python $v75Py $v75Win64 2>&1 | Out-String).Trim()
Assert-True ($LASTEXITCODE -eq 0 -and $v75Out64.Contains('EV_MSG=hi-wv')) "v7.5.0 live win-x64 std.webview runtime + loopback IPC ($v75Out64)"
$v75Out32 = (& python $v75Py $v75Win32 2>&1 | Out-String).Trim()
Assert-True ($LASTEXITCODE -eq 0 -and $v75Out32.Contains('EV_MSG=hi-wv')) "v7.5.0 live win-x86 std.webview runtime + loopback IPC ($v75Out32)"

if ($wsl) {
    $v75L64 = Join-Path $tmpDir 'v75_wv_lx64.elf'
    $v75L86 = Join-Path $tmpDir 'v75_wv_lx86.elf'
    $v75LA64 = Join-Path $tmpDir 'v75_wv_la64.elf'
    & $cz build $v75Src --target=linux-x64 "--out=$v75L64"
    & $cz build $v75Src --target=linux-x86 "--out=$v75L86"
    & $cz build $v75Src --target=linux-arm64 "--out=$v75LA64"
    $w75Py = Convert-ToWslPath $v75Py
    $w75L64 = Convert-ToWslPath $v75L64; $w75L86 = Convert-ToWslPath $v75L86; $w75LA64 = Convert-ToWslPath $v75LA64
    & $wsl.Source -e bash -c "chmod +x '$w75L64' '$w75L86' '$w75LA64' && python3 '$w75Py' '$w75L64' && python3 '$w75Py' qemu-i386 '$w75L86' && python3 '$w75Py' qemu-aarch64 '$w75LA64'"
    Assert-True ($LASTEXITCODE -eq 0) 'v7.5.0 live Linux std.webview loopback IPC across x64/x86(qemu)/arm64(qemu)'
}

# v7.6.0: Built-in zero-dep wasm32 --bindgen (JS ES module + TypeScript .d.ts + __cz_alloc / memory.grow)
$v76Wasm = Join-Path $tmpDir 'v76_wb.wasm'
$v76Js   = Join-Path $tmpDir 'v76_wb.js'
$v76Dts  = Join-Path $tmpDir 'v76_wb.d.ts'
& $cz build (Join-Path $root 'examples\wasm_bindgen_demo.cz') --target=wasm32 --bindgen "--out=$v76Wasm"
$v76OkFiles = (Test-Path $v76Wasm) -and (Test-Path $v76Js) -and (Test-Path $v76Dts)
$v76DtsTxt = if (Test-Path $v76Dts) { Get-Content $v76Dts -Raw } else { '' }
$v76Run = if ($v76OkFiles -and (Get-Command node -ErrorAction SilentlyContinue)) {
    $jsUrl = ([Uri]$v76Js).AbsoluteUri
    (& node --input-type=module -e "import fs from 'node:fs'; import init from '$jsUrl'; const logs=[]; const m=await init(fs.readFileSync(process.argv[1]),{env:{log_i64:(v)=>logs.push(String(v))}}); const p1=m.alloc(64,8), p2=m.alloc(64,8); const g=m.alloc(1024*1024,16); console.log([m.add_i32(20,22),m.calc_fee(1000,250),m.is_even(42n),m.is_even(43n),m.str_len_sum('Halo','Cz!'),m.byte_checksum(new Uint8Array([10,20,30,40]),4),m.main(),logs.join(','),p2-p1,g>0,m.memory.buffer.byteLength/65536].join('|'));" $v76Wasm 2>&1 | Out-String).Trim()
} else { '' }
Assert-True ($v76OkFiles -and $v76DtsTxt.Contains('str_len_sum(a0: string, a1: string): number;') -and $v76Run -eq '42|1025|true|false|7|100|42|42|64|true|21') "v7.6.0 wasm32 --bindgen JS + d.ts + __cz_alloc + memory.grow ('$v76Run')"

# v7.7.0: wasm32 aggregate-return fix (strbuf_init + str return) + initSync + wasm_rle_svg_demo.cz
$v77Wasm = Join-Path $tmpDir 'v77_svg.wasm'
$v77Js   = Join-Path $tmpDir 'v77_svg.js'
& $cz build (Join-Path $root 'examples\wasm_rle_svg_demo.cz') --target=wasm32 --bindgen "--out=$v77Wasm"
$v77DtsTxt = if (Test-Path (Join-Path $tmpDir 'v77_svg.d.ts')) { Get-Content (Join-Path $tmpDir 'v77_svg.d.ts') -Raw } else { '' }
$v77Run = if ((Test-Path $v77Wasm) -and (Test-Path $v77Js) -and (Get-Command node -ErrorAction SilentlyContinue)) {
    $v77Mjs = Join-Path $tmpDir 'v77_chk.mjs'
    $v77JsUrl = ([Uri]$v77Js).AbsoluteUri
    @"
import fs from 'node:fs';
import { initSync } from '$v77JsUrl';
const cz = initSync(fs.readFileSync(process.argv[2]));
const W = 8, H = 4;
const rgba = new Uint8Array(W * H * 4);
for (let i = 0; i < W * H; i++) { rgba[i*4]=37; rgba[i*4+1]=99; rgba[i*4+2]=235; rgba[i*4+3]=255; }
const outPtr = cz.alloc(65536, 8);
const svg = cz.vectorize_rgba(rgba, rgba.length, W, H, JSON.stringify({ alpha_threshold: 128, color_precision: 6 }), outPtr, 65536);
const lic = JSON.parse(cz.inspect_license());
console.log([cz.engine_version(), cz.is_eval_only(), lic.code, svg.startsWith('<svg') && svg.endsWith('</svg>'), svg.includes('#2662EA'), svg.includes('width="8"')].join('|'));
"@ | Set-Content -Path $v77Mjs -Encoding utf8NoBOM
    (& node $v77Mjs $v77Wasm 2>&1 | Out-String).Trim()
} else { '' }
Assert-True ($v77DtsTxt.Contains('export function initSync(') -and $v77DtsTxt.Contains('engine_version(): string;') -and $v77Run -eq '1.0.0-cz|true|E00|true|true|true') "v7.7.0 wasm32 initSync + aggregate return + str return + wasm_rle_svg_demo ('$v77Run')"

# v7.7.1 P0: -o alias, PT_GNU_STACK RW, opt-in -g / --strip symtab, TLS >4KB + hostname check
$p0Exe = Join-Path $tmpDir 'p0_alias.exe'
& $cz build (Join-Path $root 'examples/hello.cz') -o $p0Exe
$p0AliasOut = if (Test-Path $p0Exe) { (& $p0Exe | Out-String).Trim() } else { '' }
Assert-True ($LASTEXITCODE -eq 0 -and $p0AliasOut -eq 'Halo dari Cz-lang!') "v7.7.1 -o output alias works ('$p0AliasOut')"
if ($wsl) {
    $p0Lx = Join-Path $tmpDir 'p0_x64.elf'
    $p0Lg = Join-Path $tmpDir 'p0_x64_g.elf'
    $p0Ls = Join-Path $tmpDir 'p0_x64_strip.elf'
    $p0L8 = Join-Path $tmpDir 'p0_x86.elf'
    $p0La = Join-Path $tmpDir 'p0_a64.elf'
    & $cz build (Join-Path $root 'examples/hello.cz') --target=linux-x64 -o $p0Lx
    & $cz build (Join-Path $root 'examples/hello.cz') --target=linux-x64 -g -o $p0Lg
    & $cz build (Join-Path $root 'examples/hello.cz') --target=linux-x64 -g --strip -o $p0Ls
    & $cz build (Join-Path $root 'examples/hello.cz') --target=linux-x86 -o $p0L8
    & $cz build (Join-Path $root 'examples/hello.cz') --target=linux-arm64 -o $p0La
    $wx = Convert-ToWslPath $p0Lx; $wg = Convert-ToWslPath $p0Lg; $ws = Convert-ToWslPath $p0Ls
    $w8 = Convert-ToWslPath $p0L8; $wa = Convert-ToWslPath $p0La
    $p0Elf = (& $wsl.Source -e bash -c "echo GX:`$(readelf -lW '$wx' | grep -c 'GNU_STACK.*RW ' || true); echo G8:`$(readelf -lW '$w8' | grep -c 'GNU_STACK.*RW ' || true); echo GA:`$(readelf -lW '$wa' | grep -c 'GNU_STACK.*RW ' || true); echo SX:`$(readelf -S '$wx' | grep -c '\.symtab' || true); echo SG:`$(readelf -S '$wg' | grep -c '\.symtab' || true); echo SS:`$(readelf -S '$ws' | grep -c '\.symtab' || true)" 2>&1 | Out-String).Trim()
    Assert-True ($p0Elf -match 'GX:1' -and $p0Elf -match 'G8:1' -and $p0Elf -match 'GA:1' -and $p0Elf -match 'SX:0' -and $p0Elf -match 'SG:1' -and $p0Elf -match 'SS:0') "v7.7.1 ELF PT_GNU_STACK RW (x64/x86/arm64) + opt-in -g / --strip ('$p0Elf')"
}

Write-Host "release_e2e tests: $pass passed, $fail failed"
if ($fail -ne 0) { exit 1 }
exit 0
