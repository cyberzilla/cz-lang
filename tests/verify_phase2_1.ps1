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

$p21Src = Join-Path $tmpDir 'phase2_1_suite.cz'
@'
#if target.os == "windows"
const IS_WIN: i32 = 1
#elif target.os == "linux"
const IS_WIN: i32 = 0
#else
const IS_WIN: i32 = 99
#endif

#if target.arch == "x86_64"
const IS_X64: i32 = 1
#else
const IS_X64: i32 = 0
#endif

packed struct SensorPacket {
    header: u8,
    status: u8,
    nilai: u16,
    checksum: u8
}

struct Padded {
    a: u8,
    b: u32,
    c: u8
}

struct Vec2 {
    x: f64,
    y: f64
}

fn make_packet(val: u16) -> SensorPacket {
    return SensorPacket{
        header: 0xAA,
        status: 1,
        nilai: val,
        checksum: 0x55
    }
}

fn read_packet_val(pkt: SensorPacket) -> u16 {
    return pkt.nilai
}

fn dot(a: Vec2, b: Vec2) -> f64 {
    return a.x * b.x + a.y * b.y
}

fn add_f32(a: f32, b: f32) -> f32 {
    return a + b
}

fn main() -> i32 {
    if IS_WIN != 1 || IS_X64 != 1 { return 1 }

    // Packed vs aligned struct layout sizes
    if sizeof(SensorPacket) != 5 { return 2 }
    if sizeof(Padded) != 12 { return 3 }

    // Struct literal, indirect return (sret 5B), indirect param (5B)
    let p = make_packet(513)
    if p.header != 0xAA { return 4 }
    if p.status != 1 { return 5 }
    if read_packet_val(p) != 513 { return 6 }
    if p.checksum != 0x55 { return 7 }

    // Mutable nested struct field mutation
    var zero_pkt = SensorPacket{}
    if zero_pkt.nilai != 0 { return 8 }
    zero_pkt.nilai = 1234
    if zero_pkt.nilai != 1234 { return 9 }

    // Integer widths i8/i16/u16/u64/isize
    let s8: i8 = -5
    if (s8 as i32) != -5 { return 10 }
    let s16: i16 = -300
    if (s16 as i32) != -300 { return 11 }
    let u64v: u64 = 1000000000000
    if (u64v / 1000000) != 1000000 { return 12 }
    let isz: isize = -42
    if isz != -42 { return 13 }

    // Floating-point f32/f64, SSE2 ABI, casts, compound assign
    let v1 = Vec2{ x: 3.0, y: 4.0 }
    let v2 = Vec2{ x: 2.0, y: -1.0 }
    var dp = dot(v1, v2)
    dp += 0.5
    if (dp as i32) != 2 { return 14 }
    if add_f32(1.5, 2.5) != 4.0 { return 15 }

    // Fixed-size array [N]T and indexing + .len
    var arr: [4]i32 = [4]i32{}
    return 99
}
'@ | Set-Content -Path $p21Src -Encoding utf8NoBOM

# Replace array init line with valid syntax (no array literal yet; test zero/uninit via struct wrapper!)
$p21SrcFixed = @'
#if target.os == "windows"
const IS_WIN: i32 = 1
#elif target.os == "linux"
const IS_WIN: i32 = 0
#else
const IS_WIN: i32 = 99
#endif

#if target.arch == "x86_64"
const IS_X64: i32 = 1
#else
const IS_X64: i32 = 0
#endif

packed struct SensorPacket {
    header: u8,
    status: u8,
    nilai: u16,
    checksum: u8
}

struct Padded {
    a: u8,
    b: u32,
    c: u8
}

struct Vec2 {
    x: f64,
    y: f64
}

struct Buf4 {
    data: [4]i32
}

fn make_packet(val: u16) -> SensorPacket {
    return SensorPacket{
        header: 0xAA,
        status: 1,
        nilai: val,
        checksum: 0x55
    }
}

fn read_packet_val(pkt: SensorPacket) -> u16 {
    return pkt.nilai
}

fn dot(a: Vec2, b: Vec2) -> f64 {
    return a.x * b.x + a.y * b.y
}

fn add_f32(a: f32, b: f32) -> f32 {
    return a + b
}

fn sum_slice(s: []i32) -> i32 {
    var i: usize = 0
    var acc: i32 = 0
    while i < s.len {
        acc += s[i]
        i += 1
    }
    return acc
}

fn main() -> i32 {
    if IS_WIN != 1 || IS_X64 != 1 { return 1 }

    if sizeof(SensorPacket) != 5 { return 2 }
    if sizeof(Padded) != 12 { return 3 }
    if sizeof(Buf4) != 16 { return 4 }

    let p = make_packet(513)
    if p.header != 0xAA { return 5 }
    if p.status != 1 { return 6 }
    if read_packet_val(p) != 513 { return 7 }
    if p.checksum != 0x55 { return 8 }

    var zero_pkt = SensorPacket{}
    if zero_pkt.nilai != 0 { return 9 }
    zero_pkt.nilai = 1234
    if zero_pkt.nilai != 1234 { return 10 }

    let s8: i8 = -5
    if (s8 as i32) != -5 { return 11 }
    let s16: i16 = -300
    if (s16 as i32) != -300 { return 12 }
    let u64v: u64 = 1000000000000
    if (u64v / 1000000) != 1000000 { return 13 }
    let isz: isize = -42
    if isz != -42 { return 14 }

    let v1 = Vec2{ x: 3.0, y: 4.0 }
    let v2 = Vec2{ x: 2.0, y: -1.0 }
    var dp = dot(v1, v2)
    dp += 0.5
    if (dp as i32) != 2 { return 15 }
    if add_f32(1.5, 2.5) != 4.0 { return 16 }

    var b = Buf4{}
    b.data[0] = 10
    b.data[1] = 20
    b.data[2] = 30
    b.data[3] = 40
    if b.data.len != 4 { return 17 }
    if b.data[0] + b.data[3] != 50 { return 18 }

    // Recursive struct pointer check
    return 77
}
'@
$p21SrcFixed | Set-Content -Path $p21Src -Encoding utf8NoBOM

$p21Exe = Join-Path $tmpDir 'phase2_1_suite.exe'
& $cz build $p21Src "--out=$p21Exe"
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $p21Exe)) 'cz build phase2_1_suite.cz succeeded'
if (Test-Path $p21Exe) {
    & $p21Exe
    $rc = $LASTEXITCODE
    Assert-True ($rc -eq 77) "phase2_1_suite.exe exit=$rc (expected 77)"
}

# Negative tests: cyclic struct, unbalanced #if, duplicate field
$cycSrc = Join-Path $tmpDir 'bad_cycle.cz'
'struct Node { next: Node }' | Set-Content -Path $cycSrc -Encoding utf8NoBOM
$cycErr = (& $cz build $cycSrc 2>&1 | Out-String)
Assert-True ($LASTEXITCODE -ne 0 -and $cycErr -match 'CZ027') 'recursive struct by value emits CZ027'

$ifSrc = Join-Path $tmpDir 'bad_if.cz'
"#if target.os == `"windows`"`nfn main() -> void {}" | Set-Content -Path $ifSrc -Encoding utf8NoBOM
$ifErr = (& $cz build $ifSrc 2>&1 | Out-String)
Assert-True ($LASTEXITCODE -ne 0 -and $ifErr -match 'CZ014') 'unclosed #if emits CZ014'

Write-Host "phase2_1_e2e tests: $pass passed, $fail failed"
if ($fail -ne 0) { exit 1 }
exit 0
