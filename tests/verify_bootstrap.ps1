$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$cz = Join-Path $root 'build/cz.exe'
$bootDir = Join-Path $root 'build/bootstrap'
New-Item -ItemType Directory -Force -Path $bootDir | Out-Null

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

$vcvars = 'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat'
if (-not (Test-Path $vcvars)) {
    Write-Host "SKIP: vcvars64.bat not found"
    exit 0
}

function Assemble-And-Link([string]$asmPath, [string]$objPath, [string]$exePath) {
    $cmd = "`"$vcvars`" >nul && ml64.exe /nologo /c /Fo`"$objPath`" `"$asmPath`" && link.exe /NOLOGO /BREPRO /ENTRY:_start /SUBSYSTEM:CONSOLE /NODEFAULTLIB /OUT:`"$exePath`" `"$objPath`" kernel32.lib"
    cmd.exe /c $cmd | Out-Host
    return ($LASTEXITCODE -eq 0 -and (Test-Path $exePath))
}

$bootSrc = Join-Path $root 'compiler/cz_bootstrap.cz'
$s1Exe = Join-Path $bootDir 'stage1.exe'
$s2Asm = Join-Path $bootDir 'stage2.asm'
$s2Obj = Join-Path $bootDir 'stage2.obj'
$s2Exe = Join-Path $bootDir 'stage2.exe'
$s3Asm = Join-Path $bootDir 'stage3.asm'
$s3Obj = Join-Path $bootDir 'stage3.obj'
$s3Exe = Join-Path $bootDir 'stage3.exe'

# Stage 0 (C11 cz.exe) -> Stage 1 (stage1.exe)
& $cz build $bootSrc "--out=$s1Exe"
Assert-True ($LASTEXITCODE -eq 0 -and (Test-Path $s1Exe)) 'stage0 (C11 cz.exe) builds stage1.exe from compiler/cz_bootstrap.cz'
if (-not (Test-Path $s1Exe)) {
    Write-Host "bootstrap tests: $pass passed, $fail failed"
    exit 1
}
Write-Host "[boot] stage1.exe size: $((Get-Item $s1Exe).Length) bytes"

