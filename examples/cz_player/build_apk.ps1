param(
    [string]$OutApk = "build/czplayer-arm64.apk",
    [switch]$CompressLibs,
    [int]$MinSdk = 26,
    [int]$TargetSdk = 36,
    [string]$CzExe = "",
    [string]$MpvSourceApk = "C:\Users\Cyberzilla\Documents\GitProject\czPlayer\app\release\app-arm64-v8a-release.apk",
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
$outFull = if ([System.IO.Path]::IsPathRooted($OutApk)) { $OutApk } else { [System.IO.Path]::GetFullPath((Join-Path $repoRoot $OutApk)) }
if (-not $CzExe) { $CzExe = Join-Path $repoRoot "build\cz.exe" }
if (-not (Test-Path $CzExe)) { throw "cz compiler not found: $CzExe" }
if (-not (Test-Path $MpvSourceApk)) { throw "libmpv source APK not found: $MpvSourceApk" }

if (-not $SdkRoot) {
    if ($env:ANDROID_HOME -and (Test-Path $env:ANDROID_HOME)) { $SdkRoot = $env:ANDROID_HOME }
    elseif ($env:ANDROID_SDK_ROOT -and (Test-Path $env:ANDROID_SDK_ROOT)) { $SdkRoot = $env:ANDROID_SDK_ROOT }
    else { $SdkRoot = Join-Path $env:LOCALAPPDATA "Android\Sdk" }
}
if (-not (Test-Path $SdkRoot)) { throw "Android SDK not found: $SdkRoot" }

$btDir = Get-ChildItem (Join-Path $SdkRoot "build-tools") -Directory | Sort-Object Name -Descending | Select-Object -First 1
$platDir = Get-ChildItem (Join-Path $SdkRoot "platforms") -Directory |
    Where-Object { Test-Path (Join-Path $_.FullName "android.jar") } |
    Sort-Object { [int](($_.Name -replace '[^0-9.]','').Split('.')[0]) } -Descending |
    Select-Object -First 1

$aapt2 = Join-Path $btDir.FullName "aapt2.exe"
$d8 = Join-Path $btDir.FullName "d8.bat"
$zipalign = Join-Path $btDir.FullName "zipalign.exe"
$apksigner = Join-Path $btDir.FullName "apksigner.bat"
$androidJar = Join-Path $platDir.FullName "android.jar"

if (-not $JdkBin) {
    if ($env:JAVA_HOME -and (Test-Path (Join-Path $env:JAVA_HOME "bin\javac.exe"))) { $JdkBin = Join-Path $env:JAVA_HOME "bin" }
    elseif (Test-Path "C:\Program Files\Android\Android Studio\jbr\bin\javac.exe") { $JdkBin = "C:\Program Files\Android\Android Studio\jbr\bin" }
    else { $JdkBin = Split-Path -Parent (Get-Command javac).Source }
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
    "Java_com_czlang_host_CzActivity_czOnSurface",
    "Java_com_czlang_host_CzActivity_czOnTouch",
    "Java_com_czlang_host_CzActivity_czOnActivityResult",
    "Java_com_czlang_host_CzActivity_czOnBack",
    "Java_com_czlang_host_CzActivity_czOnPause",
    "Java_com_czlang_host_CzActivity_czOnResume"
) -join ","

$work = Join-Path ([System.IO.Path]::GetTempPath()) ("czplayer_apk_" + [System.Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $work | Out-Null

try {
    $abiOut = Join-Path $work "lib\arm64-v8a"
    $assetFontDir = Join-Path $work "assets\fonts"
    New-Item -ItemType Directory -Force -Path $abiOut, $assetFontDir | Out-Null

    $soFile = Join-Path $abiOut "libczplayer.so"
    Write-Host "[czplayer-apk] Compiling pure-Cz android-arm64 -> lib/arm64-v8a/libczplayer.so"
    & $CzExe build $entryCz --target=android-arm64 --mode=so --exports=$exports --opt=1 -o $soFile
    if ($LASTEXITCODE -ne 0) { throw "cz build failed for android-arm64" }
    Write-Host "[czplayer-apk]   libczplayer.so = $((Get-Item $soFile).Length) bytes"

    # Extract libmpv + FFmpeg .so (excluding libplayer.so!) and subtitle fonts
    Write-Host "[czplayer-apk] Extracting libmpv/FFmpeg .so (NO libplayer.so) & fonts"
    $srcZip = [System.IO.Compression.ZipFile]::OpenRead($MpvSourceApk)
    $mpvSoFiles = @()
    $fontFiles = @()
    try {
        foreach ($ent in $srcZip.Entries) {
            if ($ent.FullName -like "lib/arm64-v8a/*.so" -and $ent.Name -ne "libplayer.so") {
                $dst = Join-Path $abiOut $ent.Name
                [System.IO.Compression.ZipFileExtensions]::ExtractToFile($ent, $dst, $true)
                $mpvSoFiles += $dst
            } elseif ($ent.FullName -like "assets/fonts/*") {
                $dst = Join-Path $assetFontDir $ent.Name
                [System.IO.Compression.ZipFileExtensions]::ExtractToFile($ent, $dst, $true)
                $fontFiles += $ent.Name
            }
        }
    } finally {
        $srcZip.Dispose()
    }
    Write-Host "[czplayer-apk]   Extracted $($mpvSoFiles.Count) native libs, $($fontFiles.Count) fonts"

    $extractVal = if ($CompressLibs) { "true" } else { "false" }
    $manifestXml = @"
<?xml version="1.0" encoding="utf-8"?>
<manifest xmlns:android="http://schemas.android.com/apk/res/android"
    package="com.czlang.player"
    android:versionCode="1"
    android:versionName="2.0.0">
    <uses-sdk android:minSdkVersion="$MinSdk" android:targetSdkVersion="$TargetSdk" />
    <uses-permission android:name="android.permission.READ_EXTERNAL_STORAGE" android:maxSdkVersion="32" />
    <uses-permission android:name="android.permission.WRITE_EXTERNAL_STORAGE" android:maxSdkVersion="29" />
    <uses-permission android:name="android.permission.READ_MEDIA_VIDEO" />
    <uses-permission android:name="android.permission.MANAGE_EXTERNAL_STORAGE" />
    <uses-permission android:name="android.permission.POST_NOTIFICATIONS" />
    <uses-permission android:name="android.permission.WAKE_LOCK" />
    <application
        android:label="czPlayer"
        android:extractNativeLibs="$extractVal"
        android:enableOnBackInvokedCallback="false"
        android:theme="@android:style/Theme.Material.NoActionBar">
        <activity
            android:name="com.czlang.host.CzActivity"
            android:exported="true"
            android:launchMode="singleTask"
            android:supportsPictureInPicture="true"
            android:configChanges="screenSize|smallestScreenSize|screenLayout|orientation|keyboardHidden">
            <meta-data android:name="cz.lib" android:value="czplayer" />
            <meta-data android:name="cz.preload" android:value="mpv" />
            <meta-data android:name="cz.req_notif" android:value="false" />
            <intent-filter>
                <action android:name="android.intent.action.MAIN" />
                <category android:name="android.intent.category.LAUNCHER" />
            </intent-filter>
            <intent-filter>
                <action android:name="android.intent.action.VIEW" />
                <category android:name="android.intent.category.DEFAULT" />
                <category android:name="android.intent.category.BROWSABLE" />
                <data android:scheme="file" />
                <data android:scheme="content" />
                <data android:mimeType="video/*" />
            </intent-filter>
        </activity>
    </application>
</manifest>
"@
    $manifestPath = Join-Path $work "AndroidManifest.xml"
    [System.IO.File]::WriteAllText($manifestPath, $manifestXml, [System.Text.UTF8Encoding]::new($false))

    $clsDir = Join-Path $work "classes"
    $dexDir = Join-Path $work "dex"
    New-Item -ItemType Directory -Force -Path $clsDir, $dexDir | Out-Null
    $hostJavaDir = Join-Path $work "czhost_src"
    Write-Host "[czplayer-apk] Extracting embedded CzHost runtime from cz.exe"
    & $CzExe emit-android-host -o $hostJavaDir
    if ($LASTEXITCODE -ne 0) { throw "cz emit-android-host failed" }
    $javaFiles = (Get-ChildItem $hostJavaDir -Recurse -Filter "*.java").FullName
    & $javac --release 11 -cp $androidJar -d $clsDir @javaFiles
    if ($LASTEXITCODE -ne 0) { throw "javac failed" }
    $classFiles = (Get-ChildItem $clsDir -Recurse -Filter "*.class").FullName
    $quotedClasses = ($classFiles | ForEach-Object { '"' + $_ + '"' }) -join ' '
    & cmd /c "`"$d8`" --min-api $MinSdk --lib `"$androidJar`" --output `"$dexDir`" $quotedClasses"
    if ($LASTEXITCODE -ne 0) { throw "d8 failed" }

    $baseApk = Join-Path $work "base.apk"
    & $aapt2 link --manifest $manifestPath -I $androidJar --min-sdk-version $MinSdk --target-sdk-version $TargetSdk -o $baseApk
    if ($LASTEXITCODE -ne 0) { throw "aapt2 link failed" }

    $zip = [System.IO.Compression.ZipFile]::Open($baseApk, [System.IO.Compression.ZipArchiveMode]::Update)
    try {
        [void][System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
            $zip, (Join-Path $dexDir "classes.dex"), "classes.dex", [System.IO.Compression.CompressionLevel]::Optimal)
        $soComp = if ($CompressLibs) { [System.IO.Compression.CompressionLevel]::SmallestSize } else { [System.IO.Compression.CompressionLevel]::NoCompression }
        [void][System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
            $zip, $soFile, "lib/arm64-v8a/libczplayer.so", $soComp)
        foreach ($libPath in $mpvSoFiles) {
            $ln = Split-Path -Leaf $libPath
            [void][System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
                $zip, $libPath, "lib/arm64-v8a/$ln", $soComp)
        }
        foreach ($fn in $fontFiles) {
            [void][System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
                $zip, (Join-Path $assetFontDir $fn), "assets/fonts/$fn", [System.IO.Compression.CompressionLevel]::Optimal)
        }
    } finally {
        $zip.Dispose()
    }

    $alignedApk = Join-Path $work "aligned.apk"
    & $zipalign -f -P 16 4 $baseApk $alignedApk
    if ($LASTEXITCODE -ne 0) { throw "zipalign failed" }

    if (-not $Keystore) { $Keystore = Join-Path $env:TEMP "cz_android_debug.jks" }
    if (-not (Test-Path $Keystore)) {
        & $keytool -genkeypair -v -keystore $Keystore -storepass android -keypass android `
            -alias androiddebugkey -keyalg RSA -keysize 2048 -validity 10000 `
            -dname "CN=Cz-lang Debug,O=Cz-lang,C=US" | Out-Null
    }
    $outDir = Split-Path -Parent $outFull
    if ($outDir -and -not (Test-Path $outDir)) { New-Item -ItemType Directory -Force -Path $outDir | Out-Null }
    & cmd /c "`"$apksigner`" sign --ks `"$Keystore`" --ks-pass pass:android --key-pass pass:android --ks-key-alias androiddebugkey --out `"$outFull`" `"$alignedApk`""
    if ($LASTEXITCODE -ne 0) { throw "apksigner sign failed" }

    & $zipalign -c -P 16 4 $outFull
    if ($LASTEXITCODE -ne 0) { throw "zipalign verify failed" }
    & cmd /c "`"$apksigner`" verify --verbose `"$outFull`""
    if ($LASTEXITCODE -ne 0) { throw "apksigner verify failed" }

    Write-Host "[czplayer-apk] SUCCESS: $outFull ($((Get-Item $outFull).Length) bytes)"
} finally {
    if (Test-Path $work) { Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue }
}
