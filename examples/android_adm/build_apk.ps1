param(
    [string]$OutApk = "build/czdm.apk",
    [ValidateSet("arm64-v8a", "x86_64", "both")][string]$Abi = "arm64-v8a",
    [switch]$CompressLibs,
    [int]$MinSdk = 24,
    [int]$TargetSdk = 36,
    [string]$CzExe = "",
    [string]$SdkRoot = "",
    [string]$JdkBin = "",
    [string]$Keystore = ""
)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem

$sampleDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$repoRoot = Split-Path -Parent (Split-Path -Parent $sampleDir)
$entryCz = Join-Path $sampleDir "jni_bridge.cz"
$outFull = [System.IO.Path]::GetFullPath((Join-Path $repoRoot $OutApk))
if ([System.IO.Path]::IsPathRooted($OutApk)) { $outFull = $OutApk }
if (-not $CzExe) { $CzExe = Join-Path $repoRoot "build\cz.exe" }
if (-not (Test-Path $CzExe)) { throw "cz compiler not found: $CzExe" }

if (-not $SdkRoot) {
    if ($env:ANDROID_HOME -and (Test-Path $env:ANDROID_HOME)) { $SdkRoot = $env:ANDROID_HOME }
    elseif ($env:ANDROID_SDK_ROOT -and (Test-Path $env:ANDROID_SDK_ROOT)) { $SdkRoot = $env:ANDROID_SDK_ROOT }
    else { $SdkRoot = Join-Path $env:LOCALAPPDATA "Android\Sdk" }
}
if (-not (Test-Path $SdkRoot)) { throw "Android SDK not found: $SdkRoot" }

$btDir = Get-ChildItem (Join-Path $SdkRoot "build-tools") -Directory | Sort-Object Name -Descending | Select-Object -First 1
if (-not $btDir) { throw "No Android build-tools found under $SdkRoot" }
$platDir = Get-ChildItem (Join-Path $SdkRoot "platforms") -Directory |
    Where-Object { Test-Path (Join-Path $_.FullName "android.jar") } |
    Sort-Object { [int](($_.Name -replace '[^0-9.]','').Split('.')[0]) } -Descending |
    Select-Object -First 1
if (-not $platDir) { throw "No Android platform android.jar found under $SdkRoot" }

$aapt2 = Join-Path $btDir.FullName "aapt2.exe"
$d8 = Join-Path $btDir.FullName "d8.bat"
$zipalign = Join-Path $btDir.FullName "zipalign.exe"
$apksigner = Join-Path $btDir.FullName "apksigner.bat"
$androidJar = Join-Path $platDir.FullName "android.jar"

if (-not $JdkBin) {
    if ($env:JAVA_HOME -and (Test-Path (Join-Path $env:JAVA_HOME "bin\javac.exe"))) {
        $JdkBin = Join-Path $env:JAVA_HOME "bin"
    } elseif (Test-Path "C:\Program Files\Android\Android Studio\jbr\bin\javac.exe") {
        $JdkBin = "C:\Program Files\Android\Android Studio\jbr\bin"
    } else {
        $jc = Get-Command javac -ErrorAction SilentlyContinue
        if ($jc) { $JdkBin = Split-Path -Parent $jc.Source }
    }
}
if (-not $JdkBin -or -not (Test-Path (Join-Path $JdkBin "javac.exe"))) {
    throw "JDK javac.exe not found; pass -JdkBin or set JAVA_HOME"
}
$javac = Join-Path $JdkBin "javac.exe"
$keytool = Join-Path $JdkBin "keytool.exe"
$env:JAVA_HOME = Split-Path -Parent $JdkBin
$env:PATH = "$JdkBin;$env:PATH"

$exports = @(
    "JNI_OnLoad",
    "Java_com_czlang_host_CzActivity_czOnCreate",
    "Java_com_czlang_host_CzActivity_czOnIntent",
    "Java_com_czlang_host_CzActivity_czOnEvent",
    "Java_com_czlang_host_CzActivity_czOnTick",
    "Java_com_czlang_host_CzActivity_czOnDestroy",
    "Java_com_czlang_host_CzActivity_czOnBack"
) -join ","

