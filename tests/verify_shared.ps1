$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$cz = Join-Path $root 'build\cz.exe'
$tmp = Join-Path $root 'build\shared_lib_test'
New-Item -ItemType Directory -Force -Path $tmp | Out-Null

$pass = 0
$fail = 0
function Check([bool]$cond, [string]$msg) {
    if ($cond) { $script:pass++ }
    else { Write-Host "FAIL: $msg"; $script:fail++ }
}

function Read-U16([byte[]]$b, [int]$o) { [BitConverter]::ToUInt16($b, $o) }
function Read-U32([byte[]]$b, [int]$o) { [BitConverter]::ToUInt32($b, $o) }

try {
    $libCz = Join-Path $tmp 'mathlib.cz'
    @'
state g_bias: i32 = 10

fn private_helper(x: i32) -> i32 {
    return x * 2
}

fn cz_add_bias(a: i32, b: i32) -> i32 {
    return a + b + g_bias
}

fn cz_double_sum(a: i32, b: i32) -> i32 {
    return private_helper(a + b)
}

fn cz_ro_lookup(i: usize) -> u8 {
    var tbl: [10]u8 = [11, 22, 33, 44, 55, 66, 77, 88, 99, 123]
    if i >= tbl.len { return 0 }
    return tbl[i]
}

fn cz_write_seq(buf: *u8, n: usize) -> usize {
    var i: usize = 0
    while i < n {
        buf[i] = ((i * 3 + 7) & 0xFF) as u8
        i += 1
    }
    return n
}

fn cz_set_bias(v: i32) -> void {
    g_bias = v
}
'@ | Set-Content -Path $libCz -Encoding utf8

    # 1. Build all 8 native shared library targets
    $targets = @(
        @{ t='win-x64';     m='dll';   ext='.dll';   mach=0x8664; ch=0x2022 },
        @{ t='win-x86';     m='dll';   ext='.dll';   mach=0x014C; ch=0x2102 },
        @{ t='win-arm64';   m='dll';   ext='.dll';   mach=0xAA64; ch=0x2022 },
        @{ t='linux-x64';   m='so';    ext='.so';    em=62 },
        @{ t='linux-x86';   m='so';    ext='.so';    em=3 },
        @{ t='linux-arm64'; m='so';    ext='.so';    em=183 },
        @{ t='macos-x64';   m='dylib'; ext='.dylib'; cpu=0x01000007 },
        @{ t='macos-arm64'; m='dylib'; ext='.dylib'; cpu=0x0100000C }
    )
    foreach ($it in $targets) {
        $out = Join-Path $tmp "libmath_$($it.t)$($it.ext)"
        & $cz build $libCz "--target=$($it.t)" "--mode=$($it.m)" --opt=2 -o $out
        Check ($LASTEXITCODE -eq 0 -and (Test-Path $out)) "build shared $($it.t)"
        $bytes = [System.IO.File]::ReadAllBytes($out)
        if ($it.ext -eq '.dll') {
            $pe = Read-U32 $bytes 0x3C
            Check ((Read-U16 $bytes ($pe + 4)) -eq $it.mach) "$($it.t) PE machine"
            Check ((Read-U16 $bytes ($pe + 22)) -eq $it.ch) "$($it.t) PE IMAGE_FILE_DLL"
            $magic = Read-U16 $bytes ($pe + 24)
            $ddOff = $pe + 24 + $(if ($magic -eq 0x20B) { 112 } else { 96 })
            Check ((Read-U32 $bytes $ddOff) -gt 0 -and (Read-U32 $bytes ($ddOff + 4)) -gt 0) "$($it.t) Export Directory"
            $defFile = [System.IO.Path]::ChangeExtension($out, '.def')
            Check ((Test-Path $defFile) -and ((Get-Content $defFile -Raw) -match 'cz_add_bias')) "$($it.t) .def generated"
        } elseif ($it.ext -eq '.so') {
            Check ((Read-U16 $bytes 16) -eq 3) "$($it.t) ELF ET_DYN"
            Check ((Read-U16 $bytes 18) -eq $it.em) "$($it.t) ELF e_machine"
        } else {
            Check ((Read-U32 $bytes 0) -eq [uint32]4277009103) "$($it.t) MH_MAGIC_64"
            Check ((Read-U32 $bytes 4) -eq $it.cpu) "$($it.t) Mach-O cpu"
            Check ((Read-U32 $bytes 12) -eq 6) "$($it.t) Mach-O MH_DYLIB"
        }
    }

    # 2. Filtered --exports DLL and invalid --exports rejection
    $filtDll = Join-Path $tmp 'filtered.dll'
    & $cz build $libCz --target=win-x64 --mode=dll --exports=cz_add_bias,cz_ro_lookup --opt=2 -o $filtDll
    Check ($LASTEXITCODE -eq 0 -and (Test-Path $filtDll)) 'filtered win-x64 dll build'
    $filtDef = Get-Content ([System.IO.Path]::ChangeExtension($filtDll, '.def')) -Raw
    Check (($filtDef -match 'cz_add_bias') -and ($filtDef -match 'cz_ro_lookup') -and ($filtDef -notmatch 'cz_double_sum')) 'filtered .def exact exports'
    $badDll = Join-Path $tmp 'bad.dll'
    $null = & $cz build $libCz --target=win-x64 --mode=dll --exports=missing_sym -o $badDll 2>&1
    Check ($LASTEXITCODE -ne 0) 'invalid --exports rejected'

    # 3. Live LoadLibraryA + GetProcAddress verification (win-x64 and WOW64 win-x86)
    $zig = Get-Command zig -ErrorAction SilentlyContinue | Select-Object -First 1 -ExpandProperty Source
    if (-not $zig -and (Test-Path 'C:\zig-x86_64-windows-0.17.1\zig.exe')) { $zig = 'C:\zig-x86_64-windows-0.17.1\zig.exe' }
    if ($zig) {
        $hostC = Join-Path $tmp 'host_win.c'
        @'
#include <windows.h>
#include <stdio.h>
#include <stddef.h>
typedef int (*add_fn)(int, int);
typedef unsigned char (*lu_fn)(size_t);
typedef size_t (*ws_fn)(unsigned char *, size_t);
typedef void (*sb_fn)(int);
int main(int argc, char **argv) {
    HMODULE h = LoadLibraryA(argv[1]);
    if (!h) return 1;
    add_fn f_add = (add_fn)GetProcAddress(h, "cz_add_bias");
    add_fn f_dbl = (add_fn)GetProcAddress(h, "cz_double_sum");
    lu_fn  f_lu  = (lu_fn)GetProcAddress(h, "cz_ro_lookup");
    ws_fn  f_ws  = (ws_fn)GetProcAddress(h, "cz_write_seq");
    sb_fn  f_sb  = (sb_fn)GetProcAddress(h, "cz_set_bias");
    if (!f_add || !f_dbl || !f_lu || !f_ws || !f_sb) return 2;
    unsigned char buf[16];
    if (f_add(3, 4) != 17 || f_dbl(5, 6) != 22 || f_lu(9) != 123 || f_ws(buf, 16) != 16 || buf[5] != 22) return 3;
    f_sb(100);
    if (f_add(1, 2) != 103) return 4;
    FreeLibrary(h);
    if (argc >= 3) {
        HMODULE hf = LoadLibraryA(argv[2]);
        if (!hf) return 5;
        if (!GetProcAddress(hf, "cz_add_bias") || !GetProcAddress(hf, "cz_ro_lookup")) return 6;
        if (GetProcAddress(hf, "cz_double_sum") != NULL) return 7;
        FreeLibrary(hf);
    }
    return 0;
}
'@ | Set-Content -Path $hostC -Encoding utf8
        $host64 = Join-Path $tmp 'host_win64.exe'
        & $zig cc -O1 $hostC -o $host64
        Check ($LASTEXITCODE -eq 0) 'compile host_win64'
        & $host64 (Join-Path $tmp 'libmath_win-x64.dll') $filtDll
        Check ($LASTEXITCODE -eq 0) 'live LoadLibraryA win-x64 DLL'

        $filt32 = Join-Path $tmp 'filtered32.dll'
        & $cz build $libCz --target=win-x86 --mode=dll --exports=cz_add_bias,cz_ro_lookup --opt=2 -o $filt32
        $host32 = Join-Path $tmp 'host_win32.exe'
        & $zig cc -target x86-windows-gnu -O1 $hostC -o $host32
        Check ($LASTEXITCODE -eq 0) 'compile host_win32'
        & $host32 (Join-Path $tmp 'libmath_win-x86.dll') $filt32
        Check ($LASTEXITCODE -eq 0) 'live LoadLibraryA WOW64 win-x86 DLL'
    }

    # 4. Live dlopen + dlsym verification on WSL linux-x64
    $wTmp = (& wsl wslpath -u ($tmp -replace '\\','/')).Trim()
    $hostLnxC = Join-Path $tmp 'host_lnx.c'
    @'
#include <dlfcn.h>
#include <stddef.h>
int main(int argc, char **argv) {
    void *h = dlopen(argv[1], RTLD_NOW);
    if (!h) return 1;
    int (*f_add)(int,int) = dlsym(h, "cz_add_bias");
    int (*f_dbl)(int,int) = dlsym(h, "cz_double_sum");
    unsigned char (*f_lu)(size_t) = dlsym(h, "cz_ro_lookup");
    size_t (*f_ws)(unsigned char*, size_t) = dlsym(h, "cz_write_seq");
    void (*f_sb)(int) = dlsym(h, "cz_set_bias");
    if (!f_add || !f_dbl || !f_lu || !f_ws || !f_sb) return 2;
    unsigned char buf[16];
    if (f_add(3, 4) != 17 || f_dbl(5, 6) != 22 || f_lu(9) != 123 || f_ws(buf, 16) != 16 || buf[5] != 22) return 3;
    f_sb(100);
    if (f_add(1, 2) != 103) return 4;
    dlclose(h);
    return 0;
}
'@ | Set-Content -Path $hostLnxC -Encoding utf8
    & wsl sh -c "gcc -O1 '$wTmp/host_lnx.c' -ldl -o '$wTmp/host_lnx' && '$wTmp/host_lnx' '$wTmp/libmath_linux-x64.so'"
    Check ($LASTEXITCODE -eq 0) 'live dlopen linux-x64 .so'

    Write-Host "shared_lib tests: $pass passed, $fail failed"
    if ($fail -ne 0) { exit 1 }
} finally {
    Remove-Item $tmp -Recurse -Force -ErrorAction SilentlyContinue
}