Push-Location $root
try {
    # Stage 1 -> Stage 2 (stage1 compiles compiler/cz_bootstrap.cz!)
    $out2 = (& $s1Exe 'compiler/cz_bootstrap.cz' 'build/bootstrap/stage2.asm' | Out-String).Trim()
    $c2 = $LASTEXITCODE
    Assert-True ($c2 -eq 0 -and $out2 -match '^BOOT_OK:' -and (Test-Path $s2Asm)) "stage1 -> stage2.asm out='$out2' exit=$c2"
    if ($c2 -eq 0 -and (Test-Path $s2Asm)) {
        $lnk2 = Assemble-And-Link $s2Asm $s2Obj $s2Exe
        Assert-True $lnk2 'stage2.asm assembles & links cleanly with ml64 + link /BREPRO'
    }

    # Stage 2 -> Stage 3 (stage2 compiles compiler/cz_bootstrap.cz!)
    if (Test-Path $s2Exe) {
        Write-Host "[boot] stage2.exe size: $((Get-Item $s2Exe).Length) bytes"
        $out3 = (& $s2Exe 'compiler/cz_bootstrap.cz' 'build/bootstrap/stage3.asm' | Out-String).Trim()
        $c3 = $LASTEXITCODE
        Assert-True ($c3 -eq 0 -and $out3 -match '^BOOT_OK:' -and (Test-Path $s3Asm)) "stage2 -> stage3.asm out='$out3' exit=$c3"
        if ($c3 -eq 0 -and (Test-Path $s3Asm)) {
            $lnk3 = Assemble-And-Link $s3Asm $s3Obj $s3Exe
            Assert-True $lnk3 'stage3.asm assembles & links cleanly with ml64 + link /BREPRO'
        }
    }

    # Reproducible bootstrap proof: SHA-256(stage2) == SHA-256(stage3)
    if ((Test-Path $s2Asm) -and (Test-Path $s3Asm)) {
        $h2a = (Get-FileHash -Algorithm SHA256 $s2Asm).Hash
        $h3a = (Get-FileHash -Algorithm SHA256 $s3Asm).Hash
        Assert-True ($h2a -eq $h3a) "bit-for-bit asm match: SHA256(stage2.asm) == SHA256(stage3.asm) [$($h2a.Substring(0,16))...]"
        Write-Host "[boot] SHA256(stage2.asm) = $h2a"
        Write-Host "[boot] SHA256(stage3.asm) = $h3a"
    }
    if ((Test-Path $s2Exe) -and (Test-Path $s3Exe)) {
        $h2e = (Get-FileHash -Algorithm SHA256 $s2Exe).Hash
        $h3e = (Get-FileHash -Algorithm SHA256 $s3Exe).Hash
        Assert-True ($h2e -eq $h3e) "bit-for-bit exe match: SHA256(stage2.exe) == SHA256(stage3.exe) [$($h2e.Substring(0,16))...]"
        Write-Host "[boot] stage3.exe size: $((Get-Item $s3Exe).Length) bytes"
        Write-Host "[boot] SHA256(stage2.exe) = $h2e"
        Write-Host "[boot] SHA256(stage3.exe) = $h3e"
    }

    # Sanity check: stage3 compiles real program v1_in.cz -> SELF_IR_OK / exit 42
    $v1In = 'build/e2e/v1_in.cz'
    if ((Test-Path $s3Exe) -and (Test-Path $v1In)) {
        $s3pAsm = 'build/bootstrap/v1_by_s3.asm'
        $s3pObj = Join-Path $bootDir 'v1_by_s3.obj'
        $s3pExe = Join-Path $bootDir 'v1_by_s3.exe'
        $ov = (& $s3Exe $v1In $s3pAsm | Out-String).Trim()
        Assert-True ($LASTEXITCODE -eq 0 -and $ov -match '^BOOT_OK:') "stage3 compiles v1_in.cz -> out='$ov'"
        if (Assemble-And-Link (Join-Path $root $s3pAsm) $s3pObj $s3pExe) {
            $pout = (& $s3pExe | Out-String).Trim()
            $pc = $LASTEXITCODE
            Assert-True ($pc -eq 42 -and $pout -eq 'SELF_IR_OK') "stage3-built v1_by_s3.exe out='$pout' exit=$pc (expected SELF_IR_OK / 42)"
        }
    }

    # Verify bitwise + for..in + enum + match + LIFO defer parity in stage3
    if (Test-Path $s3Exe) {
        $bwIn = 'build/bootstrap/bw_test.cz'
        @'
enum Mode {
    Idle,
    Run,
    Stop
}

fn check_defer(out: *i32) -> i32 {
    defer { *out = (*out * 10) + 2 }
    defer { *out = (*out * 10) + 1 }
    *out = 3
    return 7
}

fn fp_calc(x: f64, y: f64) -> f64 {
    return (x * y) + 2.5
}

fn main() -> i32 {
    let a: u32 = (3 << 4) | 0x05
    let b: u32 = (a ^ 0xFF) & 0xFF
    let c: u32 = (~(0 as u32)) & 0x0F
    let d: u32 = (a >> 2) + c
    var total: i32 = 0
    for i in 1..6 {
        match i {
            3 => { total += 10 }
            _ => { total += i }
        }
    }
    var mval: i32 = 0
    match Mode.Run {
        Mode.Idle => { mval = 1 }
        Mode.Run => { mval = 2 }
        Mode.Stop => { mval = 3 }
    }
    var order: i32 = 0
    let rv = check_defer(&order)
    let fr: f64 = fp_calc(3.5, 4.0)
    var fok: i32 = 0
    if fr > 16.4 && fr < 16.6 && (fr as i32) == 16 && (-0.5 < 0.0) { fok = 1 }
    // Expect: *out=3 -> defer#2 => 31 -> defer#1 => 312, rv=7, mval=2, fok=1
    return ((b - 202 + d - 28) as i32) + (total - 22) + (mval - 2) + (order - 312) + (rv - 7) + (fok - 1)
}
'@ | Set-Content -Path $bwIn -Encoding utf8NoBOM
        $bwAsm = 'build/bootstrap/bw_test.asm'
        $bwObj = Join-Path $bootDir 'bw_test.obj'
        $bwExe = Join-Path $bootDir 'bw_test.exe'
        $ob = (& $s3Exe $bwIn $bwAsm | Out-String).Trim()
        Assert-True ($LASTEXITCODE -eq 0 -and $ob -match '^BOOT_OK:') "stage3 compiles bitwise+for+enum+match+defer+f64 test -> out='$ob'"
        if (Assemble-And-Link (Join-Path $root $bwAsm) $bwObj $bwExe) {
            & $bwExe
            $brc = $LASTEXITCODE
            Assert-True ($brc -eq 0) "stage3-built bw_test.exe exit=$brc (expected 0)"
        }

        # Verify payload enum (unit + 1-payload + 2-payload + match destructuring) in stage3
        $peIn = 'build/bootstrap/pay_enum.cz'
        @'
enum Val {
    Empty,
    Num(i32),
    Pair(i32, i64)
}

fn eval_val(v: *Val) -> i64 {
    match *v {
        Val.Empty => { return 0 }
        Val.Num(x) => { return x as i64 }
        Val.Pair(a, b) => { return (a as i64) + b }
    }
    return -1
}

fn main() -> i32 {
    let v0 = Val.Empty
    let v1 = Val.Num(42)
    let v2 = Val.Pair(10, 32)
    var total: i64 = 0
    total += eval_val(&v0)
    total += eval_val(&v1)
    total += eval_val(&v2)
    if total == 84 { return 0 }
    return 1
}
'@ | Set-Content -Path $peIn -Encoding utf8NoBOM
        $peAsm = 'build/bootstrap/pay_enum.asm'
        $peObj = Join-Path $bootDir 'pay_enum.obj'
        $peExe = Join-Path $bootDir 'pay_enum.exe'
        $ope = (& $s3Exe $peIn $peAsm | Out-String).Trim()
        Assert-True ($LASTEXITCODE -eq 0 -and $ope -match '^BOOT_OK:') "stage3 compiles payload enum test -> out='$ope'"
        if (Assemble-And-Link (Join-Path $root $peAsm) $peObj $peExe) {
            & $peExe
            $prc = $LASTEXITCODE
            Assert-True ($prc -eq 0) "stage3-built pay_enum.exe exit=$prc (expected 0)"
        }

        # Verify *.czi declarative validation in stage3 (positive + CZ013 + CZ041)
        $cziAsm = 'build/bootstrap/czi_ok.asm'
        $oc1 = (& $s3Exe 'examples/ui_counter/main.czi' $cziAsm | Out-String).Trim()
        Assert-True ($LASTEXITCODE -eq 0 -and $oc1 -match '^BOOT_CZI_OK:win=1,nodes=') "stage3 validates ui_counter/main.czi out='$oc1'"
        $oc2 = (& $s3Exe 'examples/ui_form/main.czi' $cziAsm | Out-String).Trim()
        Assert-True ($LASTEXITCODE -eq 0 -and $oc2 -match '^BOOT_CZI_OK:win=1,nodes=') "stage3 validates ui_form/main.czi out='$oc2'"

        $cziImp = 'build/bootstrap/czi_bad_imp.czi'
        "window Bad(title: `"x`") {`n  fn nope() {}`n}`n" | Set-Content -Path $cziImp -Encoding utf8NoBOM
        $oImp = (& $s3Exe $cziImp $cziAsm | Out-String).Trim()
        Assert-True ($LASTEXITCODE -eq 5 -and $oImp -match 'CZ013') "stage3 rejects imperative .czi with CZ013 out='$oImp'"

        $cziDup = 'build/bootstrap/czi_bad_dup.czi'
        "window Dup(title: `"x`") {`n  label(id: same, text: `"a`")`n  button(id: same, text: `"b`")`n}`n" | Set-Content -Path $cziDup -Encoding utf8NoBOM
        $oDup = (& $s3Exe $cziDup $cziAsm | Out-String).Trim()
        Assert-True ($LASTEXITCODE -eq 5 -and $oDup -match 'CZ041') "stage3 rejects duplicate id .czi with CZ041 out='$oDup'"

        # Verify v2.6.0 zero-tool direct PE64 self-hosting (no ml64 / link!)
        $s2Pe = Join-Path $bootDir 'stage2_direct.exe'
        $s3Pe = Join-Path $bootDir 'stage3_direct.exe'
        $op2 = (& $s1Exe 'compiler/cz_bootstrap.cz' 'build/bootstrap/stage2_direct.exe' | Out-String).Trim()
        Assert-True ($LASTEXITCODE -eq 0 -and $op2 -match '^BOOT_PE_OK:' -and (Test-Path $s2Pe)) "stage1 -> stage2_direct.exe (zero-tool PE64) out='$op2'"
        if (Test-Path $s2Pe) {
            $op3 = (& $s2Pe 'compiler/cz_bootstrap.cz' 'build/bootstrap/stage3_direct.exe' | Out-String).Trim()
            Assert-True ($LASTEXITCODE -eq 0 -and $op3 -match '^BOOT_PE_OK:' -and (Test-Path $s3Pe)) "stage2_direct -> stage3_direct.exe (zero-tool PE64) out='$op3'"
            if (Test-Path $s3Pe) {
                $hp2 = (Get-FileHash -Algorithm SHA256 $s2Pe).Hash
                $hp3 = (Get-FileHash -Algorithm SHA256 $s3Pe).Hash
                Assert-True ($hp2 -eq $hp3) "zero-tool PE64 bit-for-bit match: SHA256(stage2_direct) == SHA256(stage3_direct) [$($hp2.Substring(0,16))...]"
                $pePay = Join-Path $bootDir 'pay_direct.exe'
                $opp = (& $s3Pe $peIn 'build/bootstrap/pay_direct.exe' | Out-String).Trim()
                Assert-True ($LASTEXITCODE -eq 0 -and $opp -match '^BOOT_PE_OK:' -and (Test-Path $pePay)) "stage3_direct builds pay_direct.exe out='$opp'"
                if (Test-Path $pePay) {
                    & $pePay
                    Assert-True ($LASTEXITCODE -eq 0) "stage3_direct-built pay_direct.exe exit=$LASTEXITCODE (expected 0)"
                }
            }
        }
    }
} finally {
    Pop-Location
}

Write-Host "bootstrap tests: $pass passed, $fail failed"
if ($fail -ne 0) { exit 1 }
exit 0
