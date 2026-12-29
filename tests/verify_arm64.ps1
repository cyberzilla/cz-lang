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

# 1. Inspect AAPCS64 assembly emitted by --target=linux-arm64
$armSrc = Join-Path $tmpDir 'arm64_suite.cz'
@'
use std.sys

#if target.arch == "aarch64"
const ARCH_TAG: i32 = 64
#else
const ARCH_TAG: i32 = 0
#endif

packed struct Frame {
    a: u8,
    b: u16,
    c: u8
}

enum Reply {
    Ok(i32),
    Err
}

fn sum10(a: i64, b: i64, c: i64, d: i64, e: i64, f: i64, g: i64, h: i64, i: i64, j: i64) -> i64 {
    return a + b + c + d + e + f + g + h + i + j
}

fn mul_f64(x: f64, y: f64) -> f64 {
    return x * y
}

fn check_reply(r: Reply) -> i32 {
    match r {
        Reply.Ok(v) => { return v }
        Reply.Err => { return -1 }
    }
}

fn main() -> i32 {
    if ARCH_TAG != 64 { return 1 }
    if sizeof(Frame) != 4 { return 2 }
    if sum10(1, 2, 3, 4, 5, 6, 7, 8, 9, 10) != 55 { return 3 }
    if (mul_f64(2.5, 4.0) as i32) != 10 { return 4 }
    if check_reply(Reply.Ok(42)) != 42 { return 5 }

    let fr = Frame{ a: 1, b: 300, c: 2 }
    sys.println("ARM64_OK:arch={ARCH_TAG},sum={sum10(1,2,3,4,5,6,7,8,9,10)},pkt={fr.b}")
    return 0
}
'@ | Set-Content -Path $armSrc -Encoding utf8NoBOM

$armAsm = Join-Path $tmpDir 'arm64_suite.s'
& $cz emit-asm $armSrc --target=linux-arm64 "--out=$armAsm"
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $armAsm)) 'emit-asm --target=linux-arm64 succeeds'
$asmText = Get-Content $armAsm -Raw
Assert-True ($asmText -match 'stp x29, x30' -and $asmText -match 'mov x8, #93' -and $asmText -match 'svc #0') 'ARM64 asm uses AAPCS64 prologue and SYS_exit(93)'
Assert-True ($asmText -notmatch 'ExitProcess' -and $asmText -notmatch '\brsp\b') 'ARM64 asm has zero x86/Win32 leakage'

# 2. Cross-compile from Windows -> real static ELF64 AArch64 binary
function Convert-ToWslPath([string]$winPath) {
    $full = [System.IO.Path]::GetFullPath($winPath).Replace('\', '/')
    $drive = $full.Substring(0, 1).ToLower()
    $rest = $full.Substring(2)
    return "/mnt/$drive$rest"
}

$armElf = Join-Path $tmpDir 'arm64_suite.elf'
& $cz build $armSrc --target=linux-arm64 "--out=$armElf"
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $armElf)) 'cross-compile linux-arm64 ELF64 succeeds'

$wsl = Get-Command wsl -ErrorAction SilentlyContinue
$haveQemu = $false
if ($wsl) {
    $qchk = (& $wsl.Source -e bash -c "command -v qemu-aarch64" 2>$null | Out-String).Trim()
    $haveQemu = ($LASTEXITCODE -eq 0 -and $qchk.Length -gt 0)
}

if (Test-Path $armElf) {
    $hdr = [System.IO.File]::ReadAllBytes($armElf)
    # ELF64 header: magic 7F 45 4C 46, EI_CLASS = 2 (64-bit), e_machine (offset 18..19 LE) = 0x00B7 (EM_AARCH64)
    $isAarch64 = ($hdr.Length -gt 20 -and $hdr[0] -eq 0x7F -and $hdr[1] -eq 0x45 -and $hdr[2] -eq 0x4C -and $hdr[3] -eq 0x46 -and $hdr[4] -eq 2 -and $hdr[18] -eq 0xB7 -and $hdr[19] -eq 0x00)
    Assert-True $isAarch64 "output binary is valid ELF64 EM_AARCH64 ($($hdr.Length) bytes)"
    Write-Host "[e2e] arm64_suite.elf size: $($hdr.Length) bytes (zero-libc AArch64 ELF64)"

    if ($haveQemu) {
        $wslArm = Convert-ToWslPath $armElf
        $armOut = (& $wsl.Source -e bash -c "chmod +x '$wslArm' && qemu-aarch64 '$wslArm'" 2>&1 | Out-String).Trim()
        $armCode = $LASTEXITCODE
        Assert-True ($armCode -eq 0 -and $armOut -eq 'ARM64_OK:arch=64,sum=55,pkt=300') "qemu-aarch64 run out='$armOut' exit=$armCode"
    }
}

