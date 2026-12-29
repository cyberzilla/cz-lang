$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$cz = Join-Path $root 'build/cz.exe'
$tmpDir = Join-Path $root 'build/e2e'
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

# 1. Win64 Regalloc stress test: >5 live vars (spilling), calls inside loop, address-taken exclusion
$raSrc = Join-Path $tmpDir 'regalloc_stress.cz'
@'
fn helper(x: i64) -> i64 {
    return x * 2 + 1
}

fn bump(p: *i64) -> void {
    *p += 10
}

fn compute(n: i64) -> i64 {
    var v1: i64 = 1
    var v2: i64 = 2
    var v3: i64 = 3
    var v4: i64 = 4
    var v5: i64 = 5
    var v6: i64 = 6
    var v7: i64 = 7
    var addr_var: i64 = 0
    bump(&addr_var)

    var i: i64 = 0
    while i < n {
        let h = helper(i)
        v1 += h
        v2 += v1 % 7
        v3 += v2 % 5
        v4 += v3 % 3
        v5 += i
        v6 += 2
        v7 += 3
        addr_var += 1
        i += 1
    }
    return v1 + v2 + v3 + v4 + v5 + v6 + v7 + addr_var
}

fn main() -> i32 {
    let r = compute(10)
    if r <= 100 { return 1 }
    return (r % 250) as i32
}
'@ | Set-Content -Path $raSrc -Encoding utf8NoBOM

$asmO0 = (& $cz emit-asm $raSrc --opt=0 | Out-String)
$asmO1 = (& $cz emit-asm $raSrc --opt=1 | Out-String)
$memO0 = ([regex]::Matches($asmO0, '\[rbp - \d+\]')).Count
$memO1 = ([regex]::Matches($asmO1, '\[rbp - \d+\]')).Count
Assert-True ($asmO1 -match 'push rbx' -and $asmO1 -match 'pop rbx') 'win-x64 regalloc allocates callee-saved rbx/r12-r15'
Assert-True ($memO1 -lt $memO0) "win-x64 regalloc reduces stack traffic ($memO0 -> $memO1 [rbp-N] refs)"
Write-Host "[e2e] win-x64 regalloc stack refs: opt=0 ($memO0) -> opt=1 ($memO1)"

$exeO0 = Join-Path $tmpDir 'regalloc_o0.exe'
$exeO1 = Join-Path $tmpDir 'regalloc_o1.exe'
& $cz build $raSrc --opt=0 "--out=$exeO0"; $ok0 = ($LASTEXITCODE -eq 0)
& $cz build $raSrc --opt=1 "--out=$exeO1"; $ok1 = ($LASTEXITCODE -eq 0)
Assert-True ($ok0 -and $ok1) 'win-x64 regalloc_stress compiles at opt=0 and opt=1'
$c0 = 0; $c1 = 0
if ($ok0 -and $ok1) {
    & $exeO0; $c0 = $LASTEXITCODE
    & $exeO1; $c1 = $LASTEXITCODE
    Assert-True ($c0 -eq $c1 -and $c0 -ne 1) "win-x64 opt=0 ($c0) == opt=1 ($c1)"
}

# 2. Linux-x64 Regalloc parity & stack traffic reduction + WSL execution
$lnxO0 = (& $cz emit-asm $raSrc --target=linux-x64 --asm=nasm --opt=0 | Out-String)
$lnxO1 = (& $cz emit-asm $raSrc --target=linux-x64 --asm=nasm --opt=1 | Out-String)
$lmemO0 = ([regex]::Matches($lnxO0, '\[rbp - \d+\]')).Count
$lmemO1 = ([regex]::Matches($lnxO1, '\[rbp - \d+\]')).Count
Assert-True ($lnxO1 -match 'push rbx' -and $lnxO1 -match 'pop rbx') 'linux-x64 regalloc allocates callee-saved rbx/r12-r15'
Assert-True ($lmemO1 -lt $lmemO0) "linux-x64 regalloc reduces stack traffic ($lmemO0 -> $lmemO1 [rbp-N] refs)"
Write-Host "[e2e] linux-x64 regalloc stack refs: opt=0 ($lmemO0) -> opt=1 ($lmemO1)"

