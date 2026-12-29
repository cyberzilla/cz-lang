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

# 5. New widgets (`input` + `checkbox`) in both live preview and native zero-CRT PE64 GUI build
$pvFormOut = (& $cz preview (Join-Path $root 'examples/ui_form/main.cz') --headless-test 2>&1 | Out-String).Trim()
Assert-True ($LASTEXITCODE -eq 0 -and $pvFormOut -match 'PREVIEW_OK:nodes=8,handlers=3' -and $pvFormOut -match 'PREVIEW_WIDGET:lblStatus=Port dibersihkan') "cz preview ui_form (input+checkbox) out='$pvFormOut'"

$formExe = Join-Path $tmpDir 'device_form.exe'
& $cz build (Join-Path $root 'examples/ui_form/main.cz') "--out=$formExe"
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $formExe)) 'examples/ui_form/main.cz compiles to native PE64 GUI'

Write-Host "release_e2e tests: $pass passed, $fail failed"
if ($fail -ne 0) { exit 1 }
exit 0