$work = Join-Path ([System.IO.Path]::GetTempPath()) ("czdm_apk_" + [System.Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $work | Out-Null

try {
    $abis = if ($Abi -eq "both") { @("arm64-v8a", "x86_64") } else { @($Abi) }
    $soPaths = @{}
    foreach ($a in $abis) {
        $target = if ($a -eq "arm64-v8a") { "android-arm64" } else { "android-x64" }
        $abiOut = Join-Path $work "lib\$a"
        New-Item -ItemType Directory -Force -Path $abiOut | Out-Null
        $soFile = Join-Path $abiOut "libczadm.so"
        Write-Host "[czdm-apk] Building $target -> lib/$a/libczadm.so"
        & $CzExe build $entryCz --target=$target --mode=so --exports=$exports --opt=1 -o $soFile
        if ($LASTEXITCODE -ne 0) { throw "cz build failed for $target" }
        $soSize = (Get-Item $soFile).Length
        Write-Host "[czdm-apk]   libczadm.so ($target) = $soSize bytes"
        $soPaths[$a] = $soFile
    }

    $extractVal = if ($CompressLibs) { "true" } else { "false" }
    $manifestXml = @"
<?xml version="1.0" encoding="utf-8"?>
<manifest xmlns:android="http://schemas.android.com/apk/res/android"
    package="com.czlang.adm"
    android:versionCode="2"
    android:versionName="2.0.0">
    <uses-sdk android:minSdkVersion="$MinSdk" android:targetSdkVersion="$TargetSdk" />
    <uses-permission android:name="android.permission.INTERNET" />
    <uses-permission android:name="android.permission.ACCESS_NETWORK_STATE" />
    <uses-permission android:name="android.permission.FOREGROUND_SERVICE" />
    <uses-permission android:name="android.permission.FOREGROUND_SERVICE_DATA_SYNC" />
    <uses-permission android:name="android.permission.POST_NOTIFICATIONS" />
    <uses-permission android:name="android.permission.WAKE_LOCK" />
    <application
        android:label="CzDM"
        android:usesCleartextTraffic="true"
        android:extractNativeLibs="$extractVal"
        android:enableOnBackInvokedCallback="false"
        android:theme="@android:style/Theme.Material.NoActionBar">
        <activity
            android:name="com.czlang.host.CzActivity"
            android:exported="true"
            android:launchMode="singleTop"
            android:configChanges="orientation|screenSize|keyboardHidden">
            <meta-data android:name="cz.lib" android:value="czadm" />
            <intent-filter>
                <action android:name="android.intent.action.MAIN" />
                <category android:name="android.intent.category.LAUNCHER" />
            </intent-filter>
            <intent-filter>
                <action android:name="android.intent.action.SEND" />
                <category android:name="android.intent.category.DEFAULT" />
                <data android:mimeType="text/plain" />
            </intent-filter>
            <intent-filter>
                <action android:name="android.intent.action.VIEW" />
                <category android:name="android.intent.category.DEFAULT" />
                <category android:name="android.intent.category.BROWSABLE" />
                <data android:scheme="http" />
                <data android:scheme="https" />
                <data android:host="*" />
                <data android:pathPattern=".*\.zip" />
                <data android:pathPattern=".*\.rar" />
                <data android:pathPattern=".*\.7z" />
                <data android:pathPattern=".*\.apk" />
                <data android:pathPattern=".*\.mp4" />
                <data android:pathPattern=".*\.mp3" />
                <data android:pathPattern=".*\.pdf" />
            </intent-filter>
        </activity>
        <service
            android:name="com.czlang.host.CzService"
            android:exported="false"
            android:foregroundServiceType="dataSync" />
    </application>
</manifest>
"@
    $manifestPath = Join-Path $work "AndroidManifest.xml"
    [System.IO.File]::WriteAllText($manifestPath, $manifestXml, [System.Text.UTF8Encoding]::new($false))

    $clsDir = Join-Path $work "classes"
    $dexDir = Join-Path $work "dex"
    New-Item -ItemType Directory -Force -Path $clsDir, $dexDir | Out-Null
    $hostJavaDir = Join-Path $work "czhost_src"
    Write-Host "[czdm-apk] Extracting embedded CzHost runtime from cz.exe (0 external Java files!)"
    & $CzExe emit-android-host -o $hostJavaDir
    if ($LASTEXITCODE -ne 0) { throw "cz emit-android-host failed" }
    $javaFiles = (Get-ChildItem $hostJavaDir -Recurse -Filter "*.java").FullName
    Write-Host "[czdm-apk] Compiling $($javaFiles.Count) embedded CzHost runtime shims + DEX"
    & $javac --release 11 -cp $androidJar -d $clsDir @javaFiles
    if ($LASTEXITCODE -ne 0) { throw "javac failed" }
    $classFiles = (Get-ChildItem $clsDir -Recurse -Filter "*.class").FullName
    $quotedClasses = ($classFiles | ForEach-Object { '"' + $_ + '"' }) -join ' '
    & cmd /c "`"$d8`" --min-api $MinSdk --lib `"$androidJar`" --output `"$dexDir`" $quotedClasses"
    if ($LASTEXITCODE -ne 0) { throw "d8 failed" }

    $baseApk = Join-Path $work "base.apk"
    Write-Host "[czdm-apk] Linking AndroidManifest.xml with aapt2 ($($platDir.Name))"
    & $aapt2 link --manifest $manifestPath -I $androidJar --min-sdk-version $MinSdk --target-sdk-version $TargetSdk -o $baseApk
    if ($LASTEXITCODE -ne 0) { throw "aapt2 link failed" }

    $zip = [System.IO.Compression.ZipFile]::Open($baseApk, [System.IO.Compression.ZipArchiveMode]::Update)
    try {
        [void][System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
            $zip, (Join-Path $dexDir "classes.dex"), "classes.dex", [System.IO.Compression.CompressionLevel]::Optimal)
        $soComp = if ($CompressLibs) { [System.IO.Compression.CompressionLevel]::SmallestSize } else { [System.IO.Compression.CompressionLevel]::NoCompression }
        foreach ($a in $abis) {
            [void][System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
                $zip, $soPaths[$a], "lib/$a/libczadm.so", $soComp)
        }
    } finally {
        $zip.Dispose()
    }

    $alignedApk = Join-Path $work "aligned.apk"
    Write-Host "[czdm-apk] Aligning (16 KB native page alignment -P 16)"
    & $zipalign -f -P 16 4 $baseApk $alignedApk
    if ($LASTEXITCODE -ne 0) { throw "zipalign failed" }

    if (-not $Keystore) {
        $Keystore = Join-Path $env:TEMP "cz_android_debug.jks"
    }
    if (-not (Test-Path $Keystore)) {
        Write-Host "[czdm-apk] Generating debug keystore: $Keystore"
        & $keytool -genkeypair -v -keystore $Keystore -storepass android -keypass android `
            -alias androiddebugkey -keyalg RSA -keysize 2048 -validity 10000 `
            -dname "CN=Cz-lang Debug,O=Cz-lang,C=US" | Out-Null
        if ($LASTEXITCODE -ne 0) { throw "keytool failed" }
    }

    $outDir = Split-Path -Parent $outFull
    if ($outDir -and -not (Test-Path $outDir)) {
        New-Item -ItemType Directory -Force -Path $outDir | Out-Null
    }
    Write-Host "[czdm-apk] Signing -> $outFull"
    & cmd /c "`"$apksigner`" sign --ks `"$Keystore`" --ks-pass pass:android --key-pass pass:android --ks-key-alias androiddebugkey --out `"$outFull`" `"$alignedApk`""
    if ($LASTEXITCODE -ne 0) { throw "apksigner sign failed" }

    Write-Host "[czdm-apk] Verifying signature & 16 KB alignment"
    & $zipalign -c -P 16 4 $outFull
    if ($LASTEXITCODE -ne 0) { throw "zipalign verify failed" }
    & cmd /c "`"$apksigner`" verify --verbose `"$outFull`""
    if ($LASTEXITCODE -ne 0) { throw "apksigner verify failed" }

    $sz = (Get-Item $outFull).Length
    Write-Host "[czdm-apk] SUCCESS: $outFull ($sz bytes)"
} finally {
    if (Test-Path $work) { Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue }
}
