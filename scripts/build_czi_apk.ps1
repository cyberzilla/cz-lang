param(
    [Parameter(Mandatory=$true)][string]$InputFile,
    [Parameter(Mandatory=$true)][string]$OutApk,
    [ValidateSet('arm64-v8a', 'x86_64', 'both')][string]$Abi = 'arm64-v8a',
    [string]$Label = 'Cz App',
    [string]$Package = 'com.czlang.cziapp',
    [string]$LibName = 'czapp',
    [switch]$CompressLibs
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$cz = Join-Path $root 'build/cz.exe'
if (-not (Test-Path $cz)) { throw "cz.exe not found at $cz; run build.ps1 first." }

$sdk = Join-Path $env:LOCALAPPDATA 'Android/Sdk'
if (-not (Test-Path $sdk)) { throw "Android SDK not found at $sdk" }
$btDir = Get-ChildItem (Join-Path $sdk 'build-tools') -Directory | Sort-Object Name -Descending | Select-Object -First 1
$plDir = Get-ChildItem (Join-Path $sdk 'platforms') -Directory | Where-Object { Test-Path (Join-Path $_.FullName 'android.jar') } | Sort-Object Name -Descending | Select-Object -First 1
if (-not $btDir -or -not $plDir) { throw 'Android build-tools or android.jar not found.' }

$aapt2 = Join-Path $btDir.FullName 'aapt2.exe'
$d8 = Join-Path $btDir.FullName 'd8.bat'
$zipalign = Join-Path $btDir.FullName 'zipalign.exe'
$apksigner = Join-Path $btDir.FullName 'apksigner.bat'
$androidJar = Join-Path $plDir.FullName 'android.jar'
$apiLevel = ($plDir.Name -replace 'android-', '') -replace '\..*$', ''

$jbr = 'C:\Program Files\Android\Android Studio\jbr'
if (Test-Path (Join-Path $jbr 'bin/javac.exe')) {
    $env:JAVA_HOME = $jbr
    $env:PATH = (Join-Path $jbr 'bin') + ';' + $env:PATH
}
$javac = if (Test-Path (Join-Path $jbr 'bin/javac.exe')) { Join-Path $jbr 'bin/javac.exe' } else { (Get-Command javac).Source }
$keytool = if (Test-Path (Join-Path $jbr 'bin/keytool.exe')) { Join-Path $jbr 'bin/keytool.exe' } else { (Get-Command keytool).Source }

$absInput = (Resolve-Path $InputFile).Path
$absOut = [System.IO.Path]::GetFullPath($OutApk)
$work = Join-Path $root 'build/_czi_apk_work'
if (Test-Path $work) { Remove-Item -Recurse -Force $work }
New-Item -ItemType Directory -Force -Path $work | Out-Null

try {
    # 1. Emit embedded generic CzHost Java sources from cz.exe (zero local Java needed)
    $hostSrc = Join-Path $work 'src'
    $clsDir = Join-Path $work 'classes'
    $dexDir = Join-Path $work 'dex'
    $libDir = Join-Path $work 'lib'
    New-Item -ItemType Directory -Force -Path $hostSrc, $clsDir, $dexDir, $libDir | Out-Null

    & $cz emit-android-host -o $hostSrc
    if ($LASTEXITCODE -ne 0) { throw "cz emit-android-host failed ($LASTEXITCODE)" }

    # 2. Compile .czi / .cz -> native .so for requested ABI(s)
    $abis = if ($Abi -eq 'both') { @('arm64-v8a', 'x86_64') } else { @($Abi) }
    foreach ($a in $abis) {
        $target = if ($a -eq 'arm64-v8a') { 'android-arm64' } else { 'android-x64' }
        $abiOut = Join-Path $libDir $a
        New-Item -ItemType Directory -Force -Path $abiOut | Out-Null
        $soPath = Join-Path $abiOut "lib${LibName}.so"
        & $cz build $absInput --target=$target --mode=so -o $soPath
        if ($LASTEXITCODE -ne 0) { throw "cz build failed for $target ($LASTEXITCODE)" }
    }

    # 3. Compile CzHost Java -> bytecode -> classes.dex
    $javaFiles = Get-ChildItem (Join-Path $hostSrc 'com/czlang/host') -Filter '*.java' | ForEach-Object { $_.FullName }
    & $javac --release 11 -cp $androidJar -d $clsDir @javaFiles
    if ($LASTEXITCODE -ne 0) { throw "javac failed ($LASTEXITCODE)" }

    $classFiles = Get-ChildItem $clsDir -Recurse -Filter '*.class' | ForEach-Object { $_.FullName }
    & $d8 --min-api 24 --lib $androidJar --output $dexDir @classFiles
    if ($LASTEXITCODE -ne 0) { throw "d8 failed ($LASTEXITCODE)" }

    # 4. Generate AndroidManifest.xml launching generic CzCziActivity
    $extractNative = if ($CompressLibs) { 'true' } else { 'false' }
    $manifest = @"
<?xml version="1.0" encoding="utf-8"?>
<manifest xmlns:android="http://schemas.android.com/apk/res/android"
    package="$Package"
    android:versionCode="1"
    android:versionName="1.0">
    <uses-sdk android:minSdkVersion="24" android:targetSdkVersion="$apiLevel" />
    <application
        android:label="$Label"
        android:extractNativeLibs="$extractNative"
        android:allowBackup="false">
        <activity
            android:name="com.czlang.host.CzCziActivity"
            android:exported="true"
            android:configChanges="orientation|screenSize|keyboardHidden">
            <meta-data android:name="cz.lib" android:value="$LibName" />
            <intent-filter>
                <action android:name="android.intent.action.MAIN" />
                <category android:name="android.intent.category.LAUNCHER" />
            </intent-filter>
        </activity>
    </application>
</manifest>
"@
    $manifestPath = Join-Path $work 'AndroidManifest.xml'
    [System.IO.File]::WriteAllText($manifestPath, $manifest, (New-Object System.Text.UTF8Encoding($false)))

    # 5. Link base APK with aapt2
    $unsignedApk = Join-Path $work 'unsigned.apk'
    & $aapt2 link -o $unsignedApk -I $androidJar --manifest $manifestPath --auto-add-overlay
    if ($LASTEXITCODE -ne 0) { throw "aapt2 link failed ($LASTEXITCODE)" }

    # 6. Pack classes.dex + lib/<abi>/lib<name>.so using Python zipfile (page-aligned ready)
    $pyPack = Join-Path $work 'pack.py'
    $compressFlag = if ($CompressLibs) { '1' } else { '0' }
    @"
import os, sys, zipfile
apk, dex, libdir, comp = sys.argv[1], sys.argv[2], sys.argv[3], int(sys.argv[4])
with zipfile.ZipFile(apk, 'a') as z:
    z.write(dex, 'classes.dex', compress_type=zipfile.ZIP_DEFLATED)
    for root, _, files in os.walk(libdir):
        for fn in sorted(files):
            fp = os.path.join(root, fn)
            arc = 'lib/' + os.path.relpath(fp, libdir).replace(chr(92), '/')
            ct = zipfile.ZIP_DEFLATED if comp else zipfile.ZIP_STORED
            z.write(fp, arc, compress_type=ct)
"@ | Set-Content -Path $pyPack -Encoding ascii
    & python $pyPack $unsignedApk (Join-Path $dexDir 'classes.dex') $libDir $compressFlag
    if ($LASTEXITCODE -ne 0) { throw "pack.py failed ($LASTEXITCODE)" }

    # 7. Align (16 KB page alignment for Android 15/16) & Sign (v2/v3)
    $alignedApk = Join-Path $work 'aligned.apk'
    & $zipalign -f -P 16 4 $unsignedApk $alignedApk
    if ($LASTEXITCODE -ne 0) { throw "zipalign failed ($LASTEXITCODE)" }

    $keystore = Join-Path $root 'build/_cz_debug.jks'
    if (-not (Test-Path $keystore)) {
        & $keytool -genkeypair -v -keystore $keystore -storepass android -alias czdebug -keypass android -keyalg RSA -keysize 2048 -validity 10000 -dname 'CN=CzLang,O=Cyberzilla,C=ID' | Out-Null
        if ($LASTEXITCODE -ne 0) { throw "keytool failed ($LASTEXITCODE)" }
    }
    $outParent = Split-Path -Parent $absOut
    if ($outParent -and -not (Test-Path $outParent)) { New-Item -ItemType Directory -Force -Path $outParent | Out-Null }
    & $apksigner sign --ks $keystore --ks-pass pass:android --key-pass pass:android --ks-key-alias czdebug --out $absOut $alignedApk
    if ($LASTEXITCODE -ne 0) { throw "apksigner failed ($LASTEXITCODE)" }

    Write-Host "[build_czi_apk] OK: $absOut ($((Get-Item $absOut).Length) B, abi=$Abi)"
} finally {
    if (Test-Path $work) { Remove-Item -Recurse -Force $work }
}
