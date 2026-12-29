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

# 1. Compile frozen reference examples/serial_reader.cz end-to-end into native PE64!
#    (Do NOT open real COM3 if present on host, since ReadFile blocks waiting for hardware bytes.)
$serialExe = Join-Path $tmpDir 'serial_reader.exe'
& $cz build (Join-Path $root 'examples/serial_reader.cz') "--out=$serialExe"
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $serialExe)) 'examples/serial_reader.cz compiles to native PE64'
if (Test-Path $serialExe) {
    Write-Host "[e2e] serial_reader.exe size: $((Get-Item $serialExe).Length) bytes (zero-CRT PE64)"
}

# Run an identical copy targeting guaranteed-missing port COM254 to exercise Result Err + interp runtime safely.
$serialMissingSrc = Join-Path $tmpDir 'serial_reader_test.cz'
(Get-Content (Join-Path $root 'examples/serial_reader.cz') -Raw).Replace('"COM3"', '"\\\\.\\COM254"') |
    Set-Content -Path $serialMissingSrc -Encoding utf8NoBOM
$serialMissingExe = Join-Path $tmpDir 'serial_reader_test.exe'
& $cz build $serialMissingSrc "--out=$serialMissingExe"
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $serialMissingExe)) 'serial_reader_test.cz compiles'
if (Test-Path $serialMissingExe) {
    $sOut = (& $serialMissingExe | Out-String).Trim()
    $sCode = $LASTEXITCODE
    Assert-True ($sCode -eq 1 -and $sOut -eq 'Error: Gagal membuka port serial') "serial_reader_test.exe out='$sOut' exit=$sCode"
}

# 2. Comprehensive Phase 2.2 runtime suite (enum, Option/?T, Result, match, defer LIFO, for range/array, interp)
$p22Src = Join-Path $tmpDir 'phase2_2_suite.cz'
@'
const STD_OUTPUT_HANDLE: u32 = 0xFFFFFFF5
extern "kernel32.dll" fn GetStdHandle(std_handle: u32) -> ptr
extern "kernel32.dll" fn WriteFile(h: ptr, buf: ptr, len: u32, written: *u32, ov: ptr) -> bool

enum Msg {
    Quit,
    Add(i32),
    Pair(i32, i32)
}

struct Arr4 {
    items: [4]i32
}

fn cetak(s: str) -> void {
    let h = GetStdHandle(STD_OUTPUT_HANDLE)
    var w: u32 = 0
    WriteFile(h, s.ptr as ptr, s.len as u32, &w, null)
}

fn div_opt(a: i32, b: i32) -> ?i32 {
    if b == 0 {
        return None
    }
    return Some(a / b)
}

fn handle_msg(m: Msg) -> i32 {
    match m {
        Msg.Quit => { return 0 }
        Msg.Add(x) => { return x + 1 }
        Msg.Pair(a, b) => { return a * 10 + b }
    }
}

fn record_defer(log: *i32) -> i32 {
    defer { *log = *log * 10 + 1 }
    defer { *log = *log * 10 + 2 }
    defer { *log = *log * 10 + 3 }
    return *log + 5
}

fn main() -> i32 {
    // 1. Custom enum + exhaustive match
    if handle_msg(Msg.Quit) != 0 { return 1 }
    if handle_msg(Msg.Add(9)) != 10 { return 2 }
    if handle_msg(Msg.Pair(4, 2)) != 42 { return 3 }

    // 2. Option<T> via ?T sugar
    let ok_div = div_opt(20, 4)
    match ok_div {
        Some(v) => { if v != 5 { return 4 } }
        None => { return 5 }
    }
    let bad_div = div_opt(20, 0)
    match bad_div {
        Some(_) => { return 6 }
        None => {}
    }

    // 3. LIFO defer (return expr evaluated BEFORE defers execute!)
    var trace: i32 = 7
    let ret_val = record_defer(&trace)
    // ret_val was computed when trace == 7 -> 12; defers run 3, then 2, then 1 -> 7321
    if ret_val != 12 { return 7 }
    if trace != 7321 { return 8 }

    // 4. For range exclusive (0..5 -> 10), inclusive (1..=4 -> 10), continue
    var sum: i64 = 0
    for i in 0..5 {
        if i == 2 { continue }
        sum += i
    }
    // 0 + 1 + 3 + 4 = 8
    if sum != 8 { return 9 }

    var inc_sum: i64 = 0
    for j in 1..=4 {
        inc_sum += j
    }
    if inc_sum != 10 { return 10 }

    // 5. For over fixed array
    var arr = Arr4{}
    arr.items[0] = 5
    arr.items[1] = 10
    arr.items[2] = 15
    arr.items[3] = 20
    var arr_sum: i32 = 0
    for v in arr.items {
        arr_sum += v
    }
    if arr_sum != 50 { return 11 }

    // 6. String interpolation (str, signed int, unsigned int, bool, nested)
    let neg: i32 = -42
    let flag: bool = true
    cetak("OK:{arr_sum}:{neg}:{flag}\n")

    return 0
}
'@ | Set-Content -Path $p22Src -Encoding utf8NoBOM

$p22Exe = Join-Path $tmpDir 'phase2_2_suite.exe'
& $cz build $p22Src "--out=$p22Exe"
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $p22Exe)) 'phase2_2_suite.cz compiles'
if (Test-Path $p22Exe) {
    $out = (& $p22Exe | Out-String).Trim()
    $rc = $LASTEXITCODE
    Assert-True ($rc -eq 0 -and $out -eq 'OK:50:-42:true') "phase2_2_suite.exe out='$out' rc=$rc"
}

# 3. Negative test: non-exhaustive match emits CZ033
$nonExh = Join-Path $tmpDir 'bad_match.cz'
@'
enum State { A, B }
fn f(s: State) -> i32 {
    match s {
        State.A => { return 1 }
    }
}
fn main() -> i32 { return f(State.A) }
'@ | Set-Content -Path $nonExh -Encoding utf8NoBOM
$me = (& $cz build $nonExh 2>&1 | Out-String)
Assert-True ($LASTEXITCODE -ne 0 -and $me -match 'CZ033') 'non-exhaustive match emits CZ033'

Write-Host "phase2_2_e2e tests: $pass passed, $fail failed"
if ($fail -ne 0) { exit 1 }
exit 0
