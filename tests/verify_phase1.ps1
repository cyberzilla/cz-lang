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

# 1. Version flag
$ver = & $cz --version
Assert-True ($LASTEXITCODE -eq 0 -and $ver.Trim() -match '^cz [0-9]+\.[0-9]+\.[0-9]+$') "cz --version output='$ver'"

# 2. emit-asm NASM default inspection
$nasmAsm = Join-Path $tmpDir 'hello_nasm.asm'
& $cz emit-asm (Join-Path $root 'examples/hello.cz') "--out=$nasmAsm"
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $nasmAsm)) 'cz emit-asm (NASM default) succeeded'
$asmText = Get-Content $nasmAsm -Raw
Assert-True ($asmText -match 'bits 64' -and $asmText -match 'default rel') 'NASM header present'
Assert-True ($asmText -match 'extern WriteFile' -and $asmText -match 'extern ExitProcess') 'Win32 externs emitted'
Assert-True ($asmText -match 'sub rsp, 40') '_start aligns stack with 32B shadow space'
Assert-True ($asmText -match 'setne al') 'EXTERN_CALL bool normalized via setne'

# 3. Native build & run examples/hello.cz (zero-CRT PE64!)
$helloExe = Join-Path $tmpDir 'hello.exe'
& $cz build (Join-Path $root 'examples/hello.cz') "--out=$helloExe"
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $helloExe)) 'cz build examples/hello.cz succeeded'
$helloOut = & $helloExe
$helloCode = $LASTEXITCODE
$helloBytes = (Get-Item $helloExe).Length
Assert-True ($helloCode -eq 0 -and $helloOut -eq 'Halo dari Cz-lang!') "hello.exe out='$helloOut' code=$helloCode"
Write-Host "[e2e] hello.exe size: $helloBytes bytes (zero-CRT PE64)"

# 4. ABI stress test: 1, 4, 5, and 8 args + signed/unsigned + loops + break/continue + short-circuit + recursion + ptr + str param
$abiSrc = Join-Path $tmpDir 'abi_suite.cz'
@'
const STD_OUTPUT_HANDLE: u32 = 0xFFFFFFF5
extern "kernel32.dll" fn GetStdHandle(std_handle: u32) -> ptr
extern "kernel32.dll" fn WriteFile(h: ptr, buf: ptr, len: u32, written: *u32, ov: ptr) -> bool

fn sum1(a: i64) -> i64 { return a + 1 }
fn sum4(a: i64, b: i64, c: i64, d: i64) -> i64 { return a + b * 2 + c * 3 + d * 4 }
fn sum5(a: i64, b: i64, c: i64, d: i64, e: i64) -> i64 { return sum4(a, b, c, d) + e * 5 }
fn sum8(a: i64, b: i64, c: i64, d: i64, e: i64, f: i64, g: i64, h: i64) -> i64 {
    return a + b + c + d + e + f + g + h
}

fn fact(n: i64) -> i64 {
    if n <= 1 { return 1 }
    return n * fact(n - 1)
}

fn bump(p: *i32, delta: i32) -> void {
    *p += delta
}

fn print_str(msg: str) -> bool {
    let h = GetStdHandle(STD_OUTPUT_HANDLE)
    var w: u32 = 0
    return WriteFile(h, msg.ptr as ptr, msg.len as u32, &w, null)
}

fn boom() -> bool {
    return true
}

fn main() -> i32 {
    if sum1(9) != 10 { return 1 }
    if sum4(1, 2, 3, 4) != 30 { return 2 }
    if sum5(1, 2, 3, 4, 5) != 55 { return 3 }
    if sum8(1, 2, 3, 4, 5, 6, 7, 8) != 36 { return 4 }
    if fact(6) != 720 { return 5 }

    // Signed vs unsigned division/comparison & bit shifts
    let neg: i32 = -10
    if neg / 3 != -3 { return 6 }
    if neg % 3 != -1 { return 7 }
    let big: u32 = 0xFFFFFFF0
    if big <= 10 { return 8 }
    if ((1 << 5) >> 2) != 8 { return 9 }
    if (neg >> 1) != -5 { return 10 }

    // Loop with continue and break
    var i: i32 = 0
    var acc: i32 = 0
    while i < 10 {
        i += 1
        if i == 3 { continue }
        if i == 7 { break }
        acc += i
    }
    // 1 + 2 + 4 + 5 + 6 = 18
    if acc != 18 { return 11 }

    // Pointer deref mutation
    var v: i32 = 10
    bump(&v, 32)
    if v != 42 { return 12 }

    // Short-circuit && / || (must NOT evaluate 10 / guard when guard == 0)
    var guard: i32 = 0
    if guard != 0 && (10 / guard) == 1 { return 13 }
    if !(guard == 0 || (10 / guard) == 1) { return 14 }
    if boom() == false { return 16 }

    // Str parameter passing (MS x64 >8B aggregate by pointer)
    if !print_str("ABI_OK\n") { return 15 }

    return 42
}
'@ | Set-Content -Path $abiSrc -Encoding utf8NoBOM

$abiExe = Join-Path $tmpDir 'abi_suite.exe'
& $cz build $abiSrc "--out=$abiExe"
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $abiExe)) 'cz build abi_suite.cz succeeded'
$abiOut = & $abiExe
$abiCode = $LASTEXITCODE
Assert-True ($abiOut -eq 'ABI_OK' -and $abiCode -eq 42) "abi_suite.exe out='$abiOut' code=$abiCode"

# 5. Negative CLI diagnostics
$badExt = Join-Path $tmpDir 'bad.txt'
'x' | Set-Content -Path $badExt -Encoding utf8NoBOM
$errText = (& $cz build $badExt 2>&1 | Out-String)
Assert-True ($LASTEXITCODE -ne 0 -and $errText -match 'CZ071') 'invalid extension emits CZ071'

$badCzi = Join-Path $tmpDir 'bad_imp.czi'
"window Bad { let x = 1 }`n" | Set-Content -Path $badCzi -Encoding utf8NoBOM
$errCzi = (& $cz build $badCzi 2>&1 | Out-String)
Assert-True ($LASTEXITCODE -ne 0 -and $errCzi -match 'CZ013') 'imperative code in .czi emits CZ013'

$badType = Join-Path $tmpDir 'bad_type.cz'
'fn main() -> i32 { return "nope" }' | Set-Content -Path $badType -Encoding utf8NoBOM
$errType = (& $cz build $badType 2>&1 | Out-String)
Assert-True ($LASTEXITCODE -ne 0 -and $errType -match 'error\[CZ021\]' -and $errType -match 'bad_type\.cz:1:') 'type mismatch emits formatted CZ021'

$runOut = & $cz run (Join-Path $root 'examples/hello.cz') "--out=$helloExe"
Assert-True ($LASTEXITCODE -eq 0 -and $runOut -eq 'Halo dari Cz-lang!') "cz run hello.cz out='$runOut' code=$LASTEXITCODE"

Write-Host "phase1_e2e tests: $pass passed, $fail failed"
if ($fail -ne 0) { exit 1 }
exit 0
