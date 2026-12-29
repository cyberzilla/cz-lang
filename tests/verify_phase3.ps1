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

# 1. Verify ir_opt dead-label elimination removes dead branch 999 * 888 = 887112
$optAsm = (& $cz emit-asm (Join-Path $root 'tests/golden/02_const_fold.cz') --opt=1 | Out-String)
Assert-True ($LASTEXITCODE -eq 0 -and $optAsm -match 'mov rax, 42' -and $optAsm -notmatch '887112') 'ir_opt eliminates dead branch and folds to 42'

# 2. Full Fase 3 binary file + device framing + std/* + inline asm test
$binFile = (Join-Path $tmpDir 'sensor.bin').Replace('\', '/')
$p3Src = Join-Path $tmpDir 'phase3_suite.cz'
@"
use std.mem
use std.sys
use std.fs
use std.device

packed struct SensorFrame {
    header: u8,
    status: u8,
    value_lo: u8,
    value_hi: u8,
    checksum: u8
}

fn touch_asm() -> i64 {
    var x: i64 = 10
    asm {
        nop
        nop
    }
    x += 5
    return x
}

fn main() -> i32 {
    if touch_asm() != 15 { return 1 }
    if sys_ticks() <= 0 { return 2 }

    var tx = SensorFrame{
        header: 0xAA,
        status: 0x02,
        value_lo: 0x34,
        value_hi: 0x12,
        checksum: 0
    }
    tx.checksum = xor_checksum(&tx as *u8, 4)

    let wr = fs_write_all("$binFile", &tx as ptr, sizeof(SensorFrame) as u32)
    match wr {
        Ok(n) => { if n != 5 { return 3 } }
        Err(msg) => { sys.println(msg); return 4 }
    }

    var rx = SensorFrame{}
    let rd = fs_read_into("$binFile", &rx as ptr, sizeof(SensorFrame) as u32)
    match rd {
        Ok(n) => { if n != 5 { return 5 } }
        Err(msg) => { sys.println(msg); return 6 }
    }

    if !mem_eq(&tx as *u8, &rx as *u8, 5) { return 7 }
    let le = read_u16_le(&rx as *u8, 2)
    let be = read_u16_be(&rx as *u8, 2)
    let chk = xor_checksum(&rx as *u8, 4)
    if le != 0x1234 { return 8 }
    if be != 0x3412 { return 9 }
    if chk != rx.checksum { return 10 }

    let mem = sys_alloc(4096)
    if mem == null { return 11 }
    mem_set(mem as *u8, 0x7A, 16)
    let byte_p = ((mem as usize) + 15) as *u8
    if *byte_p != 0x7A { return 12 }
    if !sys_free(mem) { return 13 }

    sys.println("P3_OK:le={le},chk={chk}")
    return 0
}
"@ | Set-Content -Path $p3Src -Encoding utf8NoBOM

$p3Exe = Join-Path $tmpDir 'phase3_suite.exe'
& $cz build $p3Src "--out=$p3Exe"
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $p3Exe)) 'phase3_suite.cz compiles with std/* + asm'
if (Test-Path $p3Exe) {
    $out = (& $p3Exe | Out-String).Trim()
    $rc = $LASTEXITCODE
    # 0x1234 = 4660; 0xAA ^ 0x02 ^ 0x34 ^ 0x12 = 0x8E = 142
    Assert-True ($rc -eq 0 -and $out -eq 'P3_OK:le=4660,chk=142') "phase3_suite.exe out='$out' rc=$rc"
    Write-Host "[e2e] phase3_suite.exe size: $((Get-Item $p3Exe).Length) bytes (zero-CRT PE64)"
}

Write-Host "phase3_e2e tests: $pass passed, $fail failed"
if ($fail -ne 0) { exit 1 }
exit 0
