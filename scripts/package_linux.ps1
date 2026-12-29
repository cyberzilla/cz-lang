param([string]$Version = '2.7.0')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$dist = Join-Path $root 'dist'
New-Item -ItemType Directory -Force -Path $dist | Out-Null
$tarName = "cz-lang-v$Version-linux-x64.tar.gz"
$wRoot = (& wsl -d Ubuntu wslpath -a ($root -replace '\\', '/')).Trim()
& wsl -d Ubuntu bash -c "set -e && cd '$wRoot' && rm -rf /tmp/cz_pkg_lnx && mkdir -p /tmp/cz_pkg_lnx/cz-lang-v$Version-linux-x64/bin && gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -O2 -Isrc src/common/*.c src/frontend/*.c src/ir/*.c src/backend/*.c src/driver/*.c src/main.c -lm -o /tmp/cz_pkg_lnx/cz-lang-v$Version-linux-x64/bin/cz && cp -r docs examples std pal README.md CHANGELOG.md LICENSE /tmp/cz_pkg_lnx/cz-lang-v$Version-linux-x64/ && tar -czf '$wRoot/dist/$tarName' -C /tmp/cz_pkg_lnx cz-lang-v$Version-linux-x64 && /tmp/cz_pkg_lnx/cz-lang-v$Version-linux-x64/bin/cz --version && rm -rf /tmp/cz_pkg_lnx"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
$tp = Join-Path $dist $tarName
$hash = (Get-FileHash -Algorithm SHA256 $tp).Hash
Write-Host "[pkg-linux] Created: $tp ($((Get-Item $tp).Length) bytes)"
Write-Host "[pkg-linux] SHA256:  $hash"
