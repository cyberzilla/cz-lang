param(
    [Parameter(Mandatory=$true)][string]$InputFile,
    [string]$OutApk = "",
    [string]$Package = "com.czlang.hello",
    [string]$AppName = "Cz-lang App",
    [string]$LibName = "czapp",
    [ValidateSet("arm64-v8a", "x86_64", "both")][string]$Abi = "arm64-v8a",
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

$repoRoot = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$inFull = (Resolve-Path $InputFile).Path
if (-not $OutApk) {
    $OutApk = [System.IO.Path]::ChangeExtension($inFull, ".apk")
}
$outFull = [System.IO.Path]::GetFullPath($OutApk)
if (-not $CzExe) {
    $CzExe = Join-Path $repoRoot "build\cz.exe"
}
if (-not (Test-Path $CzExe)) {
    throw "cz compiler not found: $CzExe"
}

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

$work = Join-Path ([System.IO.Path]::GetTempPath()) ("cz_apk_" + [System.Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $work | Out-Null

try {
    $abis = if ($Abi -eq "both") { @("arm64-v8a", "x86_64") } else { @($Abi) }
    $soPaths = @{}
    $jniPkg = $Package.Replace('_', '_1').Replace('.', '_')
    $exports = "Java_${jniPkg}_MainActivity_czAdd,Java_${jniPkg}_MainActivity_czGreeting"
    foreach ($a in $abis) {
        $target = if ($a -eq "arm64-v8a") { "android-arm64" } else { "android-x64" }
        $abiOut = Join-Path $work "lib\$a"
        New-Item -ItemType Directory -Force -Path $abiOut | Out-Null
        $soFile = Join-Path $abiOut "lib$LibName.so"
        Write-Host "[apk] Building $target -> lib/$a/lib$LibName.so"
        & $CzExe build $inFull --target=$target --mode=so --exports=$exports --opt=1 -o $soFile
        if ($LASTEXITCODE -ne 0) { throw "cz build failed for $target" }
        $soPaths[$a] = $soFile
    }

    $pkgPath = $Package.Replace('.', '\')
    $srcDir = Join-Path $work "src\$pkgPath"
    $clsDir = Join-Path $work "classes"
    $dexDir = Join-Path $work "dex"
    New-Item -ItemType Directory -Force -Path $srcDir, $clsDir, $dexDir | Out-Null

    $manifestXml = @"
<?xml version="1.0" encoding="utf-8"?>
<manifest xmlns:android="http://schemas.android.com/apk/res/android"
    package="$Package"
    android:versionCode="1"
    android:versionName="1.0.0">
    <uses-sdk android:minSdkVersion="$MinSdk" android:targetSdkVersion="$TargetSdk" />
    <application
        android:label="$AppName"
        android:extractNativeLibs="false"
        android:theme="@android:style/Theme.DeviceDefault.NoActionBar">
        <activity
            android:name=".MainActivity"
            android:exported="true">
            <intent-filter>
                <action android:name="android.intent.action.MAIN" />
                <category android:name="android.intent.category.LAUNCHER" />
            </intent-filter>
        </activity>
    </application>
</manifest>
"@
    $manifestPath = Join-Path $work "AndroidManifest.xml"
    [System.IO.File]::WriteAllText($manifestPath, $manifestXml, [System.Text.UTF8Encoding]::new($false))

    $javaSrc = @"
package $Package;

import android.app.Activity;
import android.os.Bundle;
import android.view.Gravity;
import android.widget.TextView;

public class MainActivity extends Activity {
    static {
        System.loadLibrary("$LibName");
    }

    private native String czGreeting();
    private native int czAdd(int a, int b);

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        String msg = czGreeting();
        int sum = czAdd(19, 23);
        TextView tv = new TextView(this);
        tv.setText(msg + "\nczAdd(19, 23) = " + sum);
        tv.setTextSize(18f);
        tv.setGravity(Gravity.CENTER);
        tv.setPadding(48, 48, 48, 48);
        setContentView(tv);
    }
}
"@
    $javaPath = Join-Path $srcDir "MainActivity.java"
    [System.IO.File]::WriteAllText($javaPath, $javaSrc, [System.Text.UTF8Encoding]::new($false))

    Write-Host "[apk] Compiling Java wrapper + DEX"
    & $javac --release 11 -cp $androidJar -d $clsDir $javaPath
    if ($LASTEXITCODE -ne 0) { throw "javac failed" }
    $classFiles = (Get-ChildItem $clsDir -Recurse -Filter "*.class").FullName
    $quotedClasses = ($classFiles | ForEach-Object { '"' + $_ + '"' }) -join ' '
    & cmd /c "`"$d8`" --lib `"$androidJar`" --output `"$dexDir`" $quotedClasses"
    if ($LASTEXITCODE -ne 0) { throw "d8 failed" }

    $baseApk = Join-Path $work "base.apk"
    Write-Host "[apk] Linking AndroidManifest.xml with aapt2 ($($platDir.Name))"
    & $aapt2 link --manifest $manifestPath -I $androidJar --min-sdk-version $MinSdk --target-sdk-version $TargetSdk -o $baseApk
    if ($LASTEXITCODE -ne 0) { throw "aapt2 link failed" }

    $zip = [System.IO.Compression.ZipFile]::Open($baseApk, [System.IO.Compression.ZipArchiveMode]::Update)
    try {
        [void][System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
            $zip, (Join-Path $dexDir "classes.dex"), "classes.dex", [System.IO.Compression.CompressionLevel]::Optimal)
        foreach ($a in $abis) {
            [void][System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
                $zip, $soPaths[$a], "lib/$a/lib$LibName.so", [System.IO.Compression.CompressionLevel]::NoCompression)
        }
    } finally {
        $zip.Dispose()
    }

    $alignedApk = Join-Path $work "aligned.apk"
    Write-Host "[apk] Aligning (16 KB native page alignment -P 16)"
    & $zipalign -f -P 16 4 $baseApk $alignedApk
    if ($LASTEXITCODE -ne 0) { throw "zipalign failed" }

    if (-not $Keystore) {
        $Keystore = Join-Path $env:TEMP "cz_android_debug.jks"
    }
    if (-not (Test-Path $Keystore)) {
        Write-Host "[apk] Generating debug keystore: $Keystore"
        & $keytool -genkeypair -v -keystore $Keystore -storepass android -keypass android `
            -alias androiddebugkey -keyalg RSA -keysize 2048 -validity 10000 `
            -dname "CN=Cz-lang Debug,O=Cz-lang,C=US" | Out-Null
        if ($LASTEXITCODE -ne 0) { throw "keytool failed" }
    }

    $outDir = Split-Path -Parent $outFull
    if ($outDir -and -not (Test-Path $outDir)) {
        New-Item -ItemType Directory -Force -Path $outDir | Out-Null
    }
    Write-Host "[apk] Signing -> $outFull"
    & cmd /c "`"$apksigner`" sign --ks `"$Keystore`" --ks-pass pass:android --key-pass pass:android --ks-key-alias androiddebugkey --out `"$outFull`" `"$alignedApk`""
    if ($LASTEXITCODE -ne 0) { throw "apksigner sign failed" }

    Write-Host "[apk] Verifying signature & 16 KB alignment"
    & $zipalign -c -P 16 4 $outFull
    if ($LASTEXITCODE -ne 0) { throw "zipalign verify failed" }
    & cmd /c "`"$apksigner`" verify --verbose `"$outFull`""
    if ($LASTEXITCODE -ne 0) { throw "apksigner verify failed" }

    $sz = (Get-Item $outFull).Length
    Write-Host "[apk] SUCCESS: $outFull ($sz bytes)"
} finally {
    if (Test-Path $work) { Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue }
}
