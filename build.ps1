param(
    [ValidateSet('auto', 'zig', 'msvc')]
    [string]$Compiler = 'auto',
    [switch]$Test
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$buildDir = Join-Path $root 'build'
New-Item -ItemType Directory -Force -Path $buildDir | Out-Null

$coreSources = @(
    'src/common/arena.c',
    'src/common/str.c',
    'src/common/diag.c',
    'src/frontend/lexer.c',
    'src/frontend/czi_parser.c',
    'src/frontend/parser.c',
    'src/frontend/parser_expr.c',
    'src/frontend/lower_v2.c',
    'src/frontend/sema.c',
    'src/frontend/sema_expr.c',
    'src/ir/ir_gen.c',
    'src/ir/ir_opt.c',
    'src/backend/regalloc.c',
    'src/backend/emit_x64_win.c',
    'src/backend/emit_x64_linux.c',
    'src/backend/emit_arm64.c',
    'src/backend/direct_buf.c',
    'src/backend/direct_x64_asm.c',
    'src/backend/direct_ui_layout.c',
    'src/backend/direct_rsrc.c',
    'src/backend/direct_pdb.c',
    'src/backend/direct_elf_dyn.c',
    'src/backend/direct_shared.c',
    'src/backend/direct_pe64.c',
    'src/backend/direct_x86.c',
    'src/backend/direct_pe32.c',
    'src/backend/direct_elf_x64.c',
    'src/backend/direct_elf_x64_cairo.c',
    'src/backend/direct_elf_x86.c',
    'src/backend/direct_elf_x86_cairo.c',
    'src/backend/direct_elf_arm64.c',
    'src/backend/direct_a64_ui.c',
    'src/backend/direct_elf_arm64_cairo.c',
    'src/backend/direct_pe_arm64.c',
    'src/backend/direct_macho_x64.c',
    'src/backend/direct_macho_arm64.c',
    'src/backend/direct_wasm32.c',
    'src/backend/direct_wasm32_bindgen.c',
    'src/driver/build.c',
    'src/driver/preview.c',
    'src/driver/preview_linux.c',
    'src/driver/design.c',
    'src/driver/lsp.c',
    'src/driver/fmt.c',
    'src/driver/pkg.c',
    'src/driver/tools_extra.c'
) | ForEach-Object { Join-Path $root $_ }

function Find-Zig {
    $cmd = Get-Command zig -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    $known = 'C:\zig-x86_64-windows-0.17.1\zig.exe'
    if (Test-Path $known) { return $known }
    return $null
}

function Find-MsvcEnv {
    $vcvars = 'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat'
    if (Test-Path $vcvars) { return $vcvars }
    return $null
}

if ($Compiler -eq 'auto') {
    if (Find-Zig) {
        $Compiler = 'zig'
    } elseif (Find-MsvcEnv) {
        $Compiler = 'msvc'
    } else {
        throw 'Tidak ditemukan compiler C11 (zig atau MSVC BuildTools).'
    }
}

$targets = @(
    @{ Name = 'cz'; Src = (Join-Path $root 'src/main.c'); IsTest = $false },
    @{ Name = 'test_phase1_s1'; Src = (Join-Path $root 'tests/test_phase1_s1.c'); IsTest = $true },
    @{ Name = 'test_phase1_s2'; Src = (Join-Path $root 'tests/test_phase1_s2.c'); IsTest = $true }
)

Write-Host "[cz-build] Compiler: $Compiler"

# Build zero-CRT Win32 native UI runtime object (pal/win/cz_ui_win.c -> build/cz_ui_win.obj)
$uiSrc = Join-Path $root 'pal/win/cz_ui_win.c'
$uiObj = Join-Path $buildDir 'cz_ui_win.obj'
if ($Compiler -eq 'zig') {
    $zig = Find-Zig
    if (-not $zig) { throw 'zig.exe tidak ditemukan.' }
    & $zig cc -std=c11 -O2 -ffreestanding -fno-stack-protector -mno-stack-arg-probe -c $uiSrc -o $uiObj
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
} else {
    $vcvars = Find-MsvcEnv
    if (-not $vcvars) { throw 'vcvars64.bat tidak ditemukan.' }
    $uiCmd = "`"$vcvars`" >nul && cl.exe /nologo /std:c11 /O2 /GS- /Zl /c /Fo`"$uiObj`" `"$uiSrc`""
    cmd.exe /c $uiCmd
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}
Write-Host "[cz-build] Built: $uiObj"

foreach ($t in $targets) {
    $outExe = Join-Path $buildDir "$($t.Name).exe"
    if ($Compiler -eq 'zig') {
        $zig = Find-Zig
        if (-not $zig) { throw 'zig.exe tidak ditemukan.' }
        $zigArgs = @(
            'cc', '-std=c11', '-O2', '-g',
            '-Wall', '-Wextra', '-Wpedantic', '-Werror',
            '-I', (Join-Path $root 'src'),
            '-o', $outExe
        ) + $coreSources + @($t.Src) + @('-luser32', '-lgdi32', '-lws2_32')
        & $zig @zigArgs
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    } else {
        $vcvars = Find-MsvcEnv
        if (-not $vcvars) { throw 'vcvars64.bat tidak ditemukan.' }
        $srcList = (($coreSources + @($t.Src)) | ForEach-Object { "`"$_`"" }) -join ' '
        $cmdLine = "`"$vcvars`" >nul && cl.exe /nologo /std:c11 /O2 /W4 /WX /I`"$root\src`" /Fe:`"$outExe`" /Fo:`"$buildDir\\`" $srcList /link user32.lib gdi32.lib ws2_32.lib"
        cmd.exe /c $cmdLine
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    }
    Write-Host "[cz-build] Built: $outExe"
    if ($Test -and $t.IsTest) {
        Push-Location $root
        try {
            & $outExe
            if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        } finally {
            Pop-Location
        }
    }
}

if ($Test) {
    & (Join-Path $root 'tests/verify_phase1.ps1')
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    & (Join-Path $root 'tests/verify_phase2_1.ps1')
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    & (Join-Path $root 'tests/verify_phase2_2.ps1')
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    & (Join-Path $root 'tests/verify_phase3.ps1')
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    & (Join-Path $root 'tests/verify_phase4.ps1')
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    & (Join-Path $root 'tests/verify_phase5.ps1')
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    & (Join-Path $root 'tests/verify_phase6.ps1')
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    & (Join-Path $root 'tests/verify_bootstrap.ps1')
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    & (Join-Path $root 'tests/verify_arm64.ps1')
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    & (Join-Path $root 'tests/verify_release.ps1')
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    & (Join-Path $root 'tests/verify_shared.ps1')
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    Push-Location $root
    try {
        & (Join-Path $buildDir 'cz.exe') test tests/golden
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    } finally {
        Pop-Location
    }
}
