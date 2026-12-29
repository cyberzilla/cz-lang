$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
Push-Location $root
try {
    Write-Host "[CI] 1/5 Unsafe-C, atoi & LOC hygiene gates"
    $unsafe = Select-String -Path src/*/*.c,src/main.c -Pattern '\b(strcpy|strcat|sprintf|gets|strtok)\s*\('
    if ($unsafe) { throw "Unsafe C calls detected:`n$($unsafe | Out-String)" }
    $atois = Select-String -Path src/*/*.c,src/main.c -Pattern '\batoi\s*\('
    if ($atois) { throw "Unchecked atoi() calls detected:`n$($atois | Out-String)" }
    $oversize = Get-ChildItem -Recurse src -Include *.c | ForEach-Object {
        $n = (Get-Content $_.FullName).Count
        if ($n -gt 2200) { "$($_.FullName): $n LOC" }
    }
    if ($oversize) { throw "Oversized C files (>2200 LOC):`n$($oversize -join "`n")" }

    Write-Host "[CI] 2/5 Zig -Werror full build & test suite"
    & (Join-Path $root 'build.ps1') -Compiler zig -Test
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

    Write-Host "[CI] 3/5 MSVC /W4 /WX full build & test suite"
    & (Join-Path $root 'build.ps1') -Compiler msvc -Test
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

    Write-Host "[CI] 4/5 Linux GCC -std=c11 -Wall -Wextra -Wpedantic -Werror + ASan/LSan/UBSan"
    $wRoot = (& wsl wslpath -u ($root -replace '\\','/')).Trim()
    $bash = @"
set -e
cd '$wRoot'
gcc -std=c11 -O1 -g -Wall -Wextra -Wpedantic -Werror -fsanitize=address,undefined -fno-omit-frame-pointer -Isrc \
  src/common/*.c src/frontend/*.c src/ir/*.c src/backend/*.c src/driver/*.c src/main.c -lm -o /tmp/cz_ci_asan
ASAN_OPTIONS=detect_leaks=1 /tmp/cz_ci_asan test tests/golden
gcc -std=c11 -O1 -g -Wall -Wextra -Wpedantic -Werror -fsanitize=address,undefined -fno-omit-frame-pointer -Isrc \
  src/common/*.c src/frontend/*.c tests/test_fuzz.c -o /tmp/cz_ci_fuzz
ASAN_OPTIONS=detect_leaks=1 /tmp/cz_ci_fuzz
rm -f /tmp/cz_ci_asan /tmp/cz_ci_fuzz
"@
    ($bash -replace "`r","") | wsl bash -s
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

    Write-Host "[CI] 5/5 ALL CHECKS PASSED"
} finally {
    Pop-Location
}