$wsl = Get-Command wsl -ErrorAction SilentlyContinue
if ($wsl) {
    $elfO1 = Join-Path $tmpDir 'regalloc_o1.elf'
    & $cz build $raSrc --target=linux-x64 --opt=1 "--out=$elfO1"
    Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $elfO1)) 'linux-x64 regalloc_stress builds ELF64'
    $wslElf = Convert-ToWslPath $elfO1
    & $wsl.Source -e bash -c "chmod +x '$wslElf' && '$wslElf'"
    $lc = $LASTEXITCODE
    Assert-True ($lc -eq $c1) "cross-OS parity: linux-x64 ($lc) == win-x64 ($c1)"
}

# 3. Self-hosting milestone 0: compiler/cz_lexer.cz compiled by cz.exe
$lexExe = Join-Path $tmpDir 'cz_lexer_self.exe'
& $cz build (Join-Path $root 'compiler/cz_lexer.cz') "--out=$lexExe"
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $lexExe)) 'compiler/cz_lexer.cz compiles with cz.exe'
if (Test-Path $lexExe) {
    $lout = (& $lexExe | Out-String).Trim()
    $lc = $LASTEXITCODE
    Assert-True ($lc -eq 0 -and $lout -match '^SELF_HOST_LEX_OK:tok=\d+,id=9,num=1,str=1$') "self-hosted lexer out='$lout' exit=$lc"
    Write-Host "[e2e] cz_lexer_self.exe size: $((Get-Item $lexExe).Length) bytes (written in Cz-lang!)"
}

# 4. Self-hosting milestone 1: czc_min.cz (written in Cz-lang!) compiles stage1_in.cz -> native PE64!
$minExe = Join-Path $tmpDir 'czc_min.exe'
& $cz build (Join-Path $root 'compiler/czc_min.cz') "--out=$minExe"
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $minExe)) 'compiler/czc_min.cz compiles with cz.exe'
if (Test-Path $minExe) {
    $s1In = Join-Path $tmpDir 'stage1_in.cz'
    $s1Asm = Join-Path $tmpDir 'stage1_out.asm'
    $s1Obj = Join-Path $tmpDir 'stage1_out.obj'
    $s1Exe = Join-Path $tmpDir 'stage1_out.exe'
    "fn main() -> i32 { return (3 + 4) * 6 + (10 - 10) }`n" | Set-Content -Path $s1In -Encoding utf8NoBOM
    Push-Location $root
    try {
        $mout = (& $minExe | Out-String).Trim()
        $mc = $LASTEXITCODE
        Assert-True ($mc -eq 0 -and $mout -eq 'CZC_MIN_OK:val=42' -and (Test-Path $s1Asm)) "czc_min.exe compiled stage1_in.cz -> out='$mout'"
    } finally {
        Pop-Location
    }
    $vcvars = 'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat'
    if ((Test-Path $vcvars) -and (Test-Path $s1Asm)) {
        $linkCmd = "`"$vcvars`" >nul && ml64.exe /nologo /c /Fo`"$s1Obj`" `"$s1Asm`" && link.exe /NOLOGO /ENTRY:_start /SUBSYSTEM:CONSOLE /NODEFAULTLIB /OUT:`"$s1Exe`" `"$s1Obj`" kernel32.lib"
        cmd.exe /c $linkCmd | Out-Null
        if (Test-Path $s1Exe) {
            & $s1Exe
            $s1Code = $LASTEXITCODE
            Assert-True ($s1Code -eq 42) "stage1_out.exe (compiled BY Cz-lang!) exit=$s1Code (expected 42)"
            Write-Host "[e2e] stage1_out.exe size: $((Get-Item $s1Exe).Length) bytes (compiled by czc_min.exe!)"
        }
    }
}

