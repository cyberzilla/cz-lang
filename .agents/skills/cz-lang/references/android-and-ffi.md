# Zero-CRT FFI, Android Zero-NDK APKs & Host Runtime Reference

Grounded in `docs/ARCHITECTURE_AND_FFI.md`, `std/jni.cz`, `std/android_ui.cz`, `std/android_native.cz`, `runtime/android/com/czlang/host/`, `scripts/build_czi_apk.ps1`, `examples/android_adm/`, and `examples/cz_player/`.

---

## 1. Native C-FFI (`extern`)

### Windows DLLs
Uses `MS x64` ABI on `win-x64` and `stdcall` on `win-x86`. PE import tables (`IDT`/`ILT`/`IAT`) are built directly from reachable (tree-shaken) `extern` declarations:
```cz
#if target.os == "windows"
extern "kernel32.dll" fn Sleep(ms: u32) -> void
extern "user32.dll" fn MessageBoxW(hwnd: ptr, text: *u16, caption: *u16, flags: u32) -> i32
#endif
```

### Linux Raw Syscalls & Shared Libraries
```cz
#if target.os == "linux"
extern "linux" fn cz_linux_clock_gettime(clk_id: i32, ts: ptr) -> i32
extern "libsqlite3.so.0" fn sqlite3_open(filename: *u8, db: *ptr) -> i32
#endif
```

### Android Bionic Shared Libraries
Target `android-arm64` or `android-x64` with `--mode=so` (emits 16 KB `0x4000` page-aligned `ET_DYN` `.so` compatible with Android 15/16/17).
```cz
#if target.os == "android"
extern "libc.so" fn calloc(nmemb: usize, size: usize) -> ptr
extern "libc.so" fn free(p: ptr) -> void
extern "libc.so" fn open(path: ptr, flags: i32, mode: i32) -> i32
extern "libc.so" fn close(fd: i32) -> i32
#endif
```

### Generating Bindings from C Headers
```powershell
.\build\cz.exe bindgen-c mylib.h --lib=mylib.dll -o mylib.cz
```

---

## 2. Three Ways to Build Android APKs (Zero NDK, Zero Gradle)

All modes rely only on `build\cz.exe`, JDK (`javac`/`keytool`), and Android SDK (`aapt2`, `d8`, `zipalign`, `apksigner`).

### Mode A: Pure `.czi` App (`scripts/build_czi_apk.ps1` → `CzCziActivity`)
Zero local Java files, zero JNI boilerplate:
```powershell
.\scripts\build_czi_apk.ps1 `
    -InputFile examples\ui_counter\main.cz `
    -OutApk build\ui_counter-universal.apk `
    -Abi both `
    -Label "Cz Counter" `
    -Package "com.czlang.counter" `
    -LibName "czapp"
# Add -CompressLibs to deflate .so inside APK (sets extractNativeLibs="true")
```

### Mode B: Hybrid Native UI + `.czi` v2 (`CzActivity` + `std.android_ui` + `std.jni`)
Used by `examples/android_adm/` (`CzDM`) and `examples/cz_player/` (`czPlayer`):
1. Extract embedded `CzHost` Java sources during build:
   ```powershell
   .\build\cz.exe emit-android-host -o $work\czhost_src
   ```
   Emits the **6 embedded files** from `src/driver/embedded_android_host.h`:
   `CzActivity.java`, `CzCanvasView.java`, `CzCziActivity.java`, `CzCziRenderer.java`, `CzService.java`, `CzTouchFrame.java`.
2. Compile `jni_bridge.cz` with explicit `--exports=` (no duplicate symbol names!):
   ```powershell
   .\build\cz.exe build jni_bridge.cz --target=android-arm64 --mode=so --exports=JNI_OnLoad,Java_com_czlang_host_CzActivity_czOnCreate,... --opt=1 -o lib\arm64-v8a\libczapp.so
   ```
   (When `use ui "main.czi"` is present, the ARM64/x64 ELF backends automatically emit `Java_com_czlang_host_CzActivity_czCziSpec` with duplicate-symbol skipping.)
