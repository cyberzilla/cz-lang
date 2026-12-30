param(
    [ValidateSet('auto', 'zig', 'msvc')]
    [string]$Compiler = 'msvc',
    [string]$Version = '3.5.0',
    [switch]$SkipSmokeTest
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$pkgName = "cz-lang-v$Version-win-x64"
$distRoot = Join-Path $root 'dist'
$stageDir = Join-Path $distRoot $pkgName
$zipPath = Join-Path $distRoot "$pkgName.zip"
$sumPath = Join-Path $distRoot 'SHA256SUMS.txt'

Write-Host "[pkg] Building Cz-lang v$Version ($Compiler)..."
& (Join-Path $root 'build.ps1') -Compiler $Compiler
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

if (Test-Path $stageDir) { Remove-Item -Recurse -Force $stageDir }
if (Test-Path $zipPath)  { Remove-Item -Force $zipPath }
New-Item -ItemType Directory -Force -Path (Join-Path $stageDir 'bin') | Out-Null
New-Item -ItemType Directory -Force -Path (Join-Path $stageDir 'lib') | Out-Null

# Core toolchain binaries
Copy-Item (Join-Path $root 'build/cz.exe') (Join-Path $stageDir 'bin/cz.exe') -Force
Copy-Item (Join-Path $root 'build/cz_ui_win.obj') (Join-Path $stageDir 'lib/cz_ui_win.obj') -Force

# Standard library, PAL shims, docs, examples, and release metadata
Copy-Item -Recurse (Join-Path $root 'std') (Join-Path $stageDir 'std')
Copy-Item -Recurse (Join-Path $root 'pal') (Join-Path $stageDir 'pal')
Copy-Item -Recurse (Join-Path $root 'docs') (Join-Path $stageDir 'docs')
Copy-Item -Recurse (Join-Path $root 'examples') (Join-Path $stageDir 'examples')
Copy-Item -Recurse (Join-Path $root 'editors') (Join-Path $stageDir 'editors')
Copy-Item (Join-Path $root 'README.md') (Join-Path $stageDir 'README.md') -Force
Copy-Item (Join-Path $root 'CHANGELOG.md') (Join-Path $stageDir 'CHANGELOG.md') -Force
Copy-Item (Join-Path $root 'LICENSE') (Join-Path $stageDir 'LICENSE') -Force

Compress-Archive -Path $stageDir -DestinationPath $zipPath -CompressionLevel Optimal
$zipHash = (Get-FileHash -Algorithm SHA256 $zipPath).Hash
$exeHash = (Get-FileHash -Algorithm SHA256 (Join-Path $stageDir 'bin/cz.exe')).Hash
@(
    "$zipHash  $pkgName.zip"
    "$exeHash  $pkgName/bin/cz.exe"
) | Set-Content -Path $sumPath -Encoding ascii

Write-Host "[pkg] Created: $zipPath ($((Get-Item $zipPath).Length) bytes)"
Write-Host "[pkg] SHA256:  $zipHash"

if (-not $SkipSmokeTest) {
    $smokeRoot = Join-Path ([System.IO.Path]::GetTempPath()) "cz_smoke_$Version"
    if (Test-Path $smokeRoot) { Remove-Item -Recurse -Force $smokeRoot }
    New-Item -ItemType Directory -Force -Path $smokeRoot | Out-Null
    try {
        Expand-Archive -Path $zipPath -DestinationPath $smokeRoot -Force
        $relCz = Join-Path $smokeRoot "$pkgName/bin/cz.exe"
        $demoDir = Join-Path $smokeRoot 'demo_proj'

        # 1. Version check
        $ver = (& $relCz --version | Out-String).Trim()
        if ($LASTEXITCODE -ne 0 -or $ver -ne "cz $Version") {
            throw "Relocated cz --version gagal: '$ver'"
        }

        # 2. Scaffold & run project from outside repo (tests exe-relative std/ resolution)
        & $relCz init $demoDir
        if ($LASTEXITCODE -ne 0) { throw 'cz init gagal pada paket terelokasi' }
        Push-Location $demoDir
        try {
            $dout = (& $relCz run | Out-String).Trim()
            if ($LASTEXITCODE -ne 0 -or $dout -notmatch 'Halo dari proyek Cz-lang!') {
                throw "cz run (cz.toml) gagal: out='$dout' rc=$LASTEXITCODE"
            }
        } finally {
            Pop-Location
        }

        # 3. Standalone *.czi GUI build (tests exe-relative lib/cz_ui_win.obj)
        $guiExe = Join-Path $smokeRoot 'counter_smoke.exe'
        $cziSrc = Join-Path $smokeRoot "$pkgName/examples/ui_counter/main.czi"
        & $relCz build $cziSrc "--out=$guiExe" | Out-Null
        if ($LASTEXITCODE -ne 0 -or -not (Test-Path $guiExe)) {
            throw 'Build *.czi GUI gagal pada paket terelokasi'
        }

        # 4. Cross-compile linux-x64 & linux-arm64 (tests exe-relative std/ + pal/linux/*.S)
        $demoMain = Join-Path $demoDir 'main.cz'
        $lnxExe = Join-Path $smokeRoot 'demo_x64.elf'
        $armExe = Join-Path $smokeRoot 'demo_arm64.elf'
        & $relCz build $demoMain --target=linux-x64 "--out=$lnxExe"
        if ($LASTEXITCODE -ne 0 -or -not (Test-Path $lnxExe)) { throw 'Cross-compile linux-x64 gagal dari paket' }
        & $relCz build $demoMain --target=linux-arm64 "--out=$armExe"
        if ($LASTEXITCODE -ne 0 -or -not (Test-Path $armExe)) { throw 'Cross-compile linux-arm64 gagal dari paket' }

        Write-Host "[pkg] Relocated package smoke test PASSED (init+run+GUI+linux-x64+linux-arm64)!"
    } finally {
        if (Test-Path $smokeRoot) { Remove-Item -Recurse -Force $smokeRoot }
    }
}
exit 0