# 3. Golden CLI example cross-compiles to AArch64 (and executes live if qemu-aarch64 is available)
$goldArm = Join-Path $tmpDir 'arm64_const_fold.elf'
& $cz build (Join-Path $root 'tests/golden/02_const_fold.cz') --target=linux-arm64 "--out=$goldArm"
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $goldArm)) 'golden 02_const_fold cross-compiles to linux-arm64 ELF64'
if ($haveQemu -and (Test-Path $goldArm)) {
    $wslGold = Convert-ToWslPath $goldArm
    & $wsl.Source -e bash -c "chmod +x '$wslGold' && qemu-aarch64 '$wslGold'"
    $gCode = $LASTEXITCODE
    Assert-True ($gCode -eq 42) "qemu-aarch64 golden 02_const_fold exit=$gCode (expected 42)"
}

# 3b. Verify ARM64 linear-scan regalloc (x19-x28) cuts stack frame references significantly
$raSrc = Join-Path $tmpDir 'arm64_ra.cz'
@'
fn main() -> i32 {
    var acc: i64 = 0
    var i: i64 = 1
    while i <= 20 {
        let a = i * 3
        let b = a + 7
        let c = b ^ i
        acc = acc + c
        i = i + 1
    }
    return (acc % 100) as i32
}
'@ | Set-Content -Path $raSrc -Encoding utf8NoBOM
$raO0 = Join-Path $tmpDir 'arm64_ra_o0.s'
$raO1 = Join-Path $tmpDir 'arm64_ra_o1.s'
& $cz emit-asm $raSrc --target=linux-arm64 --opt=0 "--out=$raO0"
& $cz emit-asm $raSrc --target=linux-arm64 --opt=1 "--out=$raO1"
$cO0 = ([regex]::Matches((Get-Content $raO0 -Raw), 'sub x16, x29')).Count
$cO1 = ([regex]::Matches((Get-Content $raO1 -Raw), 'sub x16, x29')).Count
$usesX19 = (Get-Content $raO1 -Raw) -match '\bx19\b'
Assert-True ($usesX19 -and $cO1 -lt $cO0) "ARM64 regalloc x19-x28 reduces stack refs: opt=0 ($cO0) -> opt=1 ($cO1)"
Write-Host "[e2e] linux-arm64 regalloc stack refs: opt=0 ($cO0) -> opt=1 ($cO1)"
if ($haveQemu) {
    $raElf0 = Join-Path $tmpDir 'arm64_ra_o0.elf'
    $raElf1 = Join-Path $tmpDir 'arm64_ra_o1.elf'
    & $cz build $raSrc --target=linux-arm64 --opt=0 "--out=$raElf0"
    & $cz build $raSrc --target=linux-arm64 --opt=1 "--out=$raElf1"
    $w0 = Convert-ToWslPath $raElf0; $w1 = Convert-ToWslPath $raElf1
    & $wsl.Source -e bash -c "chmod +x '$w0' '$w1' && qemu-aarch64 '$w0'"; $r0 = $LASTEXITCODE
    & $wsl.Source -e bash -c "qemu-aarch64 '$w1'"; $r1 = $LASTEXITCODE
    Assert-True ($r0 -eq $r1 -and $r1 -gt 0) "qemu-aarch64 regalloc opt=0 ($r0) == opt=1 ($r1)"
}

# 4. Native zero-libc Linux AArch64 X11 UI (*.czi + *.cz handlers) cross-compiles to static ELF64
$uiArmElf = Join-Path $tmpDir 'arm64_ui_form.elf'
& $cz build (Join-Path $root 'examples/ui_form/main.cz') --target=linux-arm64 "--out=$uiArmElf"
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $uiArmElf)) 'linux-arm64 builds examples/ui_form/main.cz zero-libc X11 ELF64'
if (Test-Path $uiArmElf) {
    $ub = [System.IO.File]::ReadAllBytes($uiArmElf)
    $uOk = ($ub.Length -gt 20 -and $ub[0] -eq 0x7F -and $ub[1] -eq 0x45 -and $ub[2] -eq 0x4C -and $ub[3] -eq 0x46 -and $ub[4] -eq 2 -and $ub[18] -eq 0xB7 -and $ub[19] -eq 0x00)
    Assert-True $uOk "linux-arm64 X11 UI binary is valid static ELF64 EM_AARCH64 ($($ub.Length) bytes)"
    Write-Host "[e2e] arm64_ui_form.elf size: $($ub.Length) bytes (zero-libc X11 AArch64 ELF64)"
}

Write-Host "arm64_e2e tests: $pass passed, $fail failed"
if ($fail -ne 0) { exit 1 }
exit 0