3. Configure `AndroidManifest.xml` `<activity>` meta-data and `<application>` attributes:
   ```xml
   <application
       android:label="MyApp"
       android:extractNativeLibs="false"
       android:enableOnBackInvokedCallback="false"
       android:theme="@android:style/Theme.Material.NoActionBar">
       <activity
           android:name="com.czlang.host.CzActivity"
           android:exported="true"
           android:configChanges="screenSize|smallestScreenSize|screenLayout|orientation|keyboardHidden">
           <meta-data android:name="cz.lib" android:value="czapp" />
           <!-- optional: preload extra native lib like libmpv.so -->
           <meta-data android:name="cz.preload" android:value="mpv" />
           <!-- optional: suppress automatic POST_NOTIFICATIONS prompt -->
           <meta-data android:name="cz.req_notif" android:value="false" />
       </activity>
   </application>
   ```
4. Compile Java (`javac --release 11`) → DEX (`d8 --min-api 24`) → link manifest/resources (`aapt2 link`) → pack `classes.dex` + `lib/<abi>/*.so` → `zipalign -f -P 16 4` → `apksigner sign`.

### Mode C: Zero-Java / Zero-DEX `NativeActivity` (`std.android_native`)
Set `<application android:hasCode="false">` and `<activity android:name="android.app.NativeActivity">` with `android.app.lib_name`. Best for full-screen EGL/OpenGL ES 2.0 games and canvases.

---

## 3. Verified Android / JNI Pitfalls & Safety Rules

1. **No `getentropy` on `minSdk 24/26`:** `getentropy` is API 28+. Read `/dev/urandom` via `open`/`read`/`close` so zero-CRT `.so` loads cleanly on older Android devices.
2. **Back button on `targetSdk 36` / Android 16–17 (API 37):** Include `android:enableOnBackInvokedCallback="false"` in `<application>` if relying on `Activity.onBackPressed()` → `czOnBack()`.
3. **Epoch ms vs Monotonic ms:** `CzActivity.czOnTick(long nowMs, int online, int wifi)` passes `System.currentTimeMillis()` (**Unix Epoch ms**). Never compare or subtract it against `CLOCK_MONOTONIC` (`plat_mono_ms()`).
4. **Modified UTF-8 in JNI `NewStringUTF`:** Keep UI text in ASCII or BMP (`<= U+FFFF`). Avoid 4-byte emoji (use geometric/arrow glyphs like `‹`, `›`, `⏮`, `⏭`, `⏸`, `↺`, `✕`, `↓`).
5. **Bionic LP64 `struct addrinfo` (BSD order!):**
   ```cz
   struct AddrInfoBionic {
       ai_flags: i32, ai_family: i32, ai_socktype: i32, ai_protocol: i32,
       ai_addrlen: u32, ai_pad: u32,
       ai_canonname: ptr,   // offset 0x18 (NOT ai_addr!)
       ai_addr: ptr,        // offset 0x20
       ai_next: ptr         // offset 0x28
   }
   ```
   And `struct dirent` `d_name` is at offset `19`.
6. **Prevent `SeekBar` feedback loops:** Always filter `fromUser` before forwarding seek events back into media/state engines, and use `au_set_seek()` for programmatic updates.
7. **JNI Ref & Exception hygiene:**
   - Free every `GlobalRef` on destroy (`jni_del_global`), and `jni_del_local` inside loops/ticks so the local reference table never overflows.
   - Check/clear JNI exceptions (`jni_exc_check` / `jni_exc_clear`) after reflective calls so a single Java error doesn't abort the VM on the next JNI call.
   - Keep `czOnCreate` fast; move directory scans / large network I/O off the UI thread to avoid ANRs.
8. **Foreground service notification throttling:** Update `au_fg_update()` at most ~1 Hz or on state changes so Android doesn't throttle or lag the UI thread.
9. **Re-embedding workflow:**
   - Edited `std/*.cz` → run `.\scripts\gen_embedded_std.ps1` → run `.\build.ps1`.
   - Edited `runtime/android/com/czlang/host/*.java` → run `.\scripts\gen_embedded_android_host.ps1` → run `.\build.ps1`.
10. **Windows JDK path:** When `javac`/`apksigner` aren't on `PATH`, set:
    ```powershell
    $env:JAVA_HOME = "C:\Program Files\Android\Android Studio\jbr"
    ```
    Always verify final APKs:
    ```powershell
    & "$env:LOCALAPPDATA\Android\Sdk\build-tools\36.1.0\zipalign.exe" -c -P 16 4 build\app.apk
    & "$env:LOCALAPPDATA\Android\Sdk\build-tools\36.1.0\apksigner.bat" verify --verbose build\app.apk
    ```
