param([string]$Version = '3.5.0')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$dist = Join-Path $root 'dist'
New-Item -ItemType Directory -Force -Path $dist | Out-Null
$wRoot = (& wsl -d Ubuntu wslpath -a ($root -replace '\\', '/')).Trim()

# 1. linux-x64 (WSL gcc -Werror)
$x64Name = "cz-lang-v$Version-linux-x64.tar.gz"
& wsl -d Ubuntu bash -c "set -e && cd '$wRoot' && rm -rf /tmp/cz_pkg_x64 && mkdir -p /tmp/cz_pkg_x64/cz-lang-v$Version-linux-x64/bin && gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -O2 -Isrc src/common/*.c src/frontend/*.c src/ir/*.c src/backend/*.c src/driver/*.c src/main.c -lm -o /tmp/cz_pkg_x64/cz-lang-v$Version-linux-x64/bin/cz && cp -r docs editors examples std pal README.md CHANGELOG.md LICENSE /tmp/cz_pkg_x64/cz-lang-v$Version-linux-x64/ && tar -czf '$wRoot/dist/$x64Name' -C /tmp/cz_pkg_x64 cz-lang-v$Version-linux-x64 && /tmp/cz_pkg_x64/cz-lang-v$Version-linux-x64/bin/cz --version && rm -rf /tmp/cz_pkg_x64"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
$x64Path = Join-Path $dist $x64Name
$x64Hash = (Get-FileHash -Algorithm SHA256 $x64Path).Hash
Write-Host "[pkg-linux] Created: $x64Path ($((Get-Item $x64Path).Length) bytes)"
Write-Host "[pkg-linux] SHA256:  $x64Hash"

# 2. linux-arm64 (Zig cross-compile to aarch64-linux-musl + qemu-aarch64 smoke test)
$zig = 'C:\zig-x86_64-windows-0.17.1\zig.exe'
if (-not (Test-Path $zig)) { $zig = (Get-Command zig -ErrorAction Stop).Source }
$stageRoot = Join-Path $env:TEMP "cz_pkg_arm64"
$pkgDir = Join-Path $stageRoot "cz-lang-v$Version-linux-arm64"
if (Test-Path $stageRoot) { Remove-Item -Recurse -Force $stageRoot }
New-Item -ItemType Directory -Force -Path (Join-Path $pkgDir 'bin') | Out-Null
$srcs = @(
    Get-ChildItem (Join-Path $root 'src/common/*.c')
    Get-ChildItem (Join-Path $root 'src/frontend/*.c')
    Get-ChildItem (Join-Path $root 'src/ir/*.c')
    Get-ChildItem (Join-Path $root 'src/backend/*.c')
    Get-ChildItem (Join-Path $root 'src/driver/*.c')
    Get-Item (Join-Path $root 'src/main.c')
) | ForEach-Object { $_.FullName }
$arm64Bin = Join-Path $pkgDir 'bin/cz'
& $zig cc -target aarch64-linux-musl -std=c11 -Wall -Wextra -Wpedantic -Werror -O2 -I (Join-Path $root 'src') @srcs -lm -o $arm64Bin
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
foreach ($item in @('docs','editors','examples','std','pal','README.md','CHANGELOG.md','LICENSE')) {
    Copy-Item -Recurse -Force (Join-Path $root $item) (Join-Path $pkgDir $item)
}
$wStage = (& wsl -d Ubuntu wslpath -a ($stageRoot -replace '\\', '/')).Trim()
$a64Name = "cz-lang-v$Version-linux-arm64.tar.gz"
& wsl -d Ubuntu bash -c "set -e && chmod +x '$wStage/cz-lang-v$Version-linux-arm64/bin/cz' && qemu-aarch64 '$wStage/cz-lang-v$Version-linux-arm64/bin/cz' --version && tar -czf '$wRoot/dist/$a64Name' -C '$wStage' cz-lang-v$Version-linux-arm64"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Remove-Item -Recurse -Force $stageRoot
$a64Path = Join-Path $dist $a64Name
$a64Hash = (Get-FileHash -Algorithm SHA256 $a64Path).Hash
Write-Host "[pkg-linux] Created: $a64Path ($((Get-Item $a64Path).Length) bytes)"
Write-Host "[pkg-linux] SHA256:  $a64Hash"
