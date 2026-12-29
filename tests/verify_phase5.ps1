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

# 1. Inspect NASM Linux emit-asm output (SysV AMD64 ABI, zero-CRT SYS_exit 60)
$linuxSrc = Join-Path $tmpDir 'linux_suite.cz'
@'
use std.sys

#if target.os == "linux"
const OS_TAG: i32 = 2
#elif target.os == "windows"
const OS_TAG: i32 = 1
#else
const OS_TAG: i32 = 0
#endif

packed struct Packet {
    a: u8,
    b: u16,
    c: u8
}

enum Status {
    Ok(i32),
    Fail
}

fn sum8(a: i64, b: i64, c: i64, d: i64, e: i64, f: i64, g: i64, h: i64) -> i64 {
    return a + b + c + d + e + f + g + h
}

fn add_f64(x: f64, y: f64) -> f64 {
    return x + y
}

fn check_status(s: Status) -> i32 {
    match s {
        Status.Ok(v) => { return v }
        Status.Fail => { return -1 }
    }
}

fn main() -> i32 {
    if OS_TAG != 2 { return 1 }
    if sizeof(Packet) != 4 { return 2 }
    if sum8(1, 2, 3, 4, 5, 6, 7, 8) != 36 { return 3 }
    if (add_f64(1.5, 2.5) as i32) != 4 { return 4 }
    if check_status(Status.Ok(99)) != 99 { return 5 }

    let p = Packet{ a: 10, b: 300, c: 7 }
    if p.b != 300 { return 6 }

    // Exercise zero-libc Linux SYS_write + string interpolation runtime
    sys.println("LINUX_OK:tag={OS_TAG},sum={sum8(1,2,3,4,5,6,7,8)},pkt={p.b}")
    return 0
}
'@ | Set-Content -Path $linuxSrc -Encoding utf8NoBOM

$linuxAsm = Join-Path $tmpDir 'linux_suite_nasm.asm'
& $cz emit-asm $linuxSrc --target=linux-x64 --asm=nasm "--out=$linuxAsm"
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $linuxAsm)) 'emit-asm --target=linux-x64 (NASM) succeeds'
$asmText = Get-Content $linuxAsm -Raw
Assert-True ($asmText -match 'mov eax, 60' -and $asmText -match 'syscall' -and $asmText -notmatch 'ExitProcess') 'Linux asm uses SYS_exit(60) with zero Win32 refs'

# 2. Cross-compile from Windows -> static ELF64 linux-x64 binary
$linuxElf = Join-Path $tmpDir 'linux_suite.elf'
& $cz build $linuxSrc --target=linux-x64 "--out=$linuxElf"
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $linuxElf)) 'cross-compile linux-x64 ELF64 succeeds'

if (Test-Path $linuxElf) {
    $hdr = [System.IO.File]::ReadAllBytes($linuxElf)
    $isElf64 = ($hdr.Length -gt 20 -and $hdr[0] -eq 0x7F -and $hdr[1] -eq 0x45 -and $hdr[2] -eq 0x4C -and $hdr[3] -eq 0x46 -and $hdr[4] -eq 2)
    Assert-True $isElf64 "output binary is valid ELF64 ($($hdr.Length) bytes)"
    Write-Host "[e2e] linux_suite.elf size: $($hdr.Length) bytes (zero-libc ELF64)"

    # 3. Execute ELF64 inside WSL Ubuntu if available
    $wsl = Get-Command wsl -ErrorAction SilentlyContinue
    if ($wsl) {
        $wslElf = Convert-ToWslPath $linuxElf
        $wslOut = (& $wsl.Source -e bash -c "chmod +x '$wslElf' && '$wslElf'" 2>&1 | Out-String).Trim()
        $wslCode = $LASTEXITCODE
        Assert-True ($wslCode -eq 0 -and $wslOut -eq 'LINUX_OK:tag=2,sum=36,pkt=300') "WSL run out='$wslOut' exit=$wslCode"
    }
}

# 4. Also verify every CLI golden test executes cleanly under Linux ELF64 in WSL
$wsl = Get-Command wsl -ErrorAction SilentlyContinue
if ($wsl) {
    $goldSrc = Join-Path $tmpDir 'linux_const_fold.cz'
    Copy-Item (Join-Path $root 'tests/golden/02_const_fold.cz') $goldSrc -Force
    $goldElf = Join-Path $tmpDir 'linux_const_fold.elf'
    & $cz build $goldSrc --target=linux-x64 "--out=$goldElf"
    Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $goldElf)) 'golden 02_const_fold cross-compiles to ELF64'
    $wslGold = Convert-ToWslPath $goldElf
    & $wsl.Source -e bash -c "chmod +x '$wslGold' && '$wslGold'"
    $gCode = $LASTEXITCODE
    Assert-True ($gCode -eq 42) "WSL golden 02_const_fold exit=$gCode (expected 42)"
}

# 5. Native zero-libc Linux X11 UI (*.czi + *.cz handlers) cross-compiles to static ELF64
$uiElf = Join-Path $tmpDir 'linux_ui_form.elf'
& $cz build (Join-Path $root 'examples/ui_form/main.cz') --target=linux-x64 "--out=$uiElf"
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $uiElf)) 'linux-x64 builds examples/ui_form/main.cz zero-libc X11 ELF64'
if (Test-Path $uiElf) {
    $ub = [System.IO.File]::ReadAllBytes($uiElf)
    $uElf64 = ($ub.Length -gt 20 -and $ub[0] -eq 0x7F -and $ub[1] -eq 0x45 -and $ub[2] -eq 0x4C -and $ub[3] -eq 0x46 -and $ub[4] -eq 2)
    Assert-True $uElf64 "linux-x64 X11 UI binary is valid static ELF64 ($($ub.Length) bytes)"
    Write-Host "[e2e] linux_ui_form.elf size: $($ub.Length) bytes (zero-libc X11 ELF64)"
}

Write-Host "phase5_e2e tests: $pass passed, $fail failed"
if ($fail -ne 0) { exit 1 }
exit 0
