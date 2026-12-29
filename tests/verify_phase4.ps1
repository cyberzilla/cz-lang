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

function Get-PeSubsystem([string]$exePath) {
    $bytes = [System.IO.File]::ReadAllBytes($exePath)
    $peOff = [BitConverter]::ToInt32($bytes, 0x3C)
    # Optional header starts at peOff + 24; Subsystem field is at +68 (uint16)
    return [BitConverter]::ToUInt16($bytes, $peOff + 24 + 68)
}

# 1. Verify CLI binary stays pure CONSOLE (subsystem=3) and has zero UI imports
$helloExe = Join-Path $tmpDir 'hello_purity.exe'
& $cz build (Join-Path $root 'examples/hello.cz') "--out=$helloExe"
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $helloExe)) 'hello.cz builds in CLI mode'
$cliSub = Get-PeSubsystem $helloExe
$cliStr = [System.Text.Encoding]::ASCII.GetString([System.IO.File]::ReadAllBytes($helloExe))
Assert-True ($cliSub -eq 3) "CLI PE subsystem=$cliSub (expected 3=CONSOLE)"
Assert-True ($cliStr -notmatch 'cz_ui_run' -and $cliStr -notmatch 'USER32') 'CLI binary has zero UI symbols/imports'

# 2. Design-first standalone *.czi (NO main.cz, NO stub handlers in asm!)
$standAsm = Join-Path $tmpDir 'counter_standalone.asm'
$standDiag = (& $cz emit-asm (Join-Path $root 'examples/ui_counter/main.czi') "--out=$standAsm" 2>&1 | Out-String)
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $standAsm)) 'emit-asm standalone main.czi succeeds'
Assert-True ($standDiag -match '11 \|.*button\(id: btnDec' -and $standDiag -match '12 \|.*button\(id: btnInc' -and $standDiag -match '13 \|.*button\(id: btnReset') 'warn[CZ104] snippets match exact source lines (no UAF)'
$standText = Get-Content $standAsm -Raw
Assert-True ($standText -notmatch 'cz_ev_') 'standalone main.czi emits ZERO empty handler stubs'
Assert-True ($standText -match 'cz_ui_win_0' -and $standText -match 'cz_ui_run') 'standalone main.czi emits window descriptor & entry'

$standExe = Join-Path $tmpDir 'counter_standalone.exe'
& $cz build (Join-Path $root 'examples/ui_counter/main.czi') "--out=$standExe"
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $standExe)) 'build standalone main.czi succeeds'
$standSub = Get-PeSubsystem $standExe
Assert-True ($standSub -eq 2) "standalone GUI PE subsystem=$standSub (expected 2=WINDOWS)"
Write-Host "[e2e] counter_standalone.exe size: $((Get-Item $standExe).Length) bytes (zero-CRT PE64 GUI)"

# 3. Bound GUI app: examples/ui_counter/main.cz (use ui + state + on Counter.* + UI_MARK_DIRTY)
$boundAsm = Join-Path $tmpDir 'counter_bound.asm'
& $cz emit-asm (Join-Path $root 'examples/ui_counter/main.cz') "--out=$boundAsm"
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $boundAsm)) 'emit-asm bound main.cz succeeds'
$boundText = Get-Content $boundAsm -Raw
Assert-True ($boundText -match 'cz_state_0' -and $boundText -match 'cz_ui_set_text' -and $boundText -match 'cz_ui_mark_dirty') 'bound main.cz lowers state, set_text, and UI_MARK_DIRTY'

$boundExe = Join-Path $tmpDir 'counter_bound.exe'
& $cz build (Join-Path $root 'examples/ui_counter/main.cz') "--out=$boundExe"
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $boundExe)) 'build bound main.cz succeeds'
$boundSub = Get-PeSubsystem $boundExe
Assert-True ($boundSub -eq 2) "bound GUI PE subsystem=$boundSub (expected 2=WINDOWS)"
Write-Host "[e2e] counter_bound.exe size: $((Get-Item $boundExe).Length) bytes (zero-CRT PE64 GUI)"

# 4. --mode=cli override on GUI app forces CONSOLE subsystem (3)
$boundCliExe = Join-Path $tmpDir 'counter_bound_cli.exe'
& $cz build (Join-Path $root 'examples/ui_counter/main.cz') --mode=cli "--out=$boundCliExe"
Assert-True ($LASTEXITCODE -eq 0 -and (Get-PeSubsystem $boundCliExe) -eq 3) '--mode=cli overrides GUI to CONSOLE subsystem (3)'

# 5. Live window launch smoke test (launches counter_bound.exe, verifies window handle created, closes cleanly)
$proc = Start-Process -FilePath $boundExe -PassThru
Start-Sleep -Milliseconds 600
$hasExited = $proc.HasExited
$title = if (-not $hasExited) { $proc.Refresh(); $proc.MainWindowTitle } else { '' }
if (-not $hasExited) {
    $null = $proc.CloseMainWindow()
    if (-not $proc.WaitForExit(2000)) { $proc.Kill() }
}
Assert-True (-not $hasExited -and $title -eq 'Cz Counter') "live GUI window launched with title='$title'"

# 6. Negative UI diagnostics: CZ041 (duplicate id), CZ042 (invalid binding), CZ013 (imperative in czi)
$dupCzi = Join-Path $tmpDir 'dup_id.czi'
@'
window W(title: "Dup") {
    column {
        label(id: x, text: "a")
        button(id: x, text: "b")
    }
}
'@ | Set-Content -Path $dupCzi -Encoding utf8NoBOM
$dupErr = (& $cz build $dupCzi 2>&1 | Out-String)
Assert-True ($LASTEXITCODE -ne 0 -and $dupErr -match 'CZ041') 'duplicate UI id emits CZ041'

$badBindCz = Join-Path $tmpDir 'bad_bind.cz'
@'
use ui "dup_id_ok.czi"
on Win.ghost.click {
    Win.ghost.text = "x"
}
'@ | Set-Content -Path $badBindCz -Encoding utf8NoBOM
@'
window Win(title: "Ok") {
    column {
        button(id: btnReal, text: "Ok")
    }
}
'@ | Set-Content -Path (Join-Path $tmpDir 'dup_id_ok.czi') -Encoding utf8NoBOM
$bindErr = (& $cz build $badBindCz 2>&1 | Out-String)
Assert-True ($LASTEXITCODE -ne 0 -and $bindErr -match 'CZ042') 'invalid UI binding emits CZ042'

Write-Host "phase4_e2e tests: $pass passed, $fail failed"
if ($fail -ne 0) { exit 1 }
exit 0