# 5. Self-hosting milestone 2: czc_v1.cz (full pipeline: tokens -> ast -> parser -> sema -> ir+fold -> x64)
$v1Exe = Join-Path $tmpDir 'czc_v1.exe'
& $cz build (Join-Path $root 'compiler/czc_v1.cz') "--out=$v1Exe"
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $v1Exe)) 'compiler/czc_v1.cz compiles with cz.exe'
if (Test-Path $v1Exe) {
    $v1In = Join-Path $tmpDir 'v1_in.cz'
    $v1Asm = Join-Path $tmpDir 'v1_out.asm'
    $v1Obj = Join-Path $tmpDir 'v1_out.obj'
    $v1Out = Join-Path $tmpDir 'v1_out.exe'
    @'
// Program lengkap untuk menguji pipeline self-hosted czc_v1.exe (Slice 6.4)
const STD_OUTPUT_HANDLE: u32 = 0xFFFFFFF5
const BASE_BIAS: i64 = 1

extern "kernel32.dll" fn GetStdHandle(std_handle: u32) -> ptr
extern "kernel32.dll" fn WriteFile(h: ptr, buf: ptr, n: u32, written: *u32, ov: ptr) -> bool

struct Counter {
    total: i64,
    step: i64
}

fn add(a: i64, b: i64) -> i64 {
    return a + b
}

fn bump(c: *Counter, n: i64) -> void {
    c.total += n
}

fn fib(n: i64) -> i64 {
    if n <= 1 {
        return n
    }
    return add(fib(n - 1), fib(n - 2))
}

fn sum_evens(limit: i64) -> i64 {
    var i: i64 = 0
    var acc: i64 = 0
    while i < 100 {
        i += 1
        if i > limit {
            break
        }
        if (i % 2) != 0 {
            continue
        }
        acc += i
    }
    return acc
}

fn main() -> i32 {
    let msg = "SELF_IR_OK\n"
    let h = GetStdHandle(STD_OUTPUT_HANDLE)
    var written: u32 = 0
    WriteFile(h, msg.ptr as ptr, msg.len as u32, &written, null)

    var ctr = Counter{ total: 0, step: 5 }
    bump(&ctr, ctr.step - BASE_BIAS)

    let fold_val = 2 + 3
    let f = fib(7)
    let s = sum_evens(10)
    if (f == 13 && s == 30 && ctr.total == 4) || false {
        return (f + s - fold_val + ctr.total) as i32
    }
    return 1
}
'@ | Set-Content -Path $v1In -Encoding utf8NoBOM
    Push-Location $root
    try {
        $vout = (& $v1Exe | Out-String).Trim()
        $vc = $LASTEXITCODE
        Assert-True ($vc -eq 0 -and $vout -match '^CZC_V1_OK:fn=5,ir=\d+,fold=([1-9]\d*),ext=2,str=1,czi=\d+$' -and (Test-Path $v1Asm)) "czc_v1.exe full IR+sema pipeline -> out='$vout' exit=$vc"
    } finally {
        Pop-Location
    }
    Write-Host "[e2e] czc_v1.exe size: $((Get-Item $v1Exe).Length) bytes (self-hosted full pipeline!)"
    $vcvars = 'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat'
    if ((Test-Path $vcvars) -and (Test-Path $v1Asm)) {
        $linkCmd = "`"$vcvars`" >nul && ml64.exe /nologo /c /Fo`"$v1Obj`" `"$v1Asm`" && link.exe /NOLOGO /ENTRY:_start /SUBSYSTEM:CONSOLE /NODEFAULTLIB /OUT:`"$v1Out`" `"$v1Obj`" kernel32.lib"
        cmd.exe /c $linkCmd | Out-Null
        if (Test-Path $v1Out) {
            $progOut = (& $v1Out | Out-String).Trim()
            $v1Code = $LASTEXITCODE
            Assert-True ($v1Code -eq 42 -and $progOut -eq 'SELF_IR_OK') "v1_out.exe (compiled BY czc_v1.exe!) out='$progOut' exit=$v1Code (expected SELF_IR_OK / 42)"
            Write-Host "[e2e] v1_out.exe size: $((Get-Item $v1Out).Length) bytes (struct+extern+str+fib+loop compiled by Cz-lang!)"
        }
    }
}

Write-Host "phase6_e2e tests: $pass passed, $fail failed"
if ($fail -ne 0) { exit 1 }
exit 0
