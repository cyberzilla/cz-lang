---
name: cz-lang
description: Complete guide to Cz-lang (compiler v8.5.0) — syntax, type system, zero-CRT memory & FFI, universal declarative .czi v2 UI, all 83 embedded std/*.cz modules, cross-platform builds (Windows PE, Linux ELF, Android zero-NDK APK via embedded CzHost, macOS Mach-O, WASM32), CLI tooling, and debugging. Make sure to use this skill whenever reading, writing, editing, reviewing, compiling, testing, or debugging *.cz or *.czi files, cz.toml manifests, runtime/android/com/czlang/host/* Java shims, std/*.cz modules, or any task mentioning Cz-lang, cz.exe, CzHost, CzCziRenderer, or Cz-lang APKs/desktop/WASM apps — even if the user doesn't ask for the skill explicitly.
---

# Cz-lang Skill (Compiler `v8.5.0`)

Cz-lang is a zero-CRT, zero-GC, standalone systems and cross-platform UI language compiling directly to native binaries (`PE64`, `PE32`, `PE64 ARM64`, `ELF64`, `ELF32`, `ELF64 ARM64`, `Mach-O 64`), shared libraries (`.dll`/`.so`/`.dylib`), Android APKs (zero NDK / zero Gradle), and `wasm32` from a single compiler binary (`build\cz.exe`).

Read only the reference file relevant to your current task:

| Reference | Load when working on... |
| :--- | :--- |
| [references/language.md](references/language.md) | `*.cz` syntax, keywords, types, `[N]T` arrays, `Option`/`Result`, `struct`/`packed struct`/`enum`/`match`, `defer`, generics, traits, `async`/`await`, `#if target.*`, `fn_addr`/`call_ptr`, inline `asm`, zero-CRT memory patterns |
| [references/stdlib.md](references/stdlib.md) | Choosing or calling any of the **83** embedded `std/*.cz` modules (including `std.czml`, `std.html_lite`, `std.image`, `std.jpeg`, `std.img_cache`, `std.android_ui`, `std.android_native`, `std.jni`, `std.tls13`, `std.x509`, `std.rsa_p256`, codecs, crypto, net, hardware) |
| [references/czi-v2.md](references/czi-v2.md) | Authoring or debugging universal declarative `*.czi` v2 UIs, containers/widgets `3..20`, `A\|k=v` attributes, themes, window styles, `on Window.widget.event` handlers, or `eid:` hybrid bindings |
| [references/android-and-ffi.md](references/android-and-ffi.md) | `extern "lib"` C-FFI, `bindgen-c`, zero-NDK Android `.so` & APK builds (`build_czi_apk.ps1` / `cz emit-android-host`), `CzActivity`/`CzCziRenderer`, manifest flags, JNI safety, Bionic LP64 quirks, re-embedding `std/` or Java host |
| [references/cli-and-testing.md](references/cli-and-testing.md) | Exact `cz.exe v8.5.0` CLI flags, `cz.toml`, `cz pkg`, all 11 targets, compiler rebuild (`build.ps1`), test suites, headless UI/LSP checks, APK/WASM verification, `CZxxx` diagnostic codes |

---

## Core Mental Model

- **Syntax feel:** Rust/Zig-like systems logic (`fn`, `let`, `var`, `state`, `struct`, `packed struct`, `enum`, `match`, `defer`, `#if target.os`) paired with QML/Flutter/SwiftUI-like pure declarative `*.czi` layouts.
- **Presentation vs logic:** `*.czi` forbids imperative keywords (`error[CZ013]`). Logic files bind via `use ui "main.czi"`.
  - **Standalone GUI** (Windows/Linux/WASM/`CzCziActivity`): do **not** define `fn main()` (otherwise `warn[CZ105]` skips `cz_ui_run()`). Use `on Win.load`, `on Win.timer`, and `on Win.id.click`.
  - **Hybrid Android JNI** (`CzActivity` + `.czi` v2, e.g. `CzDM`, `czPlayer`): export `JNI_OnLoad` and `Java_com_czlang_host_CzActivity_czOn*`, assign `eid: <int>` on controls in `main.czi` (suppresses `warn[CZ104]`), call `au_czi_load()` / `au_czi_view()` from `std.android_ui`.
- **Zero-CRT:** No libc/CRT required by default, no GC. Prefer stack buffers (`var buf: [256]u8 = [0; 256]`), `std.arena`, caller-buffered `std.vec`/`std.map`/`std.strbuf`/`std.sched`, or explicit alloc + `defer` free.

---

## Quick Syntax Cheat Sheet

```cz
use std.sys

const LIMIT: i32 = 4           // literal constant only (CZ012)
state total: i64 = 0           // static global (reactive in *.czi)

struct Pair { a: i64, b: i64 }

fn main() -> u32 {
    let name = "Cz"            // immutable str = { ptr, len } (NOT null-terminated by type)
    var arr: [4]i32 = [1, 2, 3, 4]   // array syntax is [N]T, NOT [T; N]
    var z: [8]u8 = [0; 8]            // initializer required
    let p = Pair { a: 10, b: 20 }
    if p.a < p.b {             // if / match are STATEMENTS, never value expressions
        total = p.a + p.b
    }
    sys.println("Hello {name}: {total}, arr[0]={arr[0]}")
    return 0
}
```

### Quick `.czi` v2 Snippet

```czi
window App(title: "My App", width: 420, height: 780, theme: dark, bg: #FF09090B) {
    column(id: root, w: match, h: match, padding: 12, gap: 8) {
        label(id: lblTitle, text: "Ready", size: 18, bold: true, color: #F8FAFC)
        row(gap: 8, gravity: center_v) {
            button(id: btnGo, eid: 10, text: "Run", bg: #FF2563EB, color: #FFFFFF, radius: 8, h: 38)
            spacer(flex: 1, h: 1)
            label(id: lblVal, text: "0", color: #94A3B8)
        }
    }
}
```

---

## Essential Commands (`build\cz.exe v8.5.0`)

```powershell
# Compile & run CLI
.\build\cz.exe run examples\hello.cz

# Cross-compile native binary / WASM32 / Android .so
.\build\cz.exe build app.cz --target=win-x64 --opt=1 -o build\app.exe
.\build\cz.exe build app.cz --target=linux-x64 --opt=1 -o build\app
.\build\cz.exe build app.cz --target=wasm32 --bindgen -o build\app.wasm
.\build\cz.exe build jni_bridge.cz --target=android-arm64 --mode=so --exports=JNI_OnLoad,... -o libczapp.so

# Zero-NDK pure .czi Android APK (uses embedded CzHost)
.\scripts\build_czi_apk.ps1 -InputFile examples\ui_counter\main.cz -OutApk build\counter.apk -Abi both

# Headless UI & LSP verification
.\build\cz.exe preview examples\cz_player\main.czi --headless-test
.\build\cz.exe design examples\ui_counter\main.czi --headless-test
.\build\cz.exe lsp --self-test

# Rebuild compiler after modifying src/, std/*.cz, or runtime/android/...
.\scripts\gen_embedded_std.ps1           # required after editing std/*.cz
.\scripts\gen_embedded_android_host.ps1  # required after editing runtime/android/com/czlang/host/*.java
.\build.ps1                              # compiles with -Wall -Wextra -Wpedantic -Werror
```

---

## Critical Gotchas (Real Bugs Already Hit in This Repo)

1. **No `cz check` subcommand:** `cz.exe` returns `error[CZ072]`. Type-check/verify with `cz build`, `cz run`, `cz preview --headless-test`, or `cz lsp --self-test`.
2. **String literals passed to `ptr`:** Cast explicitly as `"text".ptr as ptr` (or `"text".ptr as *u8` for `*u8`) to avoid `error[CZ021]`.
3. **Array & expression rules:** Arrays are `[N]T` (never `[T; N]`) and need `=`. `if` and `match` are statements, not expressions (`let x = if ...` fails with `CZ012`). Do not redeclare `struct Result` or `struct Option` (use `std.result`'s `ResultI64`/`OptionI64`/`ResultPtr` if concrete structs are needed).
4. **Re-embed after stdlib or Java host edits:** `cz.exe` embeds `std/*.cz` (`src/driver/embedded_std.h`, **83 modules**) and `runtime/android/com/czlang/host/*.java` (`src/driver/embedded_android_host.h`, **6 files**). Run the generator scripts before `.\build.ps1`, or changes will not take effect.
5. **Android zero-CRT / API 36–37 traps:**
   - Do **not** call `getentropy` (API 28+ missing on `minSdk 24/26`); read `/dev/urandom` via `open`/`read`/`close`.
   - Set `android:enableOnBackInvokedCallback="false"` in `<application>` for `targetSdk 36+` when using `czOnBack()` / `Activity.onBackPressed()`.
   - `CzActivity.czOnTick(nowMs, online, wifi)` passes **Unix Epoch ms** (`System.currentTimeMillis()`), **never** `CLOCK_MONOTONIC` — never subtract the two clocks.
   - JNI `NewStringUTF` uses **Modified UTF-8**: keep UI strings ASCII or BMP (`<= U+FFFF`); avoid 4-byte supplementary emojis.
   - Bionic LP64 `struct addrinfo` uses BSD order (`ai_canonname @ 0x18`, `ai_addr @ 0x20`, `ai_next @ 0x28`), and `dirent.d_name` is at offset `19`.
   - `SeekBar.onProgressChanged` must ignore programmatic updates (`fromUser` check — already built into `CzActivity`/`CzCziRenderer`).
6. **Stale doc count & `std.simd` reality:** `docs/STDLIB.md` lists 73 modules, while the repo actually has **83** (`android_native`, `android_ui`, `czml`, `html_lite`, `img_cache`, `jni`, `jpeg`, `rsa_p256`, `tls13`, `x509` were added later). `std.simd` exposes hardware SSE2 (`x86_64`) / NEON (`aarch64`) kernels via `hw_dot_f32`, `hw_dot_f64`, and `hw_blend_premul` (plus SWAR `simd_find_byte3`), while `F32x4`/`F64x2`/`I32x4` remain portable scalar structs.
7. **`cz test` filename convention:** Standalone test scripts prefixed with `_test_*.cz` (e.g., `examples/cz_player/_test_core.cz`) should be run directly via `.\build\cz.exe run <file>`.
8. **Windows JDK for APK tools:** Set `$env:JAVA_HOME = "C:\Program Files\Android\Android Studio\jbr"` if `javac`/`apksigner` is not on `PATH` (build scripts handle this automatically).
9. **Never duplicate-export symbols** in `--exports=` or `.so` builds, and always verify APKs with `zipalign -c -P 16 4` and `apksigner verify --print-certs`.
